#!/usr/bin/env python3
"""Owned Linux process-group contracts; no native app, renderer or GPU."""
import ctypes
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
sys.path.insert(0, str(ROOT / "tools"))
import run_desktop_demo_profile as runner

POPEN = subprocess.Popen
CHILD = """
import os, signal, sys, time
from pathlib import Path
signal.signal(signal.SIGTERM, signal.SIG_IGN)
Path(sys.argv[1]).write_text(str(os.getpid()))
time.sleep(60)
"""
LEADER = """
import signal, subprocess, sys, time
if sys.argv[1] == 'ignore':
    signal.signal(signal.SIGTERM, signal.SIG_IGN)
subprocess.Popen([sys.executable, '-c', sys.argv[2], sys.argv[3]])
if sys.argv[1] != 'exit':
    time.sleep(60)
"""


def running(pid):
    try:
        return Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()[0] not in ("Z", "X")
    except FileNotFoundError:
        return False


def await_condition(predicate, seconds=3):
    end = time.monotonic() + seconds
    while not predicate():
        if time.monotonic() >= end:
            raise AssertionError("fixture condition exceeded its bounded wait")
        time.sleep(.01)


@unittest.skipUnless(sys.platform == "linux", "Linux process-state qualification")
class DesktopProfileProcessContract(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # Adopt/reap fixture orphans ourselves instead of leaving zombies to PID 1.
        cls.libc = ctypes.CDLL(None, use_errno=True)
        cls.old_subreaper = ctypes.c_int()
        if cls.libc.prctl(37, ctypes.byref(cls.old_subreaper), 0, 0, 0) != 0:
            raise OSError(ctypes.get_errno(), "get fixture subreaper")
        if cls.libc.prctl(36, 1, 0, 0, 0) != 0:
            raise OSError(ctypes.get_errno(), "set fixture subreaper")

    @classmethod
    def tearDownClass(cls):
        if cls.libc.prctl(36, cls.old_subreaper.value, 0, 0, 0) != 0:
            raise OSError(ctypes.get_errno(), "restore fixture subreaper")

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix=".desktop-process-contract-", dir=ROOT)
        self.addCleanup(self.temp.cleanup)
        self.base = Path(self.temp.name)
        self.children = []

    def spawn(self, *args, **kwargs):
        process = POPEN(*args, **kwargs)
        self.addCleanup(self.hard_cleanup, process)
        return process

    def hard_cleanup(self, process):
        try:
            os.killpg(process.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        process.wait(timeout=3)
        for pid in self.children:
            try:
                await_condition(lambda: not running(pid))
                os.waitpid(pid, 0)
            except ChildProcessError:
                pass

    def group(self, mode):
        ready = self.base / f"child-{len(self.children)}.pid"
        process = self.spawn([sys.executable, "-c", LEADER, mode, CHILD, str(ready)],
                             start_new_session=True, stdout=subprocess.DEVNULL,
                             stderr=subprocess.DEVNULL)
        await_condition(lambda: ready.exists() and bool(ready.read_text()))
        pid = int(ready.read_text())
        self.children.append(pid)
        self.assertTrue(running(pid))
        return process, pid

    def test_exited_leader_does_not_hide_surviving_descendant(self):
        process, child = self.group("exit")
        process.wait(timeout=3)
        runner.stop_live_process(process, grace_seconds=.1, kill_seconds=1)
        self.assertFalse(running(child))

    def test_term_exits_leader_but_stubborn_descendant_is_retired(self):
        process, child = self.group("term")
        runner.stop_live_process(process, grace_seconds=.1, kill_seconds=1)
        self.assertEqual(process.returncode, -signal.SIGTERM)
        self.assertFalse(running(child))

    def test_ignoring_leader_and_descendant_escalate_within_budget(self):
        process, child = self.group("ignore")
        start = time.monotonic()
        runner.stop_live_process(process, grace_seconds=.1, kill_seconds=1)
        self.assertLess(time.monotonic() - start, 2)
        self.assertEqual(process.returncode, -signal.SIGKILL)
        self.assertFalse(running(child))

    def test_cleanup_does_not_touch_other_process_group(self):
        control = self.spawn([sys.executable, "-c", "import time; time.sleep(60)"],
                             start_new_session=True)
        process, child = self.group("exit")
        process.wait(timeout=3)
        runner.stop_live_process(process, grace_seconds=.1, kill_seconds=1)
        self.assertFalse(running(child))
        self.assertIsNone(control.poll())

    def test_already_empty_group_and_repeated_cleanup(self):
        process = self.spawn([sys.executable, "-c", "pass"], start_new_session=True)
        process.wait(timeout=3)
        runner.stop_live_process(process)
        runner.stop_live_process(process)
        self.assertEqual(process.returncode, 0)

    def test_group_disappearance_is_harmless(self):
        process = self.spawn([sys.executable, "-c", "pass"], start_new_session=True)
        process.wait(timeout=3)
        with patch.object(runner.os, "killpg", side_effect=ProcessLookupError):
            runner.stop_live_process(process)
        self.assertEqual(process.returncode, 0)

    def test_unconfirmed_group_state_raises_within_budget(self):
        process = self.spawn([sys.executable, "-c", "pass"], start_new_session=True)
        process.wait(timeout=3)
        with patch.object(runner.os, "killpg"), \
             patch.object(runner, "_process_group_running", return_value=True):
            start = time.monotonic()
            with self.assertRaises(subprocess.TimeoutExpired):
                runner.stop_live_process(process, grace_seconds=.02, kill_seconds=.02)
            self.assertLess(time.monotonic() - start, 1)

    def test_observation_error_still_kills_owned_group(self):
        process, child = self.group("ignore")
        with patch.object(runner, "_process_group_running", side_effect=OSError("fixture observation failure")):
            with self.assertRaisesRegex(OSError, "observation failure"):
                runner.stop_live_process(process, grace_seconds=.1, kill_seconds=1)
        self.assertEqual(process.returncode, -signal.SIGKILL)
        await_condition(lambda: not running(child))

    def binary(self, source):
        path = self.base / "fixture-app"
        path.write_text(f"#!{sys.executable}\n" + source)
        path.chmod(0o700)
        return path

    def run_fixture(self, binary, **kwargs):
        with patch.object(runner.subprocess, "Popen", side_effect=self.spawn):
            return runner.run_live_preset(binary, self.base / "runs", "desktop-high",
                                          "basic-demo", 10, 0, **kwargs)

    def launch_receipt(self, recorded=False):
        suffix = "-recorded" if recorded else ""
        path = self.base / "runs" / ("desktop-high-basic-demo" + suffix) / "launch.json"
        return json.loads(path.read_text())

    def test_timeout_reaps_child_and_retains_timeout_receipt(self):
        binary = self.binary("import time\ntime.sleep(60)\n")
        with self.assertRaisesRegex(ValueError, "timed out"):
            self.run_fixture(binary, timeout_seconds=.1)
        receipt = self.launch_receipt()
        self.assertEqual(receipt["status"], "timed-out")
        self.assertIsInstance(receipt["exitCode"], int)
        self.assertFalse(running(receipt["pid"]))

    def test_launch_failure_has_no_fabricated_pid_or_exit(self):
        binary = self.binary("pass\n")
        with patch.object(runner.subprocess, "Popen", side_effect=OSError("fixture launch failure")):
            with self.assertRaisesRegex(OSError, "fixture launch failure"):
                runner.run_live_preset(binary, self.base / "runs", "desktop-high",
                                       "basic-demo", 10, 0)
        receipt = self.launch_receipt()
        self.assertEqual(receipt["status"], "failed")
        self.assertNotIn("pid", receipt)
        self.assertIsNone(receipt["exitCode"])

    def test_cleanup_failure_blocks_recorded_assessment(self):
        binary = self.binary("pass\n")
        real_stop = runner.stop_live_process

        def fail_cleanup(process):
            real_stop(process)
            raise OSError("fixture cleanup unconfirmed")

        with patch.object(runner, "stop_live_process", side_effect=fail_cleanup), \
             patch("desktop_demo_evidence.recorded_demo_receipt") as assess:
            with self.assertRaisesRegex(OSError, "cleanup unconfirmed"):
                self.run_fixture(binary, record_interactions=True)
        assess.assert_not_called()
        receipt = self.launch_receipt(recorded=True)
        self.assertEqual(receipt["status"], "cleanup-failed")
        self.assertFalse(receipt["interaction"]["passed"])

    def test_runner_summary_waits_for_descendant_retirement(self):
        ready = self.base / "runner-child.pid"
        binary = self.binary(
            "import subprocess, sys, time\nfrom pathlib import Path\n"
            f"subprocess.Popen([sys.executable, '-c', {CHILD!r}, {str(ready)!r}])\n"
            f"while not Path({str(ready)!r}).exists(): time.sleep(.01)\n"
            "report = next(arg.split('=', 1)[1] for arg in sys.argv if arg.startswith('--gfx-profile-report='))\n"
            "Path(report).write_text('{}')\n")
        real_stop = runner.stop_live_process

        def summarize(_path):
            self.assertFalse(running(int(ready.read_text())))
            # This double qualifies cleanup ordering; real profile admission is
            # covered separately by desktop_profile_launch_contract.
            return {"workloadControl": "scripted-desktop-basic-demo-v3-source-time", "status": "complete",
                    "platform": "desktop-wsi", "graphicsProfile": "desktop", "graphicsDetail": "high",
                    "scene": {"room": "room01"}}

        try:
            with patch.object(runner, "stop_live_process",
                              side_effect=lambda process: real_stop(process, grace_seconds=.1, kill_seconds=1)), \
                 patch.object(runner, "summarize_profile", side_effect=summarize) as summary:
                self.run_fixture(binary)
            summary.assert_called_once()
            self.assertEqual(self.launch_receipt()["status"], "completed")
        finally:
            if ready.exists():
                self.children.append(int(ready.read_text()))


if __name__ == "__main__":
    unittest.main()
