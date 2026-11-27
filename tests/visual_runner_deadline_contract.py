#!/usr/bin/env python3
"""Exercise actual visual runners with local stub processes, never a renderer."""
import json
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import unittest


ROOT = Path(__file__).resolve().parents[1]
RUNNERS = ("run_visual_goldens.sh", "run_tier_smoke.sh")
STUB = r'''
import json, os, signal, subprocess, sys, time
from pathlib import Path
name = Path(sys.argv[0]).name
args = sys.argv[1:]
root = Path(os.environ['FIXTURE_ROOT'])
with (root / 'events.jsonl').open('a') as stream:
    stream.write(json.dumps(dict(name=name, args=args, pgid=os.getpgrp())) + '\n')

def value(option):
    return args[args.index(option) + 1]

def hang():
    # Parent accepts TERM; its inherited child ignores it. The supervisor must
    # still kill the group after grace when the shell/parent have already exited.
    child = "import signal,time; from pathlib import Path; " \
        "signal.signal(signal.SIGTERM,signal.SIG_IGN); p=Path('heartbeat'); " \
        "exec('while True:\\n p.open(\\\"a\\\").write(\\\"x\\\")\\n time.sleep(.01)')"
    subprocess.Popen([sys.executable, '-B', '-c', child], cwd=root)
    time.sleep(60)

if os.environ.get('FIXTURE_HANG') == name:
    hang()
if name == 'mdojoxr':
    time.sleep(float(os.environ.get('FIXTURE_APP_DELAY', '0')))
    for arg in args:
        if arg.startswith('--screenshot-path='):
            Path(arg.split('=', 1)[1]).write_bytes(b'P6\n1 1\n255\n\xff\xff\xff')
    print('[mdojoxr] submitted-frame phase stats: fixture')
    code = os.environ.get('FIXTURE_APP_EXIT', '0')
    if '--quality=ultra' in args:
        code = os.environ.get('FIXTURE_ULTRA_EXIT', '4')
    sys.exit(int(code))
if name == 'glxinfo':
    print('OpenGL renderer string: fixture')
elif name == 'check_tier_smoke_provenance.py':
    Path(value('--write')).write_text(json.dumps(dict(overall=value('--overall'))))
    if os.environ.get('FIXTURE_BLOCK_PUBLICATION'):
        Path(value('--write')).with_name('manifest.json').mkdir()
    if os.environ.get('FIXTURE_HANG') == 'after-manifest-write':
        hang()
elif name == 'check_screenshot_smoke.py':
    if '--write-golden' in args:
        Path(value('--write-golden')).write_text('updated fixture')
    if '--provenance' in args:
        Path(value('--provenance')).write_text('{}')
else:
    print('{}')
sys.exit(int(os.environ.get('FIXTURE_CHECK_EXIT', '0')))
'''


class VisualRunnerDeadlineContract(unittest.TestCase):
    def setUp(self):
        parent = ROOT / 'build/audit/visual-runner-deadline-contract'
        parent.mkdir(parents=True, exist_ok=True)
        self.temp = tempfile.TemporaryDirectory(prefix='project with spaces ', dir=parent)
        self.addCleanup(self.temp.cleanup)
        self.project = Path(self.temp.name)
        self.tools = self.project / 'tools'
        self.bin = self.project / 'stub-bin'
        for folder in (self.tools, self.bin, self.project / 'tests/goldens',
                       self.project / 'tests/fixtures'):
            folder.mkdir(parents=True)
        self.addCleanup(self.kill_groups)
        for runner in RUNNERS:
            shutil.copyfile(ROOT / 'tools' / runner, self.tools / runner)
        helper = ROOT / 'tools/visual_runner_deadline.py'
        if helper.exists():
            source = helper.read_text()
            self.assertIn('WORK_SECONDS = 165.0', source)
            self.assertIn('GRACE_SECONDS = 5.0', source)
            # Scale only the durations, preserving the actual supervisor logic.
            source = source.replace('WORK_SECONDS = 165.0', 'WORK_SECONDS = 1.0')
            source = source.replace('GRACE_SECONDS = 5.0', 'GRACE_SECONDS = 0.1')
            (self.tools / helper.name).write_text(source)
        for name in ('check_screenshot_smoke.py', 'check_tier_smoke_provenance.py',
                     'check_preview_capture_health.py', 'check_ambient_probe_capability.py'):
            self.script(self.tools / name, STUB)
        self.script(self.bin / 'glxinfo', STUB)
        self.app = self.project / 'mdojoxr'
        self.script(self.app, STUB)
        # Baseline per-tier timeout does not create an escaping group in fixtures.
        # Production must remove that nested timeout in favor of the total bound.
        timeout = self.bin / 'timeout'
        timeout.write_text('#!/bin/bash\nshift\nexec "$@"\n')
        timeout.chmod(0o700)
        (self.project / 'tests/fixtures/golden_tracking.mdojoxr').touch()
        for mode in ('basic', 'immortal', 'wellness'):
            (self.project / f'tests/goldens/{mode}.golden.json').write_text('{}')
        self.env = {k: v for k, v in os.environ.items()
                    if not k.startswith(('MDOJO_', 'FIXTURE_'))}
        self.env.update(PATH=str(self.bin) + os.pathsep + os.defpath,
                        DISPLAY=':fixture', WAYLAND_DISPLAY='',
                        MDOJO_BIN=str(self.app), FIXTURE_ROOT=str(self.project),
                        PYTHONDONTWRITEBYTECODE='1')

    def script(self, path, body):
        path.write_text('#!' + sys.executable + '\n' + body)
        path.chmod(0o700)

    def events(self):
        path = self.project / 'events.jsonl'
        return [json.loads(line) for line in path.read_text().splitlines()] if path.exists() else []

    def kill_groups(self):
        for group in {event['pgid'] for event in self.events()}:
            try:
                os.killpg(group, signal.SIGKILL)
            except ProcessLookupError:
                pass

    def run_runner(self, runner, *args, **env):
        process = subprocess.Popen(['bash', str(self.tools / runner), *args],
                                   cwd=self.project, env=dict(self.env, **env),
                                   stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                   text=True, start_new_session=True)
        try:
            output, _ = process.communicate(timeout=4)
        except subprocess.TimeoutExpired:
            self.kill_groups()
            os.killpg(process.pid, signal.SIGKILL)
            output, _ = process.communicate(timeout=1)
            self.fail('runner exceeded its scaled whole-invocation deadline: ' + output)
        return process.returncode, output

    def assert_timeout(self, runner, **env):
        status, output = self.run_runner(runner, **env)
        self.assertEqual(status, 124, output)
        self.assertIn('FAIL', output)
        self.assertNotIn('all tiers within contract', output)
        self.assertNotIn('all modes match goldens', output)
        self.assertEqual(list(self.project.glob('build/tier-smoke/*/manifest.json')), [])
        heartbeat = self.project / 'heartbeat'
        if heartbeat.exists():
            before = heartbeat.read_bytes()
            time.sleep(.08)
            self.assertEqual(heartbeat.read_bytes(), before, 'owned child survived timeout')

    def test_ctest_backstops_remain_enabled_and_bounded(self):
        source = (ROOT / 'tests/CMakeLists.txt').read_text()
        for name in ('visual_golden_regression', 'render_tier_smoke'):
            block = re.search(r'set_tests_properties\(' + name + r' PROPERTIES(.*?)\)', source, re.S)
            self.assertIsNotNone(block)
            seconds = int(re.search(r'TIMEOUT\s+(\d+)', block[1])[1])
            self.assertGreater(seconds, 170)
            self.assertLessEqual(seconds, 175)
            self.assertNotIn('DISABLED', block[1])
            self.assertIn('SKIP_RETURN_CODE 77', block[1])

    def test_degraded_timeout_is_not_a_pass(self):
        status, output = self.run_runner('run_tier_smoke.sh', FIXTURE_ULTRA_EXIT='124')
        self.assertNotEqual(status, 0, output)
        self.assertNotEqual(status, 77, output)
        self.assertNotIn('PASS ultra', output)
        self.assertEqual(list(self.project.glob('build/tier-smoke/*/manifest.json')), [])

    def test_fast_golden_run_preserves_modes_arguments_and_comparison(self):
        status, output = self.run_runner('run_visual_goldens.sh')
        self.assertEqual(status, 0, output)
        apps = [e['args'] for e in self.events() if e['name'] == 'mdojoxr']
        self.assertEqual(len(apps), 3)
        self.assertIn('--max-frames=70', apps[0])
        self.assertIn('--max-frames=190', apps[1])
        self.assertIn('--metaimmortal', apps[1])
        self.assertIn('--wellness', apps[2])
        for args in apps:
            self.assertIn('--no-record', args)
            self.assertIn('--mute', args)
        checks = [e['args'] for e in self.events() if e['name'] == 'check_screenshot_smoke.py']
        self.assertEqual(len(checks), 3)
        self.assertTrue(all('--golden' in args and '--write-golden' not in args for args in checks))
        self.assertTrue(all(p.read_text() == '{}' for p in (self.project / 'tests/goldens').iterdir()))

    def test_golden_update_remains_explicit(self):
        status, output = self.run_runner('run_visual_goldens.sh', '--update')
        self.assertEqual(status, 0, output)
        self.assertTrue(all(p.read_text() == 'updated fixture'
                            for p in (self.project / 'tests/goldens').iterdir()))

    def test_fast_tier_run_preserves_all_tiers_and_manifest(self):
        status, output = self.run_runner('run_tier_smoke.sh')
        self.assertEqual(status, 0, output)
        apps = [e['args'] for e in self.events() if e['name'] == 'mdojoxr']
        self.assertEqual([a[0] for a in apps], ['--quality=' + tier for tier in
                                              ('basic', 'mobile', 'standard', 'high', 'ultra')])
        manifests = list(self.project.glob('build/tier-smoke/*/manifest.json'))
        self.assertEqual(len(manifests), 1)
        self.assertEqual(json.loads(manifests[0].read_text())['overall'], 'passed')

    def test_missing_binary_and_display_still_skip(self):
        for runner in RUNNERS:
            for env in ({'MDOJO_BIN': str(self.project / 'missing')}, {'DISPLAY': ''}):
                with self.subTest(runner=runner, env=env):
                    status, output = self.run_runner(runner, **env)
                    self.assertEqual(status, 77, output)

    def test_application_failures_remain_failures(self):
        for runner in RUNNERS:
            status, output = self.run_runner(runner, FIXTURE_APP_EXIT='1', FIXTURE_ULTRA_EXIT='1')
            self.assertEqual(status, 1, output)
        manifests = list(self.project.glob('build/tier-smoke/*/manifest.json'))
        self.assertEqual(len(manifests), 1)
        self.assertEqual(json.loads(manifests[0].read_text())['overall'], 'failed')

    def test_checker_failure_cannot_publish_success(self):
        for runner in RUNNERS:
            status, output = self.run_runner(runner, FIXTURE_CHECK_EXIT='1')
            self.assertEqual(status, 1, output)
        for manifest in self.project.glob('build/tier-smoke/*/manifest.json'):
            self.assertNotEqual(json.loads(manifest.read_text())['overall'], 'passed')

    def test_publication_failure_is_neither_success_nor_skip(self):
        for env in ({}, {'DISPLAY': ''}):
            with self.subTest(env=env):
                status, output = self.run_runner('run_tier_smoke.sh',
                                                 FIXTURE_BLOCK_PUBLICATION='1', **env)
                self.assertEqual(status, 1, output)
                self.assertIn('FAIL: manifest publication', output)

    def test_whole_budget_does_not_reset_between_modes_or_tiers(self):
        for runner in RUNNERS:
            with self.subTest(runner=runner):
                self.assert_timeout(runner, FIXTURE_APP_DELAY='0.4')

    def test_app_and_term_ignoring_descendant_are_stopped(self):
        for runner in RUNNERS:
            with self.subTest(runner=runner):
                self.assert_timeout(runner, FIXTURE_HANG='mdojoxr')
                self.assertTrue((self.project / 'heartbeat').exists(), 'child fixture never started')

    def test_probe_and_checker_work_share_the_deadline(self):
        for runner, target in (('run_visual_goldens.sh', 'glxinfo'),
                               ('run_visual_goldens.sh', 'check_screenshot_smoke.py'),
                               ('run_tier_smoke.sh', 'check_preview_capture_health.py')):
            with self.subTest(runner=runner, target=target):
                self.assert_timeout(runner, FIXTURE_HANG=target)

    def test_manifest_written_before_checker_hang_is_not_published(self):
        self.assert_timeout('run_tier_smoke.sh', FIXTURE_HANG='after-manifest-write')

    def test_interrupt_forwards_cleanup_to_owned_worker_group(self):
        process = subprocess.Popen(['bash', str(self.tools / 'run_visual_goldens.sh')],
                                   cwd=self.project,
                                   env=dict(self.env, FIXTURE_HANG='mdojoxr'),
                                   stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                   text=True, start_new_session=True)
        try:
            heartbeat = self.project / 'heartbeat'
            ready_deadline = time.monotonic() + 2
            while not heartbeat.exists() and time.monotonic() < ready_deadline:
                time.sleep(.01)
            self.assertTrue(heartbeat.exists(), 'child fixture did not start')
            process.send_signal(signal.SIGTERM)
            output, _ = process.communicate(timeout=2)
            self.assertEqual(process.returncode, 143, output)
            self.assertIn('FAIL: interrupted', output)
            before = heartbeat.read_bytes()
            time.sleep(.08)
            self.assertEqual(heartbeat.read_bytes(), before, 'child survived interruption')
        finally:
            self.kill_groups()
            if process.poll() is None:
                os.killpg(process.pid, signal.SIGKILL)
            process.communicate(timeout=1)


if __name__ == '__main__':
    unittest.main()
