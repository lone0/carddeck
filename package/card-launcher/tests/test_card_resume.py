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


ROOT = Path(__file__).resolve().parents[3]
PACKAGE = Path(__file__).resolve().parents[1]
PROMPT_SH = ROOT / "board/carddeck/overlay/etc/profile.d/10-prompt.sh"
ENV_LOADER_SH = ROOT / "board/carddeck/overlay/etc/profile.d/20-card-env.sh"
ENV_BASH = ROOT / "board/carddeck/overlay/usr/share/carddeck/card-env.bash"


def write_card(state_dir, card_id, argv, cwd):
    card_dir = Path(state_dir) / "cards" / str(card_id)
    card_dir.mkdir(parents=True, exist_ok=True)
    (card_dir / "argv").write_bytes(b"\0".join(a.encode() for a in argv) + b"\0")
    (card_dir / "cwd").write_text(str(cwd) + "\n")
    return card_dir


def make_fake_tui(path):
    script = Path(path)
    script.write_text("""\
#!/usr/bin/env python3
import os, select, sys, termios, tty

fd = sys.stdin.fileno()
old = termios.tcgetattr(fd)
tty.setcbreak(fd)
try:
    sys.stdout.write(
        f"TUI_UP:{os.getcwd()}|{os.environ.get('EXPORTED_VAR','')}|"
        f"{os.environ.get('INLINE_VAR','')}|{os.environ.get('DISPLAY','')}|"
        f"{' '.join(sys.argv[1:])}\\n"
    )
    sys.stdout.flush()
    while True:
        r, _, _ = select.select([fd], [], [], 0.2)
        if r:
            ch = os.read(fd, 1)
            if not ch or ch == b'q':
                break
finally:
    termios.tcsetattr(fd, termios.TCSADRAIN, old)
""")
    script.chmod(0o755)
    return script


class CardResumeTests(unittest.TestCase):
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

    def spawn_card_bash(self, directory, card_id, dwell_sec, display=":0.0"):
        rcfile = Path(directory) / "test.bashrc"
        rcfile.write_text(f". '{PROMPT_SH}'\n. '{ENV_LOADER_SH}'\n")
        rt = Path(directory) / "rt"
        rt.mkdir(exist_ok=True)
        env = dict(
            os.environ,
            CARDDECK_STATE_DIR=str(directory),
            CARDDECK_CARD_RUN=str(self.card_run),
            CARDDECK_ENV_HOOK=str(ENV_BASH),
            CARDDECK_RESUME_DWELL_SEC=str(dwell_sec),
            XDG_RUNTIME_DIR=str(rt),
            DISPLAY=display,
        )
        master, slave = pty.openpty()

        def attach_ctty():
            os.setsid()
            fcntl.ioctl(0, termios.TIOCSCTTY, 0)

        proc = subprocess.Popen(
            [self.card_run, str(card_id)],
            stdin=slave, stdout=slave, stderr=slave,
            env=env, preexec_fn=attach_ctty,
        )
        return proc, master, slave

    def read_until(self, master, output, needle, timeout=6.0):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            r, _, _ = select.select([master], [], [], 0.05)
            if r:
                try:
                    output.extend(os.read(master, 4096))
                except OSError:
                    break
            if needle in output:
                return
        self.fail(f"timed out waiting for {needle!r}; got {output!r}")

    def test_tui_dwell_auto_restores_with_exact_argv_cwd_and_inline_env(self):
        with tempfile.TemporaryDirectory() as directory:
            workdir = Path(directory) / "proj"
            workdir.mkdir()
            tui = make_fake_tui(Path(directory) / "mock-tui")
            rcfile = Path(directory) / "test.bashrc"
            card_dir = write_card(
                directory, 1,
                ["/bin/bash", "--rcfile", str(rcfile), "-i"],
                directory,
            )

            # Boot 1: cd, export var, launch TUI with inline var + spaced arg, dwell >= 1s, reboot
            proc, master, slave = self.spawn_card_bash(directory, 1, dwell_sec=1, display=":0.0")
            out1 = bytearray()
            try:
                os.write(master, f"cd '{workdir}' && export EXPORTED_VAR=keep_me\n".encode())
                os.write(master, b"printf 'SET_%s\\n' OK\n")
                self.read_until(master, out1, b"SET_OK")
                os.write(master, f"INLINE_VAR=one_off '{tui}' --mode 'two words'\n".encode())
                self.read_until(master, out1, b"TUI_UP:")
                # Wait for dwell >= 1s and auto resume file
                deadline = time.monotonic() + 5.0
                while time.monotonic() < deadline:
                    mf = card_dir / "resume-mode"
                    if mf.exists() and mf.read_text().strip() == "auto":
                        break
                    time.sleep(0.1)
                self.assertEqual((card_dir / "resume-mode").read_text().strip(), "auto")
                self.assertTrue((card_dir / "resume-env.enc").exists())
                # Simulate reboot via SIGTERM
                proc.terminate()
                proc.wait(timeout=5)
            finally:
                if proc.poll() is None:
                    proc.kill(); proc.wait(timeout=5)
                os.close(master); os.close(slave)

            # Boot 2: verify TUI auto-restores with exact cwd, argv, exported + inline env, and fresh DISPLAY
            proc2, master2, slave2 = self.spawn_card_bash(directory, 1, dwell_sec=1, display=":9.0")
            out2 = bytearray()
            try:
                expected = f"TUI_UP:{workdir.resolve()}|keep_me|one_off|:9.0|--mode two words".encode()
                self.read_until(master2, out2, expected)
                # Quit TUI with 'q' -> drops back to restored bash prompt with EXPORTED_VAR intact
                os.write(master2, b"q")
                time.sleep(0.2)
                os.write(master2, b"printf 'BACK:%s|%s\\n' \"$PWD\" \"$EXPORTED_VAR\"\n")
                self.read_until(master2, out2, f"BACK:{workdir.resolve()}|keep_me".encode())
                # Returning to bash clears resume files after debounce (~1.5s)
                deadline = time.monotonic() + 4.0
                while time.monotonic() < deadline and (card_dir / "resume-mode").exists():
                    time.sleep(0.1)
                self.assertFalse((card_dir / "resume-mode").exists())
                proc2.terminate()
                proc2.wait(timeout=5)
            finally:
                if proc2.poll() is None:
                    proc2.kill(); proc2.wait(timeout=5)
                os.close(master2); os.close(slave2)

    def test_pty_hangup_on_terminal_shutdown_preserves_auto_resume(self):
        with tempfile.TemporaryDirectory() as directory:
            tui = make_fake_tui(Path(directory) / "mock-tui")
            rcfile = Path(directory) / "test.bashrc"
            card_dir = write_card(
                directory, 4,
                ["/bin/bash", "--rcfile", str(rcfile), "-i"],
                directory,
            )

            # Boot 1: simulate real reboot (killall xterm / foot exit -> PTY master close + SIGHUP)
            proc, master, slave = self.spawn_card_bash(directory, 4, dwell_sec=1, display=":0.0")
            out1 = bytearray()
            master_closed = False
            try:
                os.write(master, f"INLINE_VAR=survive_hup '{tui}' --file /etc/fstab\n".encode())
                self.read_until(master, out1, b"TUI_UP:")
                deadline = time.monotonic() + 5.0
                while time.monotonic() < deadline:
                    mf = card_dir / "resume-mode"
                    if mf.exists() and mf.read_text().strip() == "auto":
                        break
                    time.sleep(0.1)
                self.assertEqual((card_dir / "resume-mode").read_text().strip(), "auto")
                # Closing PTY master triggers SIGHUP + EIO on tcgetpgrp (real xterm/foot shutdown)
                os.close(master)
                master_closed = True
                proc.wait(timeout=5)
            finally:
                if proc.poll() is None:
                    proc.kill(); proc.wait(timeout=5)
                if not master_closed:
                    os.close(master)
                os.close(slave)

            # resume-mode must survive PTY hangup/SIGHUP and auto-restore on next boot
            self.assertTrue((card_dir / "resume-mode").exists())
            self.assertEqual((card_dir / "resume-mode").read_text().strip(), "auto")

            proc2, master2, slave2 = self.spawn_card_bash(directory, 4, dwell_sec=1, display=":1.0")
            out2 = bytearray()
            try:
                expected = f"TUI_UP:{Path(directory).resolve()}||survive_hup|:1.0|--file /etc/fstab".encode()
                self.read_until(master2, out2, expected)
                os.write(master2, b"q")
                time.sleep(0.2)
                proc2.terminate()
                proc2.wait(timeout=5)
            finally:
                if proc2.poll() is None:
                    proc2.kill(); proc2.wait(timeout=5)
                os.close(master2); os.close(slave2)

    def test_short_dwell_tui_shows_hint_and_history_without_autorun(self):
        with tempfile.TemporaryDirectory() as directory:
            tui = make_fake_tui(Path(directory) / "mock-tui")
            rcfile = Path(directory) / "test.bashrc"
            card_dir = write_card(
                directory, 2,
                ["/bin/bash", "--rcfile", str(rcfile), "-i"],
                directory,
            )

            # Boot 1: TUI runs < 60s dwell -> saved as hint only
            proc, master, slave = self.spawn_card_bash(directory, 2, dwell_sec=60)
            out1 = bytearray()
            try:
                os.write(master, f"'{tui}' short_arg\n".encode())
                self.read_until(master, out1, b"TUI_UP:")
                deadline = time.monotonic() + 5.0
                while time.monotonic() < deadline and not (card_dir / "resume-mode").exists():
                    time.sleep(0.1)
                self.assertEqual((card_dir / "resume-mode").read_text().strip(), "hint")
                proc.terminate()
                proc.wait(timeout=5)
            finally:
                if proc.poll() is None:
                    proc.kill(); proc.wait(timeout=5)
                os.close(master); os.close(slave)

            # Boot 2: must NOT auto-run TUI; prints hint banner and loads bash history
            proc2, master2, slave2 = self.spawn_card_bash(directory, 2, dwell_sec=60)
            out2 = bytearray()
            try:
                self.read_until(master2, out2, b"before reboot this card ran:")
                self.assertIn(b"short_arg", out2)
                self.assertNotIn(b"TUI_UP:", out2)
                os.write(master2, b"printf 'HIST:%s\\n' \"$(fc -ln -1)\"\n")
                self.read_until(master2, out2, b"short_arg")
                proc2.terminate()
                proc2.wait(timeout=5)
            finally:
                if proc2.poll() is None:
                    proc2.kill(); proc2.wait(timeout=5)
                os.close(master2); os.close(slave2)

    def test_cooked_cli_command_never_auto_runs_even_after_dwell(self):
        with tempfile.TemporaryDirectory() as directory:
            rcfile = Path(directory) / "test.bashrc"
            card_dir = write_card(
                directory, 3,
                ["/bin/bash", "--rcfile", str(rcfile), "-i"],
                directory,
            )

            proc, master, slave = self.spawn_card_bash(directory, 3, dwell_sec=1)
            out1 = bytearray()
            try:
                os.write(master, b"sleep 30\n")
                time.sleep(2.2)
                self.assertTrue((card_dir / "resume-mode").exists())
                # Cooked-mode CLI (ICANON=1) must stay 'hint', never 'auto'
                self.assertEqual((card_dir / "resume-mode").read_text().strip(), "hint")
                proc.terminate()
                proc.wait(timeout=5)
            finally:
                if proc.poll() is None:
                    proc.kill(); proc.wait(timeout=5)
                os.close(master); os.close(slave)

    def test_event_driven_card_run_zero_wakeups_when_idle_and_after_dwell(self):
        def vctx(pid):
            for line in Path(f"/proc/{pid}/status").read_text().splitlines():
                if line.startswith("voluntary_ctxt_switches:"):
                    return int(line.split()[1])
            return -1

        with tempfile.TemporaryDirectory() as directory:
            tui = make_fake_tui(Path(directory) / "mock-tui")
            rcfile = Path(directory) / "test.bashrc"
            card_dir = write_card(
                directory, 5,
                ["/bin/bash", "--rcfile", str(rcfile), "-i"],
                directory,
            )

            proc, master, slave = self.spawn_card_bash(directory, 5, dwell_sec=1)
            out = bytearray()
            try:
                os.write(master, b"printf 'IDLE_%s\\n' READY\n")
                self.read_until(master, out, b"IDLE_READY")
                # Let PROMPT_COMMAND SIGUSR1 settle, then verify 0 wakeups for 1.5s while idle
                time.sleep(0.3)
                v1 = vctx(proc.pid)
                time.sleep(1.5)
                v2 = vctx(proc.pid)
                self.assertEqual(v2 - v1, 0, f"card-run woke {v2 - v1} times while idle")

                # Launch TUI -> DEBUG trap SIGUSR2 wakes card-run -> one-shot dwell upgrades to auto
                os.write(master, f"'{tui}' --dwell-test\n".encode())
                self.read_until(master, out, b"TUI_UP:")
                deadline = time.monotonic() + 4.0
                while time.monotonic() < deadline:
                    mf = card_dir / "resume-mode"
                    if mf.exists() and mf.read_text().strip() == "auto":
                        break
                    time.sleep(0.05)
                self.assertEqual((card_dir / "resume-mode").read_text().strip(), "auto")

                # After auto-resume is saved, card-run must sleep with 0 wakeups while TUI runs
                time.sleep(0.2)
                v3 = vctx(proc.pid)
                time.sleep(1.5)
                v4 = vctx(proc.pid)
                self.assertEqual(v4 - v3, 0, f"card-run woke {v4 - v3} times after dwell")

                # Quitting TUI sends PROMPT_COMMAND SIGUSR1 -> resume-mode cleared immediately
                os.write(master, b"q")
                deadline = time.monotonic() + 2.0
                while time.monotonic() < deadline and (card_dir / "resume-mode").exists():
                    time.sleep(0.05)
                self.assertFalse((card_dir / "resume-mode").exists())
                proc.terminate()
                proc.wait(timeout=5)
            finally:
                if proc.poll() is None:
                    proc.kill(); proc.wait(timeout=5)
                os.close(master); os.close(slave)
