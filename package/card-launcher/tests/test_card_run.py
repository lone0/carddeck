import os
from pathlib import Path
import pty
import select
import subprocess
import tempfile
import time
import unittest


PACKAGE = Path(__file__).resolve().parents[1]


def write_card(state_dir, card_id, argv, cwd):
    card_dir = Path(state_dir) / "cards" / str(card_id)
    card_dir.mkdir(parents=True, exist_ok=True)
    (card_dir / "argv").write_bytes(b"\0".join(a.encode() for a in argv) + b"\0")
    (card_dir / "cwd").write_text(str(cwd) + "\n")
    return card_dir


class CardRunTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tempdir = tempfile.TemporaryDirectory()
        cls.card_run = Path(cls.tempdir.name) / "card-run"
        subprocess.run(
            ["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
             str(PACKAGE / "src/card-run.c"), "-o", str(cls.card_run)],
            check=True,
        )

    @classmethod
    def tearDownClass(cls):
        cls.tempdir.cleanup()

    def test_clean_exit_and_cwd_restore(self):
        with tempfile.TemporaryDirectory() as directory:
            target = Path(directory) / "work"
            target.mkdir()
            write_card(directory, 1, ["/bin/sh", "-c", "pwd"], target)
            env = dict(os.environ, CARDDECK_STATE_DIR=directory)
            result = subprocess.run(
                [self.card_run, "1"], capture_output=True, text=True, env=env, timeout=5
            )
            self.assertEqual(result.returncode, 0)
            self.assertEqual(result.stdout.strip(), str(target.resolve()))

    def test_live_cwd_saved_on_shutdown(self):
        with tempfile.TemporaryDirectory() as directory:
            start = Path(directory) / "start"
            dest = Path(directory) / "dest"
            start.mkdir()
            dest.mkdir()
            marker = Path(directory) / "ready"
            card_dir = write_card(
                directory, 2,
                ["/bin/sh", "-c", f"cd '{dest}' && : > '{marker}' && sleep 30"],
                start,
            )
            env = dict(os.environ, CARDDECK_STATE_DIR=directory)
            proc = subprocess.Popen([self.card_run, "2"], env=env)
            try:
                deadline = time.monotonic() + 5
                while time.monotonic() < deadline and not marker.exists():
                    time.sleep(0.05)
                self.assertTrue(marker.exists())
                proc.terminate()
                proc.wait(timeout=5)
            finally:
                if proc.poll() is None:
                    proc.kill()
                    proc.wait(timeout=5)
            self.assertEqual(
                (card_dir / "cwd").read_text().strip(),
                str(dest.resolve()),
            )

    def test_crash_retains_output_and_enter_restarts(self):
        with tempfile.TemporaryDirectory() as directory:
            flag = Path(directory) / "succeed"
            write_card(
                directory, 3,
                ["/bin/sh", "-c",
                 f"if [ -e '{flag}' ]; then echo RECOVERED; exit 0; "
                 "else echo BOOM_ERR >&2; exit 42; fi"],
                directory,
            )
            env = dict(os.environ, CARDDECK_STATE_DIR=directory)
            master, slave = pty.openpty()
            proc = subprocess.Popen(
                [self.card_run, "3"], stdin=slave, stdout=slave, stderr=slave, env=env
            )
            output = bytearray()

            def read_until(needle, timeout=5):
                deadline = time.monotonic() + timeout
                while time.monotonic() < deadline:
                    ready, _, _ = select.select([master], [], [], 0.05)
                    if ready:
                        output.extend(os.read(master, 4096))
                    if needle in output:
                        return
                self.fail(f"timed out waiting for {needle!r}; got {output!r}")

            try:
                read_until(b"Press Enter to restart")
                self.assertIn(b"BOOM_ERR", output)
                self.assertIn(b"exited with status 42", output)
                self.assertIsNone(proc.poll())
                # Press Enter to restart after fixing failure condition
                flag.touch()
                os.write(master, b"\n")
                read_until(b"RECOVERED")
                self.assertEqual(proc.wait(timeout=5), 0)
            finally:
                if proc.poll() is None:
                    proc.terminate()
                    proc.wait(timeout=5)
                os.close(master)
                os.close(slave)

    def test_missing_cwd_falls_back(self):
        with tempfile.TemporaryDirectory() as directory:
            home = Path(directory) / "home"
            home.mkdir()
            write_card(directory, 4, ["/bin/sh", "-c", "pwd"], Path(directory) / "gone")
            env = dict(os.environ, CARDDECK_STATE_DIR=directory, HOME=str(home))
            result = subprocess.run(
                [self.card_run, "4"], capture_output=True, text=True, env=env, timeout=5
            )
            self.assertEqual(result.returncode, 0)
            self.assertEqual(result.stdout.strip(), str(home.resolve()))
            self.assertIn("unavailable", result.stderr)
