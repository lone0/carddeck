import json
import os
from pathlib import Path
import pty
import select
import subprocess
import tempfile
import time
import unittest


ROOT = Path(__file__).resolve().parents[3]
CLI = ROOT / "board/carddeck/overlay/usr/bin/carddeck"
SKILL_DIR = ROOT / "board/carddeck/overlay/usr/share/carddeck/skill"
WAYLAND_DISPLAY_MD = ROOT / "board/carddeck/wayland/overlay/usr/share/carddeck/skill/display.md"
X11_DISPLAY_MD = ROOT / "board/carddeck/x11/overlay/usr/share/carddeck/skill/display.md"
SKILL_SYMLINK = ROOT / "board/carddeck/overlay/root/.agents/skills/carddeck"
PROMPT_SH = ROOT / "board/carddeck/overlay/etc/profile.d/10-prompt.sh"
ENV_LOADER_SH = ROOT / "board/carddeck/overlay/etc/profile.d/20-card-env.sh"
USER_BASHRC_SH = ROOT / "board/carddeck/overlay/etc/profile.d/90-user-bashrc.sh"
ENV_BASH = ROOT / "board/carddeck/overlay/usr/share/carddeck/card-env.bash"


class CardDeckCliAndSkillTests(unittest.TestCase):
    def test_skill_layout_symlink_and_frontmatter(self):
        self.assertTrue(SKILL_SYMLINK.is_symlink())
        self.assertEqual(os.readlink(SKILL_SYMLINK), "/usr/share/carddeck/skill")

        skill_md = (SKILL_DIR / "SKILL.md").read_text()
        self.assertTrue(skill_md.startswith("---\nname: carddeck\n"))
        for guide in ("cards.md", "shell.md"):
            self.assertTrue((SKILL_DIR / guide).is_file())
            self.assertIn(guide, skill_md)
        self.assertIn("display.md", skill_md)
        self.assertTrue(WAYLAND_DISPLAY_MD.is_file())
        self.assertTrue(X11_DISPLAY_MD.is_file())
        self.assertIn("Sway", WAYLAND_DISPLAY_MD.read_text())
        self.assertIn("ratpoison", X11_DISPLAY_MD.read_text())

    def test_cli_info_json_and_cards_list(self):
        with tempfile.TemporaryDirectory() as directory:
            state = Path(directory)
            (state / "deck").write_text("1\n3\n")
            for cid, title, cwd in (("1", "CardDeck-TUI", "/root"), ("3", "CardDeck-Shell", "/etc")):
                cdir = state / "cards" / cid
                cdir.mkdir(parents=True)
                (cdir / "title").write_text(title + "\n")
                (cdir / "cwd").write_text(cwd + "\n")

            base_env = {
                k: v for k, v in os.environ.items()
                if k not in ("WAYLAND_DISPLAY", "DISPLAY")
            }
            base_env["CARDDECK_STATE_DIR"] = str(state)
            base_env["CARDDECK_SKILL_DIR"] = str(SKILL_DIR)

            # Wayland detection
            w_res = subprocess.run(
                [str(CLI), "info", "--json"],
                env=dict(base_env, WAYLAND_DISPLAY="wayland-1"),
                capture_output=True, text=True, check=True, timeout=5,
            )
            w_info = json.loads(w_res.stdout)
            self.assertEqual(w_info["display_stack"], "wayland")
            self.assertEqual(w_info["wm"], "sway")
            self.assertEqual(w_info["terminal"], "foot")
            self.assertEqual(w_info["managed_cards"], 2)
            self.assertEqual(w_info["overrides"]["shell"], "~/.bashrc")

            # X11 detection
            x_res = subprocess.run(
                [str(CLI), "info", "--json"],
                env=dict(base_env, DISPLAY=":0.0"),
                capture_output=True, text=True, check=True, timeout=5,
            )
            x_info = json.loads(x_res.stdout)
            self.assertEqual(x_info["display_stack"], "x11")
            self.assertEqual(x_info["wm"], "ratpoison")
            self.assertEqual(x_info["terminal"], "xterm")
            self.assertEqual(x_info["overrides"]["terminal"], "~/.Xresources")

            # cards list & docs
            cards = subprocess.run(
                [str(CLI), "cards", "list"],
                env=base_env, capture_output=True, text=True, check=True, timeout=5,
            )
            self.assertEqual(
                cards.stdout.splitlines(),
                ["1\tCardDeck-TUI\t/root", "3\tCardDeck-Shell\t/etc"],
            )
            docs = subprocess.run(
                [str(CLI), "docs"],
                env=base_env, capture_output=True, text=True, check=True, timeout=5,
            )
            self.assertIn("SKILL.md", docs.stdout)
            self.assertIn("cards.md", docs.stdout)
            self.assertIn("shell.md", docs.stdout)

    def test_user_bashrc_prompt_override_preserves_card_env_hook(self):
        # POSIX sh must parse 90-user-bashrc.sh cleanly
        sh_res = subprocess.run(
            ["/bin/sh", "-c", f". '{USER_BASHRC_SH}'; echo OK"],
            capture_output=True, text=True, timeout=5,
        )
        self.assertEqual(sh_res.returncode, 0, sh_res.stderr)

        # In interactive bash, ~/.bashrc PS1 overrides 10-prompt.sh while keeping _carddeck_save_env
        with tempfile.TemporaryDirectory() as directory:
            home = Path(directory)
            (home / ".bashrc").write_text("PS1='AGENT_CUSTOM_PROMPT> '\n")
            rcfile = home / "login.rc"
            rcfile.write_text(
                f". '{PROMPT_SH}'\n. '{ENV_LOADER_SH}'\n. '{USER_BASHRC_SH}'\n"
            )
            env = dict(
                os.environ,
                HOME=str(home),
                CARDDECK_CARD_ID="5",
                CARDDECK_CARD_DIR=str(home),
                CARDDECK_ENV_HOOK=str(ENV_BASH),
            )
            master, slave = pty.openpty()
            proc = subprocess.Popen(
                ["/bin/bash", "--rcfile", str(rcfile), "-i"],
                stdin=slave, stdout=slave, stderr=slave, env=env,
            )
            output = bytearray()
            try:
                os.write(master, b"printf 'PC:%s\\n' \"$PROMPT_COMMAND\"; exit\n")
                deadline = time.monotonic() + 5
                while time.monotonic() < deadline:
                    r, _, _ = select.select([master], [], [], 0.05)
                    if r:
                        try:
                            output.extend(os.read(master, 4096))
                        except OSError:
                            break
                    if proc.poll() is not None and not select.select([master], [], [], 0)[0]:
                        break
                proc.wait(timeout=5)
            finally:
                if proc.poll() is None:
                    proc.kill()
                    proc.wait(timeout=5)
                os.close(master)
                os.close(slave)
            self.assertIn(b"AGENT_CUSTOM_PROMPT>", output)
            self.assertIn(b"PC:_carddeck_save_env", output)

    def test_defs_and_shortcuts_list_text_mode_exit_zero_and_json_control_chars(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            state = root / "state"
            defs_dir = root / "defs"
            state.mkdir()
            defs_dir.mkdir()
            env = dict(
                os.environ,
                CARDDECK_STATE_DIR=str(state),
                CARDDECK_USER_DEFS_DIR=str(defs_dir),
                CARDDECK_SKILL_DIR=str(SKILL_DIR),
            )

            # Empty text-mode lists must exit 0
            for args in (["defs", "list"], ["shortcuts", "list"]):
                res = subprocess.run(
                    [str(CLI), *args],
                    env=env, capture_output=True, text=True, timeout=5,
                )
                self.assertEqual(res.returncode, 0, f"{args}: {res.stderr}")

            # Define card with tab, ESC, backslash, and quote in fields
            tricky_name = 'Tab\tName\\"\x1b[0m'
            tricky_cwd = '/tmp/dir\twith"quote\\end'
            subprocess.run(
                [
                    str(CLI), "defs", "define", "tricky",
                    "--name", tricky_name,
                    "--cwd", tricky_cwd,
                    "--", "/bin/echo", "a\tb",
                ],
                env=env, capture_output=True, text=True, check=True, timeout=5,
            )

            # Text-mode defs list exits 0 when populated
            res_text = subprocess.run(
                [str(CLI), "defs", "list"],
                env=env, capture_output=True, text=True, timeout=5,
            )
            self.assertEqual(res_text.returncode, 0, res_text.stderr)
            self.assertIn("tricky", res_text.stdout)

            # JSON defs list produces valid JSON preserving control chars
            res_json = subprocess.run(
                [str(CLI), "defs", "list", "--json"],
                env=env, capture_output=True, text=True, check=True, timeout=5,
            )
            defs = json.loads(res_json.stdout)
            self.assertEqual(len(defs), 1)
            self.assertEqual(defs[0]["id"], "tricky")
            self.assertEqual(defs[0]["name"], tricky_name)
            self.assertEqual(defs[0]["cwd"], tricky_cwd)

            # Shortcut with control characters in title, cwd, and argv
            sc_dir = state / "shortcuts" / "sc1"
            sc_dir.mkdir(parents=True)
            sc_title = 'Title\t\r\n\x01\x1f\\"'
            sc_cwd = '/tmp/sc\tdir'
            (sc_dir / "title").write_text(sc_title)
            (sc_dir / "cwd").write_text(sc_cwd)
            (sc_dir / "argv").write_bytes(b"/bin/echo\x00hello\tworld\x00")
            (sc_dir / "meta").write_text("count=3\nfirst_used=100\nlast_used=200\n")

            sc_text = subprocess.run(
                [str(CLI), "shortcuts", "list"],
                env=env, capture_output=True, text=True, timeout=5,
            )
            self.assertEqual(sc_text.returncode, 0, sc_text.stderr)

            sc_json = subprocess.run(
                [str(CLI), "shortcuts", "list", "--json"],
                env=env, capture_output=True, text=True, check=True, timeout=5,
            )
            shortcuts = json.loads(sc_json.stdout)
            self.assertEqual(len(shortcuts), 1)
            self.assertEqual(shortcuts[0]["title"], sc_title)
            self.assertEqual(shortcuts[0]["cwd"], sc_cwd)
            self.assertEqual(shortcuts[0]["cmd"], "/bin/echo hello\tworld")
