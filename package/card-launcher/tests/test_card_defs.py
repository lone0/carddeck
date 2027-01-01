import fcntl
import json
import os
from pathlib import Path
import pty
import select
import signal
import subprocess
import tempfile
import termios
import time
import unittest


ROOT = Path(__file__).resolve().parents[3]
PACKAGE = Path(__file__).resolve().parents[1]
CARDDECK_BIN = ROOT / "board/carddeck/overlay/usr/bin/carddeck"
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
    line = (
        f"TUI_RUN:{os.getcwd()}|{os.environ.get('LEARNED_VAR','')}|"
        f"{os.environ.get('INLINE_SECRET','')}|{os.environ.get('DISPLAY','')}|"
        f"{' '.join(sys.argv[1:])}\\n"
    )
    sys.stdout.write(line)
    sys.stdout.flush()
    marker = os.environ.get("TUI_MARKER_FILE")
    if marker:
        with open(marker, "w") as f:
            f.write(line)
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


class CardDefsAndLearnedShortcutsTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tempdir = tempfile.TemporaryDirectory()
        cls.launcher = Path(cls.tempdir.name) / "card-launcher"
        cls.card_run = Path(cls.tempdir.name) / "card-run"
        subprocess.run(
            ["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
             str(PACKAGE / "src/card-launcher.c"),
             str(PACKAGE / "src/wifi_ctl.c"),
             str(PACKAGE / "src/wifi_popup.c"),
             "-o", str(cls.launcher)],
            check=True,
        )
        subprocess.run(
            ["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
             str(PACKAGE / "src/card-run.c"), "-o", str(cls.card_run)],
            check=True,
        )

    @classmethod
    def tearDownClass(cls):
        cls.tempdir.cleanup()

    def make_mock_wm(self, directory, exec_card_run=False):
        path = Path(directory)
        wm = path / "carddeck-wm"
        if exec_card_run:
            spawn_body = """\
        id=$1; title=$2; shift 2
        [ "${1:-}" = "--" ] && shift
        printf 'spawn %s %s\\n' "$id" "$title" >> "$WM_LOG"
        printf '%s\\n' "$$" > "$WM_PIDS/$id"
        exec "$@"
"""
        else:
            spawn_body = """\
        id=$1; title=$2; shift 2
        [ "${1:-}" = "--" ] && shift
        printf 'spawn %s %s\\n' "$id" "$title" >> "$WM_LOG"
        printf '%s\\n' "$$" > "$WM_PIDS/$id"
        exec sleep 60
"""
        wm.write_text(f"""\
#!/bin/sh
cmd=$1; shift
case "$cmd" in
    spawn)
{spawn_body}        ;;
    focus)
        printf 'focus %s\\n' "$1" >> "$WM_LOG"
        ;;
    focus-launcher)
        printf 'focus-launcher\\n' >> "$WM_LOG"
        ;;
    wait)
        ;;
    ping)
        exit 0
        ;;
    slots)
        exit 0
        ;;
esac
""")
        wm.chmod(0o755)
        pids = path / "pids"
        pids.mkdir()
        log = path / "wm.log"
        state = path / "state"
        sock = path / "launcher.sock"
        user_defs = path / "user_cards.d"
        user_defs.mkdir()
        env = dict(
            os.environ,
            PATH=str(path) + os.pathsep + os.environ["PATH"],
            CARDDECK_STATE_DIR=str(state),
            CARDDECK_SOCKET=str(sock),
            CARDDECK_CARD_RUN=str(self.card_run),
            CARDDECK_USER_DEFS_DIR=str(user_defs),
            CARDDECK_REAP_DEBOUNCE_MS="30",
            WM_LOG=str(log),
            WM_PIDS=str(pids),
        )
        return env, state, user_defs, log, pids

    def test_user_card_definitions_persistence_and_no_eternal_builtins(self):
        with tempfile.TemporaryDirectory() as directory:
            env, state, user_defs, log, pids = self.make_mock_wm(directory)
            env["CARDDECK_NO_FACTORY_SEED"] = "1"
            # User/agent defines a persistent card "Notes" ('e') and an ephemeral card "Top" ('t')
            (user_defs / "30-notes.card").write_text(
                "name=Notes\nkey=e\ncmd=nano \"/tmp/my notes.md\"\n"
                f"cwd={directory}\npersistent=true\nsingleton=true\n"
            )
            (user_defs / "40-top.card").write_text(
                "name=Top\nkey=t\ncmd=top\npersistent=false\nsingleton=true\n"
            )
            master, slave = pty.openpty()
            proc = subprocess.Popen(
                [self.launcher], stdin=slave, stdout=slave, stderr=slave, env=env
            )
            out = bytearray()

            def wait_for(pred, timeout=5.0):
                deadline = time.monotonic() + timeout
                while time.monotonic() < deadline:
                    r, _, _ = select.select([master], [], [], 0.05)
                    if r:
                        out.extend(os.read(master, 4096))
                    if pred():
                        return
                self.fail(f"timed out; out={out!r}")

            try:
                wait_for(lambda: b"Open Cards" in out and b"Notes" in out and b"Top" in out)
                # No eternal built-in cards exist when not pre-learned/user-defined
                self.assertNotIn(b"[n]", out)
                self.assertNotIn(b"[b]", out)
                # Press 'e' -> opens Notes card with exact quoted argv + cwd + persisted to deck
                os.write(master, b"e")
                wait_for(lambda: log.exists() and "spawn 1 CardDeck-Notes" in log.read_text())
                self.assertEqual(
                    (state / "cards/1/argv").read_bytes(),
                    b"nano\0/tmp/my notes.md\0",
                )
                self.assertEqual((state / "cards/1/cwd").read_text().strip(), directory)
                self.assertEqual((state / "deck").read_text().splitlines(), ["1"])
                # Press 't' -> opens ephemeral Top card, NOT written to persistent deck
                os.write(master, b"t")
                wait_for(lambda: "spawn 2 CardDeck-Top" in log.read_text())
                self.assertEqual((state / "deck").read_text().splitlines(), ["1"])
            finally:
                proc.terminate()
                proc.wait(timeout=5)
                for p in pids.iterdir():
                    if p.name.isdigit():
                        try:
                            os.kill(int(p.read_text().strip()), signal.SIGTERM)
                        except ProcessLookupError:
                            pass
                os.close(master)
                os.close(slave)

    def test_auto_learned_tui_shortcut_2_runs_encrypted_env_replay_and_fadeout(self):
        with tempfile.TemporaryDirectory() as directory:
            workdir = Path(directory) / "work"
            workdir.mkdir()
            tui = make_fake_tui(Path(directory) / "freq-tui")
            rcfile = Path(directory) / "test.bashrc"
            rcfile.write_text(f". '{PROMPT_SH}'\n. '{ENV_LOADER_SH}'\n")

            env, state, _, log, pids = self.make_mock_wm(directory)
            rt = Path(directory) / "rt"
            rt.mkdir()
            card_dir = write_card(
                state, 10,
                ["/bin/bash", "--rcfile", str(rcfile), "-i"],
                workdir,
            )

            # Run a TUI twice inside a shell card (dwell=1s) to reach min_runs=2
            run_env = dict(
                env,
                CARDDECK_ENV_HOOK=str(ENV_BASH),
                CARDDECK_RESUME_DWELL_SEC="1",
                XDG_RUNTIME_DIR=str(rt),
                DISPLAY=":0.0",
            )
            master, slave = pty.openpty()

            def attach_ctty():
                os.setsid()
                fcntl.ioctl(0, termios.TIOCSCTTY, 0)

            cr = subprocess.Popen(
                [self.card_run, "10"], stdin=slave, stdout=slave, stderr=slave,
                env=run_env, preexec_fn=attach_ctty,
            )
            out = bytearray()

            def read_until(needle, timeout=6.0):
                deadline = time.monotonic() + timeout
                while time.monotonic() < deadline:
                    r, _, _ = select.select([master], [], [], 0.05)
                    if r:
                        out.extend(os.read(master, 4096))
                    if needle in out:
                        return
                self.fail(f"timed out waiting for {needle!r}; out={out!r}")

            try:
                os.write(master, b"export LEARNED_VAR=from_card\n")
                # Qualifying Run 1 -> shortcut recorded with count=1 (not yet shown on launcher)
                os.write(master, f"INLINE_SECRET=s3cr3t '{tui}' --view main\n".encode())
                read_until(b"TUI_RUN:")
                sc_root = state / "shortcuts"
                deadline = time.monotonic() + 5.0
                while time.monotonic() < deadline:
                    if sc_root.exists() and any((d / "meta").exists() for d in sc_root.iterdir()):
                        break
                    time.sleep(0.05)
                sc_dirs = [d for d in sc_root.iterdir() if (d / "meta").exists()]
                self.assertEqual(len(sc_dirs), 1)
                sc_dir = sc_dirs[0]
                self.assertIn("count=1", (sc_dir / "meta").read_text())
                self.assertTrue((sc_dir / "env.enc").exists())
                # Verify secret is encrypted on disk (not plaintext)
                self.assertNotIn(b"s3cr3t", (sc_dir / "env.enc").read_bytes())

                # Quit Run 1
                os.write(master, b"q")
                time.sleep(0.3)

                # Verify launcher does NOT show shortcut yet when count=1
                env_l = dict(env, CARDDECK_NO_FACTORY_SEED="1", DISPLAY=":5.0")
                lm1, ls1 = pty.openpty()
                lp1 = subprocess.Popen([self.launcher], stdin=ls1, stdout=ls1, stderr=ls1, env=env_l)
                lout1 = bytearray()
                try:
                    deadline = time.monotonic() + 4.0
                    while time.monotonic() < deadline and b"Open Cards" not in lout1:
                        if select.select([lm1], [], [], 0.05)[0]:
                            lout1.extend(os.read(lm1, 4096))
                    self.assertNotIn(b"freq-tui", lout1)
                finally:
                    lp1.terminate(); lp1.wait(timeout=5)
                    os.close(lm1); os.close(ls1)

                # Qualifying Run 2 -> count=2 -> promoted onto launcher!
                out.clear()
                os.write(master, f"INLINE_SECRET=s3cr3t '{tui}' --view main\n".encode())
                read_until(b"TUI_RUN:")
                deadline = time.monotonic() + 5.0
                while time.monotonic() < deadline and "count=2" not in (sc_dir / "meta").read_text():
                    time.sleep(0.05)
                self.assertIn("count=2", (sc_dir / "meta").read_text())
                os.write(master, b"q")
                time.sleep(0.2)
                cr.terminate(); cr.wait(timeout=5)
            finally:
                if cr.poll() is None:
                    cr.kill(); cr.wait(timeout=5)
                os.close(master); os.close(slave)

            # Now launch card-launcher with count=2: shortcut appears on first-letter key 'p' (python3 freq-tui)
            lm2, ls2 = pty.openpty()
            marker = Path(directory) / "replayed.txt"
            env_l2 = dict(env, CARDDECK_NO_FACTORY_SEED="1", DISPLAY=":7.0", TUI_MARKER_FILE=str(marker))
            lp2 = subprocess.Popen([self.launcher], stdin=ls2, stdout=ls2, stderr=ls2, env=env_l2)
            lout2 = bytearray()
            try:
                deadline = time.monotonic() + 4.0
                while time.monotonic() < deadline and b"freq-tui" not in lout2:
                    if select.select([lm2], [], [], 0.05)[0]:
                        lout2.extend(os.read(lm2, 4096))
                self.assertIn(b"[p]", lout2)
                self.assertIn(b"freq-tui", lout2)
                self.assertIn(b"learned x2", lout2)
                # Press 'p' -> opens lifecycle-managed persistent card with copied launch-env.enc and bumps count=3
                os.write(lm2, b"p")
                deadline = time.monotonic() + 4.0
                while time.monotonic() < deadline and (not log.exists() or "spawn 1 " not in log.read_text()):
                    if select.select([lm2], [], [], 0.05)[0]:
                        lout2.extend(os.read(lm2, 4096))
                self.assertIn("spawn 1 CardDeck-python3 freq-tui", log.read_text())
                self.assertTrue((state / "cards/1/launch-env.enc").exists())
                self.assertIn("count=3", (sc_dir / "meta").read_text())
                # Lifecycle-managed card persists in deck while open
                self.assertEqual((state / "deck").read_text().splitlines(), ["1"])
            finally:
                lp2.terminate(); lp2.wait(timeout=5)
                for p in pids.iterdir():
                    if p.name.isdigit():
                        try:
                            os.kill(int(p.read_text().strip()), signal.SIGTERM)
                        except ProcessLookupError:
                            pass
                os.close(lm2); os.close(ls2)

            # Execute card-run on card 1 (created by launcher from learned shortcut) and verify encrypted env + cwd + fresh DISPLAY!
            cm, cs = pty.openpty()
            cp = subprocess.Popen(
                [self.card_run, "1"], stdin=cs, stdout=cs, stderr=cs,
                env=dict(env_l2, DISPLAY=":7.0"),
            )
            cout = bytearray()
            try:
                deadline = time.monotonic() + 4.0
                while time.monotonic() < deadline and not marker.exists():
                    if select.select([cm], [], [], 0.05)[0]:
                        cout.extend(os.read(cm, 4096))
                self.assertTrue(marker.exists())
                self.assertEqual(
                    marker.read_text().strip(),
                    f"TUI_RUN:{workdir.resolve()}|from_card|s3cr3t|:7.0|--view main",
                )
                os.write(cm, b"q")
                self.assertEqual(cp.wait(timeout=5), 0)
            finally:
                if cp.poll() is None:
                    cp.kill(); cp.wait(timeout=5)
                os.close(cm); os.close(cs)

            # Fade-out test: set last_used to 31 days ago -> shortcut disappears from Launch section
            old_ts = int(time.time()) - 31 * 86400
            (sc_dir / "meta").write_text(f"count=5\nfirst_used={old_ts}\nlast_used={old_ts}\n")
            lm3, ls3 = pty.openpty()
            lp3 = subprocess.Popen([self.launcher], stdin=ls3, stdout=ls3, stderr=ls3, env=env_l2)
            lout3 = bytearray()
            try:
                deadline = time.monotonic() + 4.0
                while time.monotonic() < deadline and b"Open Cards" not in lout3:
                    if select.select([lm3], [], [], 0.05)[0]:
                        lout3.extend(os.read(lm3, 4096))
                launch_section = bytes(lout3).split(b"Open Cards", 1)[0]
                self.assertNotIn(b"freq-tui", launch_section)
                self.assertIn(b"none yet", launch_section)
            finally:
                lp3.terminate(); lp3.wait(timeout=5)
                for p in pids.iterdir():
                    if p.name.isdigit():
                        try:
                            os.kill(int(p.read_text().strip()), signal.SIGTERM)
                        except ProcessLookupError:
                            pass
                os.close(lm3); os.close(ls3)

    def test_cli_defs_and_shortcuts_json_define_promote_and_forget(self):
        with tempfile.TemporaryDirectory() as directory:
            state = Path(directory) / "state"
            user_defs = Path(directory) / "user.d"
            sc_dir = state / "shortcuts" / "deadbeef01234567"
            sc_dir.mkdir(parents=True)
            now = int(time.time())
            (sc_dir / "title").write_text("htop\n")
            (sc_dir / "argv").write_bytes(b"htop\0--tree\0")
            (sc_dir / "cwd").write_text("/var/log\n")
            (sc_dir / "meta").write_text(f"count=4\nfirst_used={now - 100}\nlast_used={now}\n")

            env = dict(
                os.environ,
                CARDDECK_STATE_DIR=str(state),
                CARDDECK_USER_DEFS_DIR=str(user_defs),
            )
            # 1. carddeck defs list --json (empty before user/agent defines any)
            res = subprocess.run([CARDDECK_BIN, "defs", "list", "--json"],
                                 capture_output=True, text=True, env=env, check=True)
            self.assertEqual(json.loads(res.stdout), [])

            # 2. carddeck defs define -> creates user/agent .card
            subprocess.run(
                [CARDDECK_BIN, "defs", "define", "30-logs", "--name", "Logs",
                 "--key", "l", "--cwd", "/var/log", "--ephemeral", "--singleton",
                 "--", "tail", "-f", "/var/log/messages"],
                env=env, check=True, stdout=subprocess.DEVNULL,
            )
            self.assertTrue((user_defs / "30-logs.card").exists())
            res = subprocess.run([CARDDECK_BIN, "defs", "list", "--json"],
                                 capture_output=True, text=True, env=env, check=True)
            self.assertEqual([d["id"] for d in json.loads(res.stdout)], ["30-logs"])

            # 3. carddeck shortcuts list --json
            res = subprocess.run([CARDDECK_BIN, "shortcuts", "list", "--json"],
                                 capture_output=True, text=True, env=env, check=True)
            scs = json.loads(res.stdout)
            self.assertEqual(len(scs), 1)
            self.assertEqual(scs[0]["id"], "deadbeef01234567")
            self.assertEqual(scs[0]["status"], "active")
            self.assertEqual(scs[0]["count"], 4)

            # 4. carddeck shortcuts promote -> creates user-defined .card
            subprocess.run(
                [CARDDECK_BIN, "shortcuts", "promote", "deadbeef01234567",
                 "--name", "ProcTree", "--key", "p", "--persistent"],
                env=env, check=True, stdout=subprocess.DEVNULL,
            )
            promoted = user_defs / "50-deadbeef01234567.card"
            self.assertTrue(promoted.exists())
            text = promoted.read_text()
            self.assertIn("name=ProcTree", text)
            self.assertIn("cmd=htop --tree", text)
            self.assertIn("persistent=true", text)

            # 5. carddeck shortcuts forget + carddeck defs remove
            subprocess.run([CARDDECK_BIN, "shortcuts", "forget", "deadbeef01234567"],
                           env=env, check=True, stdout=subprocess.DEVNULL)
            self.assertFalse(sc_dir.exists())
            subprocess.run([CARDDECK_BIN, "defs", "remove", "30-logs"],
                           env=env, check=True, stdout=subprocess.DEVNULL)
            self.assertFalse((user_defs / "30-logs.card").exists())

    def test_empty_arguments_preserved_across_define_promote_launcher_and_card_run(self):
        with tempfile.TemporaryDirectory() as directory:
            env, state, user_defs, log, pids = self.make_mock_wm(directory)
            env["CARDDECK_NO_FACTORY_SEED"] = "1"

            # 1. carddeck defs define preserves empty arguments (e.g. grep -n '' file)
            subprocess.run(
                [CARDDECK_BIN, "defs", "define", "10-grep", "--name", "GrepEmpty",
                 "--key", "g", "--", "grep", "-n", "", "file"],
                env=env, check=True, stdout=subprocess.DEVNULL,
            )
            def_text = (user_defs / "10-grep.card").read_text()
            self.assertIn('cmd=grep -n "" file\n', def_text)

            # 2. carddeck shortcuts promote preserves empty arguments (middle and trailing)
            sc_dir = state / "shortcuts" / "aabbccdd11223344"
            sc_dir.mkdir(parents=True)
            now = int(time.time())
            (sc_dir / "title").write_text("grep empty\n")
            (sc_dir / "argv").write_bytes(b"grep\0-n\0\0file\0\0")
            (sc_dir / "cwd").write_text(directory + "\n")
            (sc_dir / "meta").write_text(f"count=3\nfirst_used={now}\nlast_used={now}\n")
            subprocess.run(
                [CARDDECK_BIN, "shortcuts", "promote", "aabbccdd11223344",
                 "--name", "PromotedGrep", "--key", "p"],
                env=env, check=True, stdout=subprocess.DEVNULL,
            )
            prom_text = (user_defs / "50-aabbccdd11223344.card").read_text()
            self.assertIn('cmd=grep -n "" file ""\n', prom_text)

            # 3. card-launcher preserves empty args when launching both user .card and NUL shortcut
            # Also add a separate NUL-only shortcut (not promoted) to exercise load_nul_argv_into_def directly
            sc_dir2 = state / "shortcuts" / "11223344aabbccdd"
            sc_dir2.mkdir(parents=True)
            (sc_dir2 / "title").write_text("awk empty\n")
            (sc_dir2 / "argv").write_bytes(b"awk\0-F\0\0{print}\0")
            (sc_dir2 / "cwd").write_text(directory + "\n")
            (sc_dir2 / "meta").write_text(f"count=3\nfirst_used={now}\nlast_used={now}\n")

            master, slave = pty.openpty()
            proc = subprocess.Popen(
                [self.launcher], stdin=slave, stdout=slave, stderr=slave, env=env
            )
            out = bytearray()
            try:
                deadline = time.monotonic() + 5.0
                while time.monotonic() < deadline and b"awk empty" not in out:
                    if select.select([master], [], [], 0.05)[0]:
                        out.extend(os.read(master, 4096))
                # Launch user def 'g' (grep -n "" file)
                os.write(master, b"g")
                deadline = time.monotonic() + 5.0
                while time.monotonic() < deadline and not (state / "cards/1/argv").exists():
                    time.sleep(0.05)
                self.assertEqual(
                    (state / "cards/1/argv").read_bytes(),
                    b"grep\0-n\0\0file\0",
                )
                # Launch promoted def 'p' (grep -n "" file "")
                os.write(master, b"p")
                deadline = time.monotonic() + 5.0
                while time.monotonic() < deadline and not (state / "cards/2/argv").exists():
                    time.sleep(0.05)
                self.assertEqual(
                    (state / "cards/2/argv").read_bytes(),
                    b"grep\0-n\0\0file\0\0",
                )
                # Launch NUL-only shortcut 'a' (awk -F "" "{print}")
                os.write(master, b"a")
                deadline = time.monotonic() + 5.0
                while time.monotonic() < deadline and not (state / "cards/3/argv").exists():
                    time.sleep(0.05)
                self.assertEqual(
                    (state / "cards/3/argv").read_bytes(),
                    b"awk\0-F\0\0{print}\0",
                )
            finally:
                proc.terminate(); proc.wait(timeout=5)
                for p in pids.iterdir():
                    if p.name.isdigit():
                        try:
                            os.kill(int(p.read_text().strip()), signal.SIGTERM)
                        except ProcessLookupError:
                            pass
                os.close(master); os.close(slave)

            # 4. card-run load_argv executes with empty arguments intact
            write_card(
                state, 99,
                ["/usr/bin/python3", "-c", "import sys, json; print(json.dumps(sys.argv[1:]))",
                 "-n", "", "file", ""],
                directory,
            )
            res = subprocess.run(
                [self.card_run, "99"], capture_output=True, text=True,
                env=dict(os.environ, CARDDECK_STATE_DIR=str(state)), timeout=5, check=True,
            )
            self.assertEqual(json.loads(res.stdout.strip()), ["-n", "", "file", ""])
