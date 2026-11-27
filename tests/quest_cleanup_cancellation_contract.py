#!/usr/bin/env python3
"""Offline cleanup signals and receipt truth; adb is always a local fixture."""
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import time
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import quest_process_control as control


class QuestCleanupCancellationContract(unittest.TestCase):
    def setUp(self):
        parent = ROOT / 'build/audit/quest-cleanup-cancellation-contract'
        parent.mkdir(parents=True, exist_ok=True)
        temp = tempfile.TemporaryDirectory(dir=parent)
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.end = time.monotonic() + 3
        self.write_plan()

    def write_plan(self):
        # A valid original budget with startup/work already consumed.
        (self.root / 'run-control-plan.json').write_text(json.dumps({
            'schema': 'mdojoxr.questRunControlPlan.v1', 'budgetSeconds': 31,
            'deadlineMonotonicSeconds': self.end,
            'workDeadlineMonotonicSeconds': self.end - 20,
            'stopFiles': [str(self.root / 'STOP')]}))

    def fake_command(self, command, **kwargs):
        self.assertEqual(command[:3], ['adb', '-s', 'offline-fixture'])
        self.assertEqual(kwargs['deadline'], self.end)
        return control.CommandOutcome(1 if 'pidof' in command else 0, 'exited', .001,
                                      pid=123456, reaped=True, groupRetired=True)

    def finish(self, initial=0):
        code = control.finish(self.root, initial, 'offline-fixture', True, None, None)
        report = json.loads((self.root / 'run-control.json').read_text())
        self.assertEqual(report['exitCode'], code)
        self.assertEqual(report['budgetSeconds'], 31)
        return code, report

    def test_success_requires_confirmed_cleanup_and_restores_handlers(self):
        before = {s: signal.getsignal(s) for s in (signal.SIGINT, signal.SIGTERM)}
        with patch.object(control, 'run_bounded', side_effect=self.fake_command) as run:
            code, report = self.finish()
        self.assertEqual((code, report['status'], report['cleanup']), (0, 'complete', 'stopped'))
        self.assertIsNone(report['cancellationSignal'])
        self.assertEqual(run.call_count, 2)
        self.assertEqual(before, {s: signal.getsignal(s) for s in before})

    def test_signal_between_commands_is_latched(self):
        original_event = control.event
        for number in (signal.SIGINT, signal.SIGTERM):
            with self.subTest(signal=number):
                (self.root / 'run-control.json').unlink(missing_ok=True)

                def event(root, stage, outcome):
                    original_event(root, stage, outcome)
                    if stage == 'cleanup-stop':
                        os.kill(os.getpid(), number)

                with patch.object(control, 'run_bounded', side_effect=self.fake_command), \
                        patch.object(control, 'event', side_effect=event):
                    code, report = self.finish()
                self.assertEqual((code, report['status']), (128 + number, 'stopped'))
                self.assertEqual(report['cancellationSignal'], number)

    def test_signal_during_receipt_serialization_cannot_publish_success(self):
        dumps = json.dumps
        injected = False

        def serialize(value, *args, **kwargs):
            nonlocal injected
            if isinstance(value, dict) and value.get('schema') == 'mdojoxr.questRunControl.v1' and not injected:
                injected = True
                os.kill(os.getpid(), signal.SIGTERM)
            return dumps(value, *args, **kwargs)

        with patch.object(control, 'run_bounded', side_effect=self.fake_command), \
                patch.object(control.json, 'dumps', side_effect=serialize):
            code, report = self.finish()
        self.assertTrue(injected)
        self.assertEqual((code, report['status'], report['cancellationSignal']),
                         (143, 'stopped', signal.SIGTERM))

    def test_prior_failure_survives_with_separate_cancellation_fact(self):
        original_event = control.event

        def event(root, stage, outcome):
            original_event(root, stage, outcome)
            if stage == 'cleanup-stop':
                os.kill(os.getpid(), signal.SIGTERM)

        with patch.object(control, 'run_bounded', side_effect=self.fake_command), \
                patch.object(control, 'event', side_effect=event):
            code, report = self.finish(initial=7)
        self.assertEqual((code, report['status'], report['cancellationSignal']),
                         (7, 'failed', signal.SIGTERM))

    def test_stop_file_after_cleanup_failure_remains_terminal(self):
        def command(argv, **kwargs):
            outcome = self.fake_command(argv, **kwargs)
            if 'force-stop' in argv:
                return control.CommandOutcome(1, 'exited', .001,
                                              pid=123456, reaped=True, groupRetired=True)
            if 'dumpsys' in argv:
                (self.root / 'STOP').touch()
            return outcome

        with patch.object(control, 'run_bounded', side_effect=command):
            code, report = self.finish()
        self.assertEqual((code, report['status'], report['cleanup']),
                         (130, 'stopped', 'unconfirmed'))
        self.assertTrue(report['stopRequested'])

    def test_expired_cleanup_never_spawns_a_child_or_claims_success(self):
        self.end = time.monotonic() - 1
        self.write_plan()
        with patch.object(control.subprocess, 'Popen', side_effect=AssertionError('expired launch')):
            code, report = self.finish()
        self.assertEqual((code, report['status'], report['cleanup']),
                         (124, 'timed-out', 'unconfirmed'))

    def fake_adb(self):
        directory = self.root / 'fake-bin'
        directory.mkdir()
        script = directory / 'adb'
        script.write_text('#!' + sys.executable + '\n' + '''
import os, signal, sys, time
from pathlib import Path
if 'force-stop' in sys.argv:
    if os.environ.get('FIXTURE_SIGNAL'):
        os.kill(os.getppid(), int(os.environ['FIXTURE_SIGNAL']))
        time.sleep(5)
    elif os.environ.get('FIXTURE_WAIT'):
        Path(os.environ['FIXTURE_READY']).touch()
        time.sleep(.3)
sys.exit(1 if 'pidof' in sys.argv else 0)
''')
        script.chmod(0o700)
        return str(directory) + os.pathsep + os.defpath

    def test_signals_inside_bounded_command_relay_and_do_not_confirm_stop(self):
        path = self.fake_adb()
        for number in (signal.SIGINT, signal.SIGTERM):
            with self.subTest(signal=number):
                (self.root / 'run-control.json').unlink(missing_ok=True)
                self.end = time.monotonic() + 3
                self.write_plan()
                started = time.monotonic()
                with patch.dict(os.environ, {'PATH': path, 'FIXTURE_SIGNAL': str(number)}):
                    code, report = self.finish()
                self.assertLess(time.monotonic() - started, 3)
                self.assertEqual((code, report['status'], report['cleanup']),
                                 (128 + number, 'stopped', 'unconfirmed'))
                self.assertEqual(report['cancellationSignal'], number)
                stop = report['cleanupResults']['cleanup-stop']
                self.assertEqual((stop['reason'], stop['returncode']), ('signal', 128 + number))
                self.assertTrue(stop['reaped'])

    def test_shell_only_signals_are_latched_before_and_after_finish_start(self):
        path = self.fake_adb()
        source = (ROOT / 'tools/quest_automated_test.sh').read_text()
        functions = 'quest_stop_runtime_log() {' + source.split(
            'quest_stop_runtime_log() {', 1)[1].split('\ntrap quest_finish EXIT', 1)[0]
        for number in (signal.SIGINT, signal.SIGTERM):
            for phase in ('startup', 'running'):
                with self.subTest(signal=number, phase=phase):
                    root = self.root / (str(number) + '-' + phase)
                    root.mkdir()
                    ready = root / 'ready'
                    plan = json.loads((self.root / 'run-control-plan.json').read_text())
                    plan.update(deadlineMonotonicSeconds=time.monotonic() + 3,
                                stopFiles=[str(root / 'STOP')])
                    (root / 'run-control-plan.json').write_text(json.dumps(plan))
                    harness = root / 'finish.sh'
                    # Execute the exact production functions, never the launch body.
                    text = ('set -euo pipefail\n'
                            'MDOJO_RUN="$FIXTURE_RUN"\n'
                            'MDOJO_DEVICE=offline-fixture\nMDOJO_LAUNCHED=1\n'
                            "MDOJO_PID=''\nMDOJO_REMOTE_RUN=''\nMDOJO_RUNTIME_LOG_PID=''\n" +
                            functions + '\n')
                    if phase == 'startup':
                        text += 'quest_stop_runtime_log() { touch "$FIXTURE_READY"; sleep .3; }\n'
                    text += 'trap quest_finish EXIT\nexit 0\n'
                    harness.write_text(text)
                    env = {**os.environ, 'PATH': path, 'PYTHONDONTWRITEBYTECODE': '1',
                           'FIXTURE_RUN': str(root), 'FIXTURE_READY': str(ready),
                           'FIXTURE_SIGNAL': '', 'FIXTURE_WAIT': '1' if phase == 'running' else ''}
                    process = subprocess.Popen(['bash', str(harness)], cwd=ROOT, env=env,
                                               stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                               start_new_session=True)
                    try:
                        limit = time.monotonic() + 2
                        while not ready.exists() and process.poll() is None and time.monotonic() < limit:
                            time.sleep(.01)
                        self.assertTrue(ready.exists(), 'cleanup fixture never reached signal boundary')
                        os.kill(process.pid, number)  # Shell only; not its process group.
                        stdout, stderr = process.communicate(timeout=4)
                        self.assertEqual(process.returncode, 128 + number, stdout + stderr)
                        report = json.loads((root / 'run-control.json').read_text())
                        self.assertEqual((report['status'], report['cancellationSignal']),
                                         ('stopped', number))
                    finally:
                        if process.poll() is None:
                            os.killpg(process.pid, signal.SIGKILL)
                        process.communicate(timeout=2)

    def test_shell_marker_retains_the_first_signal(self):
        (self.root / 'cleanup-signal').write_text('INT\n')
        original_event = control.event

        def event(root, stage, outcome):
            original_event(root, stage, outcome)
            if stage == 'cleanup-stop':
                os.kill(os.getpid(), signal.SIGTERM)

        with patch.object(control, 'run_bounded', side_effect=self.fake_command), \
                patch.object(control, 'event', side_effect=event):
            code, report = self.finish()
        self.assertEqual((code, report['cancellationSignal']), (130, signal.SIGINT))

    def test_startup_marker_precedes_signal_during_handler_installation(self):
        (self.root / 'cleanup-signal').write_text('INT\n')
        install = signal.signal
        injected = False

        def install_and_signal(number, handler):
            nonlocal injected
            previous = install(number, handler)
            if number == signal.SIGTERM and callable(handler) and not injected:
                injected = True
                os.kill(os.getpid(), signal.SIGTERM)
            return previous

        with patch.object(control, 'run_bounded', side_effect=self.fake_command), \
                patch.object(control.signal, 'signal', side_effect=install_and_signal):
            code, report = self.finish()
        self.assertTrue(injected)
        self.assertEqual((code, report['cancellationSignal']), (130, signal.SIGINT))

    def test_command_preserves_first_observed_signal_and_restores_handlers(self):
        observed = []
        before = {s: signal.getsignal(s) for s in (signal.SIGINT, signal.SIGTERM)}

        def deliver(_seconds):
            os.kill(os.getpid(), signal.SIGINT)
            os.kill(os.getpid(), signal.SIGTERM)

        with patch.object(control.subprocess, 'Popen') as launch, \
                patch.object(control.time, 'sleep', side_effect=deliver), \
                patch.object(control, 'terminate_group', return_value=True) as retire:
            launch.return_value.poll.return_value = None
            launch.return_value.pid = 123456  # Never signalled: retirement is stubbed.
            outcome = control.run_bounded(['offline-child'], seconds=1,
                                          signal_callback=observed.append)
        self.assertEqual((outcome.reason, outcome.returncode), ('signal', 130))
        self.assertEqual(observed[0], signal.SIGINT)
        retire.assert_called_once()
        self.assertEqual(before, {s: signal.getsignal(s) for s in before})


class QuestRetirementContract(unittest.TestCase):
    """Simulate owned process observations; never signal a real process group."""

    def setUp(self):
        parent = ROOT / 'build/audit/quest-cleanup-cancellation-contract'
        parent.mkdir(parents=True, exist_ok=True)
        temp = tempfile.TemporaryDirectory(dir=parent)
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.end = time.monotonic() + 3
        (self.root / 'run-control-plan.json').write_text(json.dumps({
            'schema': 'mdojoxr.questRunControlPlan.v1', 'budgetSeconds': 31,
            'deadlineMonotonicSeconds': self.end,
            'workDeadlineMonotonicSeconds': self.end - 20,
            'stopFiles': [str(self.root / 'STOP')]}))

    def test_exited_leader_still_retires_surviving_group(self):
        with patch.object(control.subprocess, 'Popen') as launch, \
                patch.object(control, '_process_group_running', side_effect=[True, True, False]) as observe, \
                patch.object(control.os, 'killpg') as kill, \
                patch.object(control.time, 'sleep'):
            process = launch.return_value
            process.pid = 123456
            process.returncode = 0
            process.poll.return_value = 0
            outcome = control.run_bounded(['fixture-only'], seconds=1, grace_seconds=.1)
        self.assertEqual((outcome.returncode, outcome.reason, outcome.pid, outcome.reaped,
                          outcome.groupRetired), (0, 'exited', 123456, True, True))
        self.assertEqual(observe.call_count, 3)
        kill.assert_called_once_with(123456, signal.SIGTERM)
        self.assertTrue(launch.call_args.kwargs['start_new_session'])

    def test_failed_group_observation_stays_unconfirmed(self):
        with patch.object(control.subprocess, 'Popen') as launch, \
                patch.object(control, '_process_group_running', side_effect=[OSError('unobservable'), False]), \
                patch.object(control.os, 'killpg') as kill:
            process = launch.return_value
            process.pid = 123456
            process.returncode = 0
            process.poll.return_value = 0
            outcome = control.run_bounded(['fixture-only'], seconds=1, grace_seconds=.1)
        self.assertEqual((outcome.returncode, outcome.reason, outcome.reaped, outcome.groupRetired),
                         (control.GROUP_RETIREMENT_EXIT, 'group-retirement-unconfirmed', True, False))
        kill.assert_called_once_with(123456, signal.SIGKILL)

    def test_runtime_log_receipt_must_match_controller_and_attest_retirement(self):
        receipt = {'schema': 'mdojoxr.questRuntimeLogControl.v1', 'controllerPid': 123456,
                   'reaped': True, 'groupRetired': True}
        path = self.root / 'runtime-log-control.json'
        self.assertFalse(control.runtime_log_confirmed(self.root, 123456))
        for value in (b'{', b'x' * 4097, json.dumps({**receipt, 'controllerPid': 123457}).encode(),
                      json.dumps({**receipt, 'controllerPid': True}).encode(),
                      json.dumps({**receipt, 'schema': 'old'}).encode(),
                      json.dumps({**receipt, 'reaped': False}).encode(),
                      json.dumps({**receipt, 'groupRetired': None}).encode()):
            with self.subTest(value=value[:100]):
                path.write_bytes(value)
                self.assertFalse(control.runtime_log_confirmed(self.root, 123456))
        path.write_text(json.dumps(receipt))
        self.assertTrue(control.runtime_log_confirmed(self.root, 123456))
        self.assertFalse(control.runtime_log_confirmed(self.root, True))
        self.assertFalse(control.runtime_log_confirmed(self.root, 123457))

    def test_unconfirmed_cleanup_retirement_blocks_later_commands(self):
        unconfirmed = control.CommandOutcome(0, 'exited', .001,
                                             pid=123456, reaped=True, groupRetired=False)
        with patch.object(control, 'run_bounded', return_value=unconfirmed) as command:
            code = control.finish(self.root, 0, 'offline-fixture', True, None, None)
        report = json.loads((self.root / 'run-control.json').read_text())
        self.assertEqual((code, report['status'], report['cleanup']),
                         (control.GROUP_RETIREMENT_EXIT, 'failed', 'unconfirmed'))
        self.assertEqual(command.call_count, 1)
        self.assertEqual(report['cleanupResults']['cleanup-process-state']['reason'],
                         'blocked-by-unconfirmed-retirement')
        self.assertEqual(report['cleanupResults']['partial-logcat']['reason'],
                         'blocked-by-unconfirmed-retirement')
        self.assertEqual(report['cleanupResults']['partial-activity']['reason'],
                         'blocked-by-unconfirmed-retirement')

    def test_missing_runtime_log_receipt_blocks_all_cleanup_commands(self):
        with patch.object(control, 'run_bounded') as command:
            code = control.finish(self.root, 0, 'offline-fixture', True, None, None,
                                  runtime_log_controller_pid=123456)
        report = json.loads((self.root / 'run-control.json').read_text())
        self.assertEqual((code, report['cleanup']), (control.GROUP_RETIREMENT_EXIT, 'unconfirmed'))
        self.assertEqual(report['cleanupResults']['runtime-log-controller']['status'], 'unconfirmed')
        command.assert_not_called()

    def test_terminate_group_reaps_leader_transitioning_to_zombie_during_proc_scan(self):
        class RacingLeader:
            def __init__(self):
                self.pid = 424242
                self.returncode = None
                self.polls = 0

            def poll(self):
                self.polls += 1
                # First poll runs before _process_group_running observes zombie 'Z';
                # post-scan poll reaps the leader exit status.
                if self.polls >= 2:
                    self.returncode = -signal.SIGTERM
                return self.returncode

        leader = RacingLeader()
        with patch.object(control, '_process_group_running', return_value=False), \
                patch.object(control.os, 'killpg'):
            retired = control.terminate_group(leader, 2.0, time.monotonic() + 2.0)
        self.assertTrue(retired)
        self.assertIsNotNone(leader.returncode)
        self.assertGreaterEqual(leader.polls, 2)

    def test_all_records_exceptional_group_retirement_and_never_launches_low(self):
        apk = self.root / 'fixture.apk'
        apk.write_bytes(b'offline fixture')
        failure = control.GroupRetirementError(OSError('original child failure'))
        environment = {'MDOJO_QUEST_SKIP_BUILD': '1', 'MDOJO_QUEST_TEST_APK': str(apk),
                       'MDOJO_QUEST_RUN_SECONDS': '31'}
        with patch.dict(os.environ, environment), \
                patch.object(control, 'run_bounded', side_effect=failure) as command:
            code = control.run_all(self.root, self.root / 'STOP')
        report = json.loads((self.root / 'all-control.json').read_text())
        self.assertEqual((code, report['exitCode'], report['status']),
                         (control.GROUP_RETIREMENT_EXIT, control.GROUP_RETIREMENT_EXIT, 'failed'))
        self.assertEqual(command.call_count, 1)
        self.assertEqual(command.call_args.args[0], ['bash', 'tools/quest_automated_test.sh', 'high'])
        self.assertEqual(len(report['cases']), 1)
        case = report['cases'][0]
        self.assertEqual((case['detail'], case['returncode'], case['reason']),
                         ('high', control.GROUP_RETIREMENT_EXIT,
                          'exception-group-retirement-unconfirmed'))
        self.assertIn('OSError', case['error'])
        self.assertIn('original child failure', case['error'])
        self.assertIn('retirement unconfirmed', case['error'])
        self.assertFalse({'pid', 'reaped', 'groupRetired', 'elapsedSeconds'} & case.keys())


if __name__ == '__main__':
    unittest.main()
