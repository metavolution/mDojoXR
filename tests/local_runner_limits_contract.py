#!/usr/bin/env python3
"""Local runner contracts using copied scripts and stubs; no native build/app."""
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
TIMEOUT = shutil.which("timeout")
MKDIR = shutil.which("mkdir")
VALIDATION_ACTIVE = "[mdojoxr] desktop validation: active=1\n"


class LocalRunnerLimitsContract(unittest.TestCase):
    def setUp(self):
        parent = ROOT / "build/audit/local-runner-limits-contract"
        parent.mkdir(parents=True, exist_ok=True)
        self.temp = tempfile.TemporaryDirectory(prefix="project with spaces ", dir=parent)
        self.addCleanup(self.temp.cleanup)
        self.project = Path(self.temp.name)
        self.tools = self.project / "tools"
        self.bin = self.project / "stub-bin"
        self.tools.mkdir()
        self.bin.mkdir()
        (self.project / "build").mkdir()
        for name in ("run_contract_tests.sh", "verify_all.sh"):
            shutil.copyfile(ROOT / "tools" / name, self.tools / name)
        self.env = dict(os.environ)
        for name in tuple(self.env):
            if name.startswith(("MDOJO_", "VERIFY_", "FIXTURE_")) or name == "CXX":
                self.env.pop(name)
        self.env.update(
            PATH=str(self.bin) + os.pathsep + os.defpath,
            PYTHONDONTWRITEBYTECODE="1",
            FIXTURE_ROOT=str(self.project),
            VERIFY_MGFX_TESTS="0",
            VERIFY_QUEST="0",
        )

    def script(self, path, body):
        path.write_text("#!/bin/bash\nset -eu\n" + body)
        path.chmod(0o700)

    def run_script(self, name, **env):
        return subprocess.run(
            ["bash", str(self.tools / name)], cwd=self.project,
            env=dict(self.env, **env), capture_output=True, text=True, timeout=5,
        )

    def standalone(self, **env):
        self.assertIsNotNone(MKDIR)
        self.script(self.bin / "python3", "exit 0\n")
        # Guard before forwarding mkdir: a regression must never write /tmp.
        self.script(self.bin / "mkdir", '''
for path in "$@"; do
    [[ "$path" == "-p" ]] && continue
    case "$path" in
        "$FIXTURE_ROOT"/*) ;;
        *) echo "outside fixture: $path" >&2; exit 71 ;;
    esac
done
exec "$FIXTURE_MKDIR" "$@"
''')
        compiler = self.bin / "compiler sentinel"
        self.script(compiler, '''
printf '%s\\n' "$@" > "$FIXTURE_ROOT/compiler-args"
exit 73
''')
        result = self.run_script(
            "run_contract_tests.sh", CXX=str(compiler), FIXTURE_MKDIR=MKDIR, **env,
        )
        self.assertEqual(result.returncode, 73, result.stdout + result.stderr)
        return (self.project / "compiler-args").read_text().splitlines()

    def assert_output(self, output, args):
        for name in ("bin", "sessions", "screenshots"):
            self.assertTrue((output / name).is_dir(), output / name)
        self.assertIn(str(output / "bin/room03b2_replay_admission_context_contract"), args)

    def test_default_output_is_project_local(self):
        args = self.standalone()
        self.assert_output(self.project / "build/contract-tests", args)

    def test_explicit_output_with_spaces_is_preserved(self):
        output = self.project / "custom output/contract checks"
        args = self.standalone(MDOJO_TEST_OUT=str(output))
        self.assert_output(output, args)
        self.assertFalse((self.project / "build/contract-tests").exists())

    def test_empty_output_override_uses_default(self):
        args = self.standalone(MDOJO_TEST_OUT="")
        self.assert_output(self.project / "build/contract-tests", args)

    def gate(self, status=0, *, smoke_log=VALIDATION_ACTIVE, contract_status=0,
             contract_log="stub-contracts"):
        # Only copied verification orchestration runs. Build and suite are stubs;
        # timeout records the exact native argv and supplies a controlled status.
        self.script(self.tools / "desktop_build.sh", "echo stub-build\n")
        self.script(self.tools / "run_contract_tests.sh", '''
printf '%s\\n' "$MDOJO_TEST_OUT" > "$FIXTURE_ROOT/contract-output"
printf '%s\\n' "$FIXTURE_CONTRACT_LOG"
exit "$FIXTURE_CONTRACT_STATUS"
''')
        self.script(self.bin / "timeout", '''
printf '%s\\n' "$@" > "$FIXTURE_ROOT/timeout-args"
printf '%s' "$FIXTURE_SMOKE_LOG"
exit "$FIXTURE_SMOKE_STATUS"
''')
        result = self.run_script(
            "verify_all.sh", FIXTURE_SMOKE_STATUS=str(status),
            FIXTURE_SMOKE_LOG=smoke_log, FIXTURE_CONTRACT_STATUS=str(contract_status),
            FIXTURE_CONTRACT_LOG=contract_log,
        )
        args_path = self.project / "timeout-args"
        args = args_path.read_text().splitlines() if args_path.exists() else []
        return result, args

    def assert_gate_failure(self, result, reason):
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("FAIL: " + reason, result.stdout)
        self.assertNotIn("ALL GREEN", result.stdout)
        summaries = tuple((self.project / "build/verify").glob("summary-*.txt"))
        self.assertTrue(summaries)
        for summary in summaries:
            self.assertIn("FAIL: " + reason, summary.read_text())
            self.assertNotIn("ALL GREEN", summary.read_text())

    def test_unavailable_validation_cannot_report_success(self):
        # Exact diagnostic emitted by Instance when the requested layer is absent.
        log = ("[mgfx::vk] validation requested but VK_LAYER_KHRONOS_validation "
               "not installed — proceeding without\n")
        result, _ = self.gate(smoke_log=VALIDATION_ACTIVE + log)
        self.assert_gate_failure(result, "Vulkan validation layer unavailable")
        self.assertNotIn("validation: 0 errors", result.stdout)

    def test_validation_error_diagnostics_preserve_failure_when_truncated(self):
        log = "".join(f"[mgfx::vk ERROR] fixture validation error {i:04d}\n"
                      for i in range(2000))
        result, _ = self.gate(smoke_log=VALIDATION_ACTIVE + log)
        self.assert_gate_failure(result, "vulkan validation errors")
        self.assertEqual(result.stdout.count("[mgfx::vk ERROR]"), 10)

    def test_contract_failures_keep_receipts_without_keyword_or_with_long_log(self):
        for log in ("", "Segmentation fault", "error fixture contract failure\n" * 3000):
            with self.subTest(log_length=len(log)):
                result, args = self.gate(contract_status=1, contract_log=log)
                self.assert_gate_failure(result, "contract tests")
                if log == "Segmentation fault":
                    self.assertIn(log, result.stdout)
                elif len(log) > 1000:
                    self.assertEqual(result.stdout.count("error fixture contract failure"), 30)
                self.assertEqual(args, [], "failed contracts must not reach smoke")
                self.assertFalse((self.project / "build/verify/smoke.log").exists())

    def test_validation_warnings_remain_descriptive(self):
        result, _ = self.gate(smoke_log=VALIDATION_ACTIVE + "[mgfx::vk WARN] fixture warning\n")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("validation: 0 errors, 1 warnings", result.stdout)
        self.assertIn("ALL GREEN", result.stdout)

    def test_validation_requires_positive_evidence_in_current_smoke(self):
        # Old evidence outside the newly truncated smoke log cannot admit a run.
        output = self.project / "build/verify"
        output.mkdir()
        (output / "previous-smoke.log").write_text(VALIDATION_ACTIVE)
        (output / "smoke.log").write_text(VALIDATION_ACTIVE)
        result, _ = self.gate(smoke_log="quiet successful application\n")
        self.assert_gate_failure(result, "Vulkan validation inactive or unconfirmed")
        self.assertNotIn("validation: 0 errors", result.stdout)

    def test_empty_validation_evidence_cannot_report_success(self):
        result, _ = self.gate(smoke_log="")
        self.assert_gate_failure(result, "Vulkan validation inactive or unconfirmed")
        self.assertNotIn("validation: 0 errors", result.stdout)

    def test_inactive_or_malformed_validation_rejects_even_with_active_record(self):
        invalid_records = (
            "[mdojoxr] desktop validation: active=0\n",
            "[mdojoxr] desktop validation: active=true\n",
            "[mdojoxr] desktop validation: active=10\n",
            "[mdojoxr] desktop validation: active=1 trailing text\n",
            "[mdojoxr] desktop validation active=1\n",
            "prefix [mdojoxr] desktop validation: active=1\n",
        )
        for invalid in invalid_records:
            for log in (invalid, VALIDATION_ACTIVE + invalid, invalid + VALIDATION_ACTIVE):
                with self.subTest(log=log):
                    result, _ = self.gate(smoke_log=log)
                    self.assert_gate_failure(result, "Vulkan validation inactive or unconfirmed")
                    self.assertNotIn("validation: 0 errors", result.stdout)

    def test_reconstructed_active_runtimes_remain_admissible(self):
        result, _ = self.gate(smoke_log=VALIDATION_ACTIVE * 3)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("validation: 0 errors", result.stdout)
        self.assertIn("ALL GREEN", result.stdout)

    def smoke_spec(self):
        result, args = self.gate()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertTrue(args[0].startswith("--kill-after="), args)
        self.assertNotIn("--foreground", args)
        grace = float(args[0].split("=", 1)[1].removesuffix("s"))
        deadline = float(args[1].removesuffix("s"))
        self.assertGreater(deadline, 0)
        self.assertGreater(grace, 0)
        self.assertLess(deadline + grace, 180)
        self.assertEqual(args[2:], [
            "./mdojoxr", "--quality=high", "--max-frames=600", "--no-record", "--basic-game",
        ])
        return result, args

    def test_smoke_has_bounded_grace_and_success_propagates(self):
        result, _ = self.smoke_spec()
        self.assertIn("ALL GREEN", result.stdout)
        self.assertEqual(
            (self.project / "contract-output").read_text().strip(),
            str(self.project / "build/verify/contract"),
        )
        self.assertFalse((self.project / "build-mgfx-tests").exists())

    def test_failed_and_timed_out_smoke_cannot_report_success(self):
        for status in (1, 124, 137):
            with self.subTest(status=status):
                result, _ = self.gate(status)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("FAIL: gameplay smoke", result.stdout)
                self.assertNotIn("ALL GREEN", result.stdout)
                summaries = tuple((self.project / "build/verify").glob("summary-*.txt"))
                self.assertTrue(summaries)
                for summary in summaries:
                    self.assertIn("FAIL: gameplay smoke", summary.read_text())
                    self.assertNotIn("ALL GREEN", summary.read_text())

    def test_timeout_pattern_kills_term_ignoring_child(self):
        self.assertIsNotNone(TIMEOUT)
        _, args = self.smoke_spec()
        # Preserve the observed production options, scaling only both durations.
        prefix = [args[0].split("=", 1)[0] + "=0.1s", "0.2s"]
        child = (
            "import signal,time; signal.signal(signal.SIGTERM,signal.SIG_IGN); "
            "print('ready',flush=True); time.sleep(60)"
        )
        start = time.monotonic()
        process = subprocess.Popen(
            [TIMEOUT, *prefix, sys.executable, "-B", "-c", child],
            cwd=self.project, env=self.env, stdout=subprocess.PIPE,
            stderr=subprocess.PIPE, text=True, start_new_session=True,
        )
        try:
            stdout, stderr = process.communicate(timeout=3)
        finally:
            # Also contain regressions that leave the child in the owned group.
            try:
                os.killpg(process.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            process.communicate(timeout=1)
        self.assertEqual(stdout.strip(), "ready", stderr)
        self.assertIn(process.returncode, (-signal.SIGKILL, 128 + signal.SIGKILL))
        self.assertLess(time.monotonic() - start, 3)

    def test_html_registration_remains_enabled_with_short_timeout(self):
        source = (ROOT / "tests/CMakeLists.txt").read_text()
        block = re.search(
            r"set_tests_properties\(reach_journey_html_contract PROPERTIES\s+(.*?)\)",
            source, re.S,
        )
        self.assertIsNotNone(block)
        timeout = re.search(r"\bTIMEOUT\s+(\d+)\b", block.group(1))
        self.assertIsNotNone(timeout)
        self.assertGreater(int(timeout.group(1)), 0)
        self.assertLess(int(timeout.group(1)), 180)
        self.assertNotIn("DISABLED", block.group(1))
        self.assertNotIn("SKIP_", block.group(1))
        self.assertRegex(source, r'add_test\(NAME reach_journey_html_contract\s+COMMAND python3\s+"[^"\n]*reach_journey_html_contract\.py"\)')


if __name__ == "__main__":
    unittest.main()
