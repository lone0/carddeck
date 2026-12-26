import os
from pathlib import Path
import re
import select
import subprocess
import tempfile
import time
import unittest


PACKAGE = Path(__file__).resolve().parents[1]


class MonitorTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tempdir = tempfile.TemporaryDirectory()
        cls.monitor = Path(cls.tempdir.name) / "card-monitor"
        cls.metrics = Path(cls.tempdir.name) / "test-metrics"
        flags = ["cc", "-std=c11", "-Wall", "-Wextra", "-Werror"]
        subprocess.run(
            flags + [
                str(PACKAGE / "src/card-monitor.c"), "-o", str(cls.monitor)
            ],
            check=True,
        )
        subprocess.run(
            flags + [
                str(PACKAGE / "tests/test_metrics.c"), "-o", str(cls.metrics)
            ],
            check=True,
        )

    @classmethod
    def tearDownClass(cls):
        cls.tempdir.cleanup()

    def test_metric_calculations(self):
        subprocess.run([self.metrics], check=True)

    def test_dashboard_updates_and_restores_cursor(self):
        process = subprocess.Popen([self.monitor], stdout=subprocess.PIPE)
        output = bytearray()
        try:
            deadline = time.monotonic() + 6
            while time.monotonic() < deadline:
                ready, _, _ = select.select([process.stdout], [], [], 0.5)
                if ready:
                    output.extend(os.read(process.stdout.fileno(), 4096))
                    if re.search(rb"\x1b\[9;14H\d+\.\d+%", output):
                        break
        finally:
            process.terminate()
            remaining, _ = process.communicate(timeout=5)
            output.extend(remaining)
        self.assertEqual(process.returncode, 0)
        self.assertIn(b"CARD: MONITOR", output)
        self.assertIn(b"Load avg", output)
        self.assertRegex(output, rb"\x1b\[8;14H\d+\.\d+  \d+\.\d+  \d+\.\d+")
        self.assertRegex(output, rb"\x1b\[9;14H\d+\.\d+%")
        self.assertRegex(
            output,
            rb"\x1b\[10;14H\d+\.\d+% used \| \d+\.\d+ / \d+\.\d+ MiB free"
            rb" \(\d+\.\d+ MiB available\)",
        )
        self.assertIn(b"\x1b[?25h", output)
