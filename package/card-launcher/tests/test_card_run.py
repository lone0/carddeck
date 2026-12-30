import fcntl
import os
from pathlib import Path
import pty
import select
import subprocess
import tempfile
import termios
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

    def test_live_foreground_app_tracking_and_crash_label(self):
        with tempfile.TemporaryDirectory() as directory:
            rt = Path(directory) / "run"
            rt.mkdir()
            write_card(directory, 5, ["/bin/bash", "--norc", "--noprofile", "-i"], directory)
            env = dict(os.environ, CARDDECK_STATE_DIR=directory, XDG_RUNTIME_DIR=str(rt))
            master, slave = pty.openpty()
            def attach_ctty():
                os.setsid()
                fcntl.ioctl(0, termios.TIOCSCTTY, 0)

            proc = subprocess.Popen(
                [self.card_run, "5"], stdin=slave, stdout=slave, stderr=slave,
                env=env, preexec_fn=attach_ctty,
            )
            fg_file = rt / "carddeck-fg-5"

            def wait_fg(expected, timeout=5.0):
                deadline = time.monotonic() + timeout
                while time.monotonic() < deadline:
                    if fg_file.exists() and expected in fg_file.read_text().strip():
                        return fg_file.read_text().strip()
                    time.sleep(0.05)
                got = fg_file.read_text().strip() if fg_file.exists() else "<missing>"
                self.fail(f"timed out waiting for fg containing {expected!r}; got {got!r}")

            try:
                self.assertEqual(wait_fg("bash"), "bash")
                # Start a foreground job inside bash -> card-run detects it via tcgetpgrp!
                os.write(master, b"sleep 30\n")
                self.assertEqual(wait_fg("sleep"), "sleep 30")
                # Interrupt foreground job -> returns to bash
                os.write(master, b"\x03")
                self.assertEqual(wait_fg("bash"), "bash")
                # Exit shell cleanly -> fg file removed
                os.write(master, b"exit 0\n")
                self.assertEqual(proc.wait(timeout=5), 0)
                self.assertFalse(fg_file.exists())
            finally:
                if proc.poll() is None:
                    proc.terminate()
                    proc.wait(timeout=5)
                os.close(master)
                os.close(slave)

    def test_direct_app_fg_label_never_shows_card_run(self):
        with tempfile.TemporaryDirectory() as directory:
            rt = Path(directory) / "run"
            rt.mkdir()
            write_card(directory, 7, ["sleep", "30"], directory)
            env = dict(os.environ, CARDDECK_STATE_DIR=directory, XDG_RUNTIME_DIR=str(rt))
            proc = subprocess.Popen([self.card_run, "7"], env=env)
            fg_file = rt / "carddeck-fg-7"
            try:
                deadline = time.monotonic() + 3.0
                while time.monotonic() < deadline and not fg_file.exists():
                    time.sleep(0.02)
                self.assertTrue(fg_file.exists())
                self.assertEqual(fg_file.read_text().strip(), "sleep 30")
                proc.terminate()
                proc.wait(timeout=5)
            finally:
                if proc.poll() is None:
                    proc.kill()
                    proc.wait(timeout=5)
