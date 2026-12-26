import os
from pathlib import Path
import pty
import re
import select
import subprocess
import tempfile
import termios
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
                    if re.search(rb"\x1b\[7;14H\d+\.\d+%", output):
                        break
        finally:
            process.terminate()
            remaining, _ = process.communicate(timeout=5)
            output.extend(remaining)
        self.assertEqual(process.returncode, 0)
        self.assertIn(b"CARD: MONITOR", output)
        self.assertIn(b"Hardware :", output)
        self.assertNotIn(b"Hostname :", output)
        self.assertNotIn(b"This is a fullscreen terminal card", output)
        self.assertIn(b"Load avg", output)
        self.assertRegex(output, rb"\x1b\[6;14H\d+\.\d+  \d+\.\d+  \d+\.\d+")
        self.assertRegex(output, rb"\x1b\[7;14H\d+\.\d+%")
        self.assertRegex(
            output,
            rb"\x1b\[8;14H\d+\.\d+% used \| \d+\.\d+ / \d+\.\d+ MiB free"
            rb" \(\d+\.\d+ MiB available\)",
        )
        self.assertIn(b"\x1b[?25h", output)

    def test_button_and_keyboard_activate_btop_and_restore_terminal(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            calls = path / "calls"
            helper = path / "carddeck-btop"
            helper.write_text('#!/bin/sh\nprintf "launch\\n" >> "$CALLS"\n')
            helper.chmod(0o755)
            env = dict(os.environ, PATH=directory + os.pathsep + os.environ["PATH"],
                       CALLS=str(calls))
            master, slave = pty.openpty()
            original = termios.tcgetattr(slave)
            process = subprocess.Popen(
                [self.monitor], stdin=slave, stdout=slave, stderr=slave, env=env
            )
            output = bytearray()

            def wait_for(predicate, timeout=5):
                deadline = time.monotonic() + timeout
                while time.monotonic() < deadline:
                    ready, _, _ = select.select([master], [], [], 0.05)
                    if ready:
                        output.extend(os.read(master, 4096))
                    if predicate():
                        return
                self.fail("timed out waiting for monitor")

            def count():
                return len(calls.read_text().splitlines()) if calls.exists() else 0

            try:
                wait_for(lambda: b"\x1b[?1006h" in output)
                self.assertIn(b"[ Open btop ]", output)
                os.write(master, b"\x1b[<0;2;18M\x1b[<0;3;19M"
                         b"\x1b[<0;3;18m\x1b[<64;3;18M")
                time.sleep(0.2)
                self.assertEqual(count(), 0)
                os.write(master, b"\x1b[<0;15;")
                time.sleep(2.2)
                os.write(master, b"18M")
                wait_for(lambda: count() == 1)
                os.write(master, b"b")
                wait_for(lambda: count() == 2)
            finally:
                process.terminate()
                process.wait(timeout=5)
                while select.select([master], [], [], 0)[0]:
                    output.extend(os.read(master, 4096))
                restored = termios.tcgetattr(slave)
                os.close(master)
                os.close(slave)
            self.assertEqual(process.returncode, 0)
            self.assertEqual(restored, original)
            self.assertIn(b"\x1b[?1000l\x1b[?1006l", output)
