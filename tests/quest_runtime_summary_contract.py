from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from summarize_quest_runtime import runtime_observations


class RuntimeSummaryContract(unittest.TestCase):
    def test_pid_scope_and_startup_trim(self):
        rows = []
        for second in range(20):
            for pid, fps in ((123, 72), (456, 10)):
                rows.append(f'10-30 10:00:{second:02}.000 {pid} 2 I VrApi : FPS={fps}/72,Stale=0,Temp=38.0C/0.0C')
        result = runtime_observations('\n'.join(rows), 123, 2026)
        self.assertEqual(result['samples'], 12)
        self.assertEqual(result['reportedAppFps']['mean'], 72)
        self.assertEqual(result['belowRefreshIntervals'], 0)

    def test_absence_is_unknown(self):
        result = runtime_observations('', 123, 2026)
        self.assertEqual(result['samples'], 0)
        self.assertNotIn('reportedAppFps', result)

    def test_explicit_utc_column_preserves_pid_and_summary_semantics(self):
        lines = [f'10-30 10:00:{s:02}.000 +0000 123 2 I VrApi : FPS=72/72,Stale=0' for s in range(20)]
        result = runtime_observations('\n'.join(lines), 123, 2026)
        self.assertEqual(result['samples'], 12)
        self.assertEqual(result['reportedAppFps']['mean'], 72)


if __name__ == '__main__':
    unittest.main()
