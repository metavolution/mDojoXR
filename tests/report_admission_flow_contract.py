#!/usr/bin/env python3
"""Shared admission binds context once while retaining public report semantics."""
from contextlib import redirect_stderr, redirect_stdout
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import report_session as review
from interruption_checkpoint_contract import inputs
from report_cli_provenance_contract import recording


class ReportAdmissionFlowContract(unittest.TestCase):
    def test_direct_report_binds_context_once_and_retains_partial_checkpoint(self):
        report, context, combat = inputs()
        with patch.object(review, "session_context_for_report",
                          wraps=review.session_context_for_report) as bind:
            result = review.report_dict(Path("session.mdojoxr"), report,
                                        context=context, combat=combat)
        self.assertEqual(bind.call_count, 1, "checkpoint repeated report context admission")
        self.assertIsNone(result["combat"])
        self.assertEqual(result["sidecarTrust"]["combat"], "frame-count-mismatch")
        self.assertEqual(result["interruptionCheckpoint"]["snapshot"]["score"], 42)
        self.assertNotEqual(result["artifactSetStatus"], "committed")

    def test_both_cli_formats_bind_once_and_keep_input_bytes(self):
        parent = ROOT / "build" / "contract-report-admission-flow"
        parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=parent) as directory:
            path = Path(directory) / "session.mdojoxr"
            path.write_bytes(recording())
            _, context, combat = inputs()
            for lane, value in (("context", context), ("combat", combat)):
                Path(str(path) + f".{lane}.json").write_text(json.dumps(value))
            before = {p: p.read_bytes() for p in path.parent.iterdir()}
            for options in (("--json",), ()):
                with self.subTest(options=options):
                    output, errors = io.StringIO(), io.StringIO()
                    with patch.object(review, "session_context_for_report",
                                      wraps=review.session_context_for_report) as bind, \
                            redirect_stdout(output), redirect_stderr(errors):
                        code = review.main([str(path), *options])
                    self.assertEqual(code, 0, errors.getvalue())
                    self.assertEqual(bind.call_count, 1, "CLI repeated sidecar/context admission")
                    if options:
                        result = json.loads(output.getvalue())
                        self.assertEqual(result["sidecarTrust"]["combat"], "frame-count-mismatch")
                        self.assertEqual(result["interruptionCheckpoint"]["snapshot"]["score"], 42)
                    else:
                        self.assertIn("combat: ignored (frame-count-mismatch", output.getvalue())
                        self.assertIn("interruption checkpoint: 1 completed step", output.getvalue())
                    self.assertEqual({p: p.read_bytes() for p in path.parent.iterdir()}, before)


if __name__ == "__main__":
    unittest.main()
