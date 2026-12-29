import os
from pathlib import Path
import pty
import select
import stat
import subprocess
import tempfile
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


class CardEnvAndPromptTests(unittest.TestCase):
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

    def test_card_run_exports_card_id_and_dir(self):
        with tempfile.TemporaryDirectory() as directory:
            card_dir = write_card(
                directory, 9,
                ["/bin/sh", "-c", "printf '%s|%s\\n' \"$CARDDECK_CARD_ID\" \"$CARDDECK_CARD_DIR\""],
                directory,
            )
            env = dict(os.environ, CARDDECK_STATE_DIR=directory)
            res = subprocess.run(
                [self.card_run, "9"], capture_output=True, text=True, env=env, timeout=5
            )
            self.assertEqual(res.returncode, 0)
            self.assertEqual(res.stdout.strip(), f"9|{card_dir}")

    def test_encrypted_env_roundtrip_nonce_uniqueness_and_tamper_rejection(self):
        with tempfile.TemporaryDirectory() as directory:
            card_dir = write_card(directory, 1, ["/bin/true"], directory)
            env = dict(os.environ, CARDDECK_STATE_DIR=directory)
            payload = "export MY_SECRET_TOKEN='super-secret-value-987654'\n"

            r1 = subprocess.run(
                [self.card_run, "--save-env", "1"],
                input=payload.encode(), env=env, check=True, timeout=5,
            )
            self.assertEqual(r1.returncode, 0)
            key_file = Path(directory) / ".key"
            enc_file = card_dir / "env.enc"
            self.assertTrue(key_file.exists())
            self.assertTrue(enc_file.exists())
            self.assertEqual(stat.S_IMODE(key_file.stat().st_mode), 0o600)
            self.assertEqual(stat.S_IMODE(enc_file.stat().st_mode), 0o600)

            cipher1 = enc_file.read_bytes()
            self.assertNotIn(b"super-secret-value-987654", cipher1)
            self.assertNotIn(b"MY_SECRET_TOKEN", cipher1)

            # Second save of identical payload must use a fresh nonce
            subprocess.run(
                [self.card_run, "--save-env", "1"],
                input=payload.encode(), env=env, check=True, timeout=5,
            )
            cipher2 = enc_file.read_bytes()
            self.assertNotEqual(cipher1, cipher2)

            # Decrypt round-trip
            loaded = subprocess.run(
                [self.card_run, "--load-env", "1"],
                capture_output=True, env=env, check=True, timeout=5,
            )
            self.assertEqual(loaded.stdout.decode(), payload)

            # Tampering with 1 byte must be rejected with zero stdout
            corrupted = bytearray(cipher2)
            corrupted[-1] ^= 0x01
            enc_file.write_bytes(bytes(corrupted))
            bad = subprocess.run(
                [self.card_run, "--load-env", "1"],
                capture_output=True, env=env, timeout=5,
            )
            self.assertNotEqual(bad.returncode, 0)
            self.assertEqual(bad.stdout, b"")

            # Empty save removes env.enc
            subprocess.run(
                [self.card_run, "--save-env", "1"],
                input=b"", env=env, check=True, timeout=5,
            )
            self.assertFalse(enc_file.exists())

    def test_bash_hook_persists_restores_unsets_and_keeps_session_vars_fresh(self):
        with tempfile.TemporaryDirectory() as directory:
            rcfile = Path(directory) / "test.bashrc"
            rcfile.write_text(f". '{PROMPT_SH}'\n. '{ENV_LOADER_SH}'\n")
            card_dir = write_card(
                directory, 2,
                ["/bin/bash", "--rcfile", str(rcfile), "-i"],
                directory,
            )

            def run_session(display_val, dbus_val, commands):
                env = dict(
                    os.environ,
                    CARDDECK_STATE_DIR=directory,
                    CARDDECK_CARD_RUN=str(self.card_run),
                    CARDDECK_ENV_HOOK=str(ENV_BASH),
                    DISPLAY=display_val,
                    DBUS_SESSION_BUS_ADDRESS=dbus_val,
                    INHERITED_BASELINE="from_parent",
                )
                master, slave = pty.openpty()
                proc = subprocess.Popen(
                    [self.card_run, "2"], stdin=slave, stdout=slave, stderr=slave, env=env
                )
                output = bytearray()

                def wait_for(needle, timeout=6.0):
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

                try:
                    os.write(master, b"printf 'READY_%s\\n' OK\n")
                    wait_for(b"READY_OK")
                    for cmd, expect in commands:
                        os.write(master, (cmd + "\n").encode())
                        wait_for(expect)
                    proc.terminate()
                    proc.wait(timeout=5)
                finally:
                    if proc.poll() is None:
                        proc.kill()
                        proc.wait(timeout=5)
                    os.close(master)
                    os.close(slave)
                return output

            # Session 1: export arbitrary vars (including secret-like name, quotes, $, newline)
            # and unset an inherited baseline variable
            run_session(
                ":0.0", "unix:path=/old/bus",
                [
                    ("export FOO='hello world' API_TOKEN=\"tok'123\\$x\" MULTI=$'l1\\nl2'; unset INHERITED_BASELINE", b"READY_OK"),
                    ("printf 'STEP1_%s\\n' DONE", b"STEP1_DONE"),
                ],
            )
            enc_file = card_dir / "env.enc"
            self.assertTrue(enc_file.exists())
            self.assertNotIn(b"tok'123", enc_file.read_bytes())

            # Session 2 (after reboot with NEW DISPLAY/DBUS): verify restore + inherited var stays unset + fresh session vars + unset
            out2 = run_session(
                ":9.0", "unix:path=/new/bus",
                [
                    ("printf 'CHECK:%s|%s|%s|%s|%s|%s\\n' \"$FOO\" \"$API_TOKEN\" \"${MULTI//$'\n'/+}\" \"${INHERITED_BASELINE-UNSET}\" \"$DISPLAY\" \"$DBUS_SESSION_BUS_ADDRESS\"",
                     b"CHECK:hello world|tok'123$x|l1+l2|UNSET|:9.0|unix:path=/new/bus"),
                    ("unset FOO", b"CHECK:hello world"),
                    ("printf 'STEP2_%s\\n' DONE", b"STEP2_DONE"),
                ],
            )
            self.assertIn(b"CHECK:hello world|tok'123$x|l1+l2|UNSET|:9.0|unix:path=/new/bus", out2)

            # Session 3: FOO & INHERITED_BASELINE stay gone, API_TOKEN persists; restoring baseline removes env.enc
            out3 = run_session(
                ":9.0", "unix:path=/new/bus",
                [
                    ("printf 'AFTER:%s|%s|%s\\n' \"${FOO:-NONE}\" \"$API_TOKEN\" \"${INHERITED_BASELINE-UNSET}\"",
                     b"AFTER:NONE|tok'123$x|UNSET"),
                    ("unset API_TOKEN MULTI; export INHERITED_BASELINE=from_parent", b"AFTER:NONE"),
                    ("printf 'STEP3_%s\\n' DONE", b"STEP3_DONE"),
                ],
            )
            self.assertIn(b"AFTER:NONE|tok'123$x|UNSET", out3)
            self.assertFalse(enc_file.exists())

    def test_prompt_and_posix_sh_compatibility(self):
        # POSIX /bin/sh must parse both profile.d scripts with zero syntax errors
        res = subprocess.run(
            ["/bin/sh", "-c", f". '{PROMPT_SH}'; . '{ENV_LOADER_SH}'; echo SH_OK"],
            capture_output=True, text=True, timeout=5,
        )
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertIn("SH_OK", res.stdout)

        # Interactive bash prompt shows cwd and red non-zero exit status [7]
        with tempfile.TemporaryDirectory() as directory:
            subdir = Path(directory) / "my_vivid_dir"
            subdir.mkdir()
            rcfile = Path(directory) / "prompt.bashrc"
            rcfile.write_text(f". '{PROMPT_SH}'\n. '{ENV_LOADER_SH}'\n")
            master, slave = pty.openpty()
            proc = subprocess.Popen(
                ["/bin/bash", "--rcfile", str(rcfile), "-i"],
                stdin=slave, stdout=slave, stderr=slave, cwd=str(subdir),
            )
            output = bytearray()
            try:
                deadline = time.monotonic() + 5
                os.write(master, b"(exit 7)\n")
                while time.monotonic() < deadline:
                    r, _, _ = select.select([master], [], [], 0.05)
                    if r:
                        output.extend(os.read(master, 4096))
                    if b"my_vivid_dir" in output and b"[7]" in output:
                        break
                os.write(master, b"exit\n")
                proc.wait(timeout=5)
            finally:
                if proc.poll() is None:
                    proc.kill()
                    proc.wait(timeout=5)
                os.close(master)
                os.close(slave)
            self.assertIn(b"my_vivid_dir", output)
            self.assertIn(b"[7]", output)
