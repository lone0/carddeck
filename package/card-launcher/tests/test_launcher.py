import os
from pathlib import Path
import pty
import re
import select
import signal
import socket
import subprocess
import tempfile
import termios
import time
import unittest


PACKAGE = Path(__file__).resolve().parents[1]


def wait_until(predicate, timeout=6.0, interval=0.05):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if predicate():
            return
        time.sleep(interval)
    raise AssertionError("timed out waiting for condition")


class LauncherTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tempdir = tempfile.TemporaryDirectory()
        cls.launcher = Path(cls.tempdir.name) / "card-launcher"
        cls.card_run = Path(cls.tempdir.name) / "card-run"
        cls.metrics = Path(cls.tempdir.name) / "test-metrics"
        flags = ["cc", "-std=c11", "-Wall", "-Wextra", "-Werror"]
        subprocess.run(
            flags + [
                str(PACKAGE / "src/card-launcher.c"),
                str(PACKAGE / "src/wifi_ctl.c"),
                str(PACKAGE / "src/wifi_popup.c"),
                "-o", str(cls.launcher),
            ],
            check=True,
        )
        subprocess.run(
            flags + [str(PACKAGE / "src/card-run.c"), "-o", str(cls.card_run)],
            check=True,
        )
        subprocess.run(
            flags + [
                str(PACKAGE / "tests/test_metrics.c"),
                str(PACKAGE / "src/wifi_ctl.c"),
                str(PACKAGE / "src/wifi_popup.c"),
                "-o", str(cls.metrics),
            ],
            check=True,
        )

    @classmethod
    def tearDownClass(cls):
        cls.tempdir.cleanup()

    def make_mock_wm(self, directory):
        path = Path(directory)
        wm = path / "carddeck-wm"
        wm.write_text("""\
#!/bin/sh
cmd=$1
shift
case "$cmd" in
    spawn)
        id=$1
        title=$2
        shift 2
        [ "${1:-}" = "--" ] && shift
        printf 'spawn %s %s\\n' "$id" "$title" >> "$WM_LOG"
        printf '%s\\n' "$$" > "$WM_PIDS/$id"
        # Stay alive until killed or signalled via close-$id file
        while [ ! -e "$WM_PIDS/close-$id" ]; do
            sleep 0.05
        done
        exit 0
        ;;
    focus)
        printf 'focus %s\\n' "$1" >> "$WM_LOG"
        exit 0
        ;;
    focus-launcher)
        printf 'focus-launcher\\n' >> "$WM_LOG"
        exit 0
        ;;
    wait)
        i=0
        while [ "$i" -lt 40 ] && [ ! -e "$WM_PIDS/$1" ]; do
            sleep 0.02
            i=$((i + 1))
        done
        printf 'wait %s\\n' "$1" >> "$WM_LOG"
        exit 0
        ;;
    ping)
        [ ! -e "$WM_PIDS/wm-down" ]
        ;;
    slots)
        printf 'slots\\n' >> "$WM_PIDS/slots.log"
        [ -r "$WM_PIDS/slots" ] && cat "$WM_PIDS/slots"
        exit 0
        ;;
    *)
        exit 2
        ;;
esac
""")
        wm.chmod(0o755)
        pids = path / "pids"
        pids.mkdir()
        log = path / "wm.log"
        state = path / "state"
        sock = path / "launcher.sock"
        env = dict(
            os.environ,
            PATH=str(path) + os.pathsep + os.environ["PATH"],
            CARDDECK_STATE_DIR=str(state),
            CARDDECK_SOCKET=str(sock),
            CARDDECK_CARD_RUN=str(self.card_run),
            CARDDECK_REAP_DEBOUNCE_MS="30",
            WM_LOG=str(log),
            WM_PIDS=str(pids),
        )
        return env, state, sock, log, pids

    def test_metric_calculations(self):
        subprocess.run([self.metrics], check=True)

    def test_dashboard_updates_and_restores_cursor(self):
        with tempfile.TemporaryDirectory() as directory:
            env, _, _, _, _ = self.make_mock_wm(directory)
            env["CARDDECK_NO_FACTORY_SEED"] = "1"
            process = subprocess.Popen(
                [self.launcher], stdout=subprocess.PIPE, env=env
            )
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
            self.assertIn(b"CARD-DECK: LAUNCHER", output)
            self.assertIn(b"Hardware :", output)
            self.assertNotIn(b"Hostname :", output)
            self.assertIn(b"Load avg", output)
            self.assertRegex(output, rb"\x1b\[6;14H\d+\.\d+  \d+\.\d+  \d+\.\d+")
            self.assertRegex(output, rb"\x1b\[7;14H\d+\.\d+%")
            self.assertRegex(
                output,
                rb"\x1b\[8;14H\d+\.\d+% used \| \d+\.\d+ / \d+\.\d+ MiB free"
                rb" \(\d+\.\d+ MiB available\)",
            )
            self.assertIn(b"\x1b[?25h", output)

    def test_button_and_keyboard_dedup_btop_and_restore_terminal(self):
        with tempfile.TemporaryDirectory() as directory:
            env, state, _, log, pids = self.make_mock_wm(directory)
            # Seed btop as an ordinary shortcut (same format as factory fresh-install seed)
            sc = state / "shortcuts/factory-btop"
            sc.mkdir(parents=True)
            now = int(time.time())
            (sc / "title").write_text("btop\n")
            (sc / "argv").write_bytes(b"btop\0")
            (sc / "cwd").write_text(directory + "\n")
            (sc / "meta").write_text(f"count=2\nfirst_used={now}\nlast_used={now}\n")
            env["CARDDECK_NO_FACTORY_SEED"] = "1"
            master, slave = pty.openpty()
            original = termios.tcgetattr(slave)
            process = subprocess.Popen(
                [self.launcher], stdin=slave, stdout=slave, stderr=slave, env=env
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
                self.fail("timed out waiting for launcher")

            def lines():
                return log.read_text().splitlines() if log.exists() else []

            try:
                wait_for(lambda: b"\x1b[?1006h" in output and b"Open Cards" in output)
                self.assertIn(b"btop", output)
                # Row 18 (header), col 2 (margin), button release, wheel must be ignored
                os.write(master, b"\x1b[<0;2;19M\x1b[<0;3;18M"
                         b"\x1b[<0;3;19m\x1b[<64;3;19M")
                time.sleep(0.2)
                self.assertEqual(lines(), [])
                # Split SGR click on row 19 ([b] btop) across poll iterations
                os.write(master, b"\x1b[<0;15;")
                time.sleep(2.2)
                os.write(master, b"19M")
                wait_for(lambda: "spawn 1 CardDeck-btop" in lines())
                # Second activation with b key deduplicates via focus
                os.write(master, b"b")
                wait_for(lambda: "focus 1" in lines())
                self.assertEqual(
                    [l for l in lines() if l.startswith("spawn ")],
                    ["spawn 1 CardDeck-btop"],
                )
            finally:
                process.terminate()
                process.wait(timeout=5)
                for p in pids.iterdir():
                    if p.name.isdigit():
                        try:
                            os.kill(int(p.read_text().strip()), signal.SIGTERM)
                        except ProcessLookupError:
                            pass
                while select.select([master], [], [], 0)[0]:
                    output.extend(os.read(master, 4096))
                restored = termios.tcgetattr(slave)
                os.close(master)
                os.close(slave)
            self.assertEqual(process.returncode, 0)
            self.assertEqual(restored, original)
            self.assertIn(b"\x1b[?1000l\x1b[?1006l", output)
            # Lifecycle-managed btop card persists across SIGTERM reboot while left open
            self.assertEqual((state / "deck").read_text().splitlines(), ["1"])

    def test_factory_seed_once_and_never_reseed_after_close(self):
        with tempfile.TemporaryDirectory() as directory:
            env, state, _, log, pids = self.make_mock_wm(directory)
            # Boot 1 (fresh install): seeds persistent CardDeck-Shell and focuses launcher
            proc1 = subprocess.Popen(
                [self.launcher], stdout=subprocess.DEVNULL, env=env
            )
            try:
                wait_until(
                    lambda: log.exists()
                    and "focus-launcher" in log.read_text().splitlines()
                )
                self.assertIn("spawn 1 CardDeck-Shell", log.read_text().splitlines())
                self.assertEqual((state / "deck").read_text().splitlines(), ["1"])
                # User closes factory card
                (pids / "close-1").touch()
                wait_until(lambda: (state / "deck").read_text() == "")
                self.assertFalse((state / "cards/1").exists())
            finally:
                proc1.terminate()
                proc1.wait(timeout=5)

            # Boot 2: deck exists (empty) -> must NOT re-seed factory card
            log.unlink()
            proc2 = subprocess.Popen(
                [self.launcher], stdout=subprocess.DEVNULL, env=env
            )
            try:
                time.sleep(0.3)
                self.assertFalse(log.exists())
                self.assertEqual((state / "deck").read_text(), "")
            finally:
                proc2.terminate()
                proc2.wait(timeout=5)

    def test_ipc_open_multi_card_order_reboot_restore_and_wm_down_safety(self):
        with tempfile.TemporaryDirectory() as directory:
            env, state, sock, log, pids = self.make_mock_wm(directory)
            env["CARDDECK_NO_FACTORY_SEED"] = "1"
            proc1 = subprocess.Popen(
                [self.launcher], stdout=subprocess.DEVNULL, env=env
            )
            try:
                wait_until(lambda: sock.exists())
                subprocess.run(
                    [self.launcher, "--open", "--singleton", "btop",
                     "--title", "CardDeck-btop", "--", "btop"],
                    env=env, check=True, timeout=5,
                )
                subprocess.run(
                    [self.launcher, "--open", "--title", "CardDeck-Shell",
                     "--cwd", "/tmp", "--", "/bin/sh", "-l"],
                    env=env, check=True, timeout=5,
                )
                subprocess.run(
                    [self.launcher, "--open", "--title", "CardDeck-Shell",
                     "--cwd", "/", "--", "/bin/sh", "-l"],
                    env=env, check=True, timeout=5,
                )
                wait_until(lambda: (state / "deck").exists()
                           and (state / "deck").read_text().splitlines() == ["1", "2", "3"])
                # Close card 2 intentionally while WM is alive
                (pids / "close-2").touch()
                wait_until(lambda: (state / "deck").read_text().splitlines() == ["1", "3"])
                # Now simulate WM going down while card 3 exits -> must NOT drop card 3!
                (pids / "wm-down").touch()
                (pids / "close-3").touch()
                time.sleep(0.2)
                self.assertEqual((state / "deck").read_text().splitlines(), ["1", "3"])
            finally:
                proc1.terminate()
                proc1.wait(timeout=5)
                for p in pids.iterdir():
                    if p.name.isdigit():
                        try:
                            os.kill(int(p.read_text().strip()), signal.SIGTERM)
                        except ProcessLookupError:
                            pass

            # Reboot: clear ephemeral WM PID markers, restore cards 1 and 3 in exact order
            for item in pids.iterdir():
                item.unlink()
            log.unlink()
            proc2 = subprocess.Popen(
                [self.launcher], stdout=subprocess.DEVNULL, env=env
            )
            try:
                wait_until(
                    lambda: log.exists()
                    and "focus-launcher" in log.read_text().splitlines()
                )
                events = log.read_text().splitlines()
                self.assertEqual(
                    events,
                    [
                        "spawn 1 CardDeck-btop",
                        "wait 1",
                        "spawn 3 CardDeck-Shell",
                        "wait 3",
                        "focus-launcher",
                    ],
                )
            finally:
                proc2.terminate()
                proc2.wait(timeout=5)
                for p in pids.iterdir():
                    if p.name.isdigit():
                        try:
                            os.kill(int(p.read_text().strip()), signal.SIGTERM)
                        except ProcessLookupError:
                            pass

    def test_open_cards_list_click_and_number_key_jump(self):
        with tempfile.TemporaryDirectory() as directory:
            env, _, _, log, pids = self.make_mock_wm(directory)
            rt = Path(directory) / "rt"
            rt.mkdir()
            env["XDG_RUNTIME_DIR"] = str(rt)
            (rt / "carddeck-fg-1").write_text("nano /etc/fstab\n")
            master, slave = pty.openpty()
            process = subprocess.Popen(
                [self.launcher], stdin=slave, stdout=slave, stderr=slave, env=env
            )
            output = bytearray()

            def wait_for(predicate, timeout=6):
                deadline = time.monotonic() + timeout
                while time.monotonic() < deadline:
                    ready, _, _ = select.select([master], [], [], 0.05)
                    if ready:
                        output.extend(os.read(master, 4096))
                    if predicate():
                        return
                self.fail(f"timed out; log={log.read_text() if log.exists() else ''!r}")

            def lines():
                return log.read_text().splitlines() if log.exists() else []

            try:
                # Simulate WM slot reuse: Card 1 (running nano /etc/fstab) is in WM slot 2, Card 2 (btop) gets WM slot 1
                (pids / "slots").write_text("1 2\n2 1\n")
                # Factory card displays its live foreground app ("nano /etc/fstab") in Open Cards
                wait_for(lambda: b"Open Cards" in output and b"nano /etc/fstab" in output)
                # Open btop (id 2) and confirm it appears in Open Cards sorted by WM slot ([1] btop, [2] Shell)
                os.write(master, b"b")
                wait_for(lambda: b"CardDeck-btop" in output)
                # Click row 23 -> WM slot 1 -> Card 2 (btop)
                os.write(master, b"\x1b[<0;8;23M")
                wait_for(lambda: lines().count("focus 2") == 1)
                # Click row 24 -> WM slot 2 -> Card 1 (Shell)
                os.write(master, b"\x1b[<0;8;24M")
                wait_for(lambda: lines().count("focus 1") == 1)
                # Press '1' key -> WM slot 1 -> Card 2 (btop)
                os.write(master, b"1")
                wait_for(lambda: lines().count("focus 2") == 2)
                # Press '2' key -> WM slot 2 -> Card 1 (Shell)
                os.write(master, b"2")
                wait_for(lambda: lines().count("focus 1") == 2)
            finally:
                process.terminate()
                process.wait(timeout=5)
                for p in pids.iterdir():
                    if p.name.isdigit():
                        try:
                            os.kill(int(p.read_text().strip()), signal.SIGTERM)
                        except ProcessLookupError:
                            pass
                os.close(master)
                os.close(slave)

    def test_event_driven_zero_polling_focus_and_notify(self):
        import socket

        with tempfile.TemporaryDirectory() as directory:
            env, _, sock_path, _, pids = self.make_mock_wm(directory)
            rt = Path(directory) / "rt"
            rt.mkdir()
            env["XDG_RUNTIME_DIR"] = str(rt)
            (rt / "carddeck-fg-1").write_text("bash\n")
            slots_log = pids / "slots.log"
            master, slave = pty.openpty()
            process = subprocess.Popen(
                [self.launcher], stdin=slave, stdout=slave, stderr=slave, env=env
            )
            output = bytearray()

            def drain(duration=0.15):
                deadline = time.monotonic() + duration
                while time.monotonic() < deadline:
                    ready, _, _ = select.select([master], [], [], 0.05)
                    if ready:
                        output.extend(os.read(master, 4096))

            def slots_calls():
                return len(slots_log.read_text().splitlines()) if slots_log.exists() else 0

            try:
                deadline = time.monotonic() + 5.0
                while time.monotonic() < deadline and b"Open Cards" not in output:
                    drain(0.1)
                self.assertIn(b"\x1b[?1004h", output)
                self.assertEqual(slots_calls(), 1)

                # Wait >2s while focused: dashboard updates, but WM slots must NOT be polled
                drain(2.3)
                self.assertEqual(slots_calls(), 1)

                # Send fire-and-forget NOTIFY IPC (close without reading reply, like card-run)
                # to ensure SIGPIPE never kills card-launcher and Open Cards redraws immediately
                (rt / "carddeck-fg-1").write_text("vi notes.txt\n")
                s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                s.connect(str(sock_path))
                s.sendall(b"NOTIFY\0")
                s.close()
                deadline = time.monotonic() + 2.0
                while time.monotonic() < deadline and b"vi notes.txt" not in output:
                    drain(0.05)
                self.assertIsNone(process.poll())
                self.assertIn(b"vi notes.txt", output)
                self.assertEqual(slots_calls(), 1)

                # Send FocusOut (\x1b[O): launcher sleeps with zero redraws and zero WM slots calls
                os.write(master, b"\x1b[O")
                drain(0.2)
                size_before = len(output)
                drain(2.4)
                self.assertEqual(len(output), size_before)
                self.assertEqual(slots_calls(), 1)

                # Send FocusIn (\x1b[I): immediately refreshes WM slots once and redraws
                (rt / "carddeck-fg-1").write_text("nano /etc/hosts\n")
                os.write(master, b"\x1b[I")
                deadline = time.monotonic() + 2.0
                while time.monotonic() < deadline and b"nano /etc/hosts" not in output:
                    drain(0.05)
                self.assertIn(b"nano /etc/hosts", output)
                self.assertEqual(slots_calls(), 2)
            finally:
                process.terminate()
                process.wait(timeout=5)
                for p in pids.iterdir():
                    if p.name.isdigit():
                        try:
                            os.kill(int(p.read_text().strip()), signal.SIGTERM)
                        except ProcessLookupError:
                            pass
                os.close(master)
                os.close(slave)

    def test_old_launcher_exit_preserves_newer_socket_and_ignores_unmanaged_window(self):
        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            state = base / "state"
            pids = base / "pids"
            pids.mkdir()
            log = base / "wm.log"
            sock_path = base / "launcher.sock"
            wm = base / "carddeck-wm"
            wm.write_text(
                f"""#!/bin/sh
cmd=$1
shift
case "$cmd" in
  spawn)
    id=$1
    title=$2
    printf 'spawn %s %s\\n' "$id" "$title" >> "{log}"
    printf '%s\\n' "$$" > "{pids}/$id"
    exec sleep 60
    ;;
  slots)
    printf '1 1\\n999 2\\n'
    ;;
  focus|ping|wait|focus-launcher)
    exit 0
    ;;
esac
"""
            )
            wm.chmod(0o755)
            env = dict(
                os.environ,
                PATH=str(base) + os.pathsep + os.environ["PATH"],
                CARDDECK_STATE_DIR=str(state),
                CARDDECK_SOCKET=str(sock_path),
                CARDDECK_CARD_RUN=str(self.card_run),
            )
            m1, s1 = pty.openpty()
            m2, s2 = pty.openpty()
            p1 = subprocess.Popen([self.launcher], stdin=s1, stdout=s1, stderr=s1, env=env)
            p2 = None
            try:
                deadline = time.monotonic() + 4.0
                while time.monotonic() < deadline and not sock_path.exists():
                    time.sleep(0.05)
                self.assertTrue(sock_path.exists())
                ino1 = sock_path.stat().st_ino

                # Simulate S42carddeck restart overlap: newer launcher binds the same socket path
                p2 = subprocess.Popen([self.launcher], stdin=s2, stdout=s2, stderr=s2, env=env)
                deadline = time.monotonic() + 4.0
                while time.monotonic() < deadline:
                    if sock_path.exists() and sock_path.stat().st_ino != ino1:
                        break
                    time.sleep(0.05)
                self.assertTrue(sock_path.exists())
                ino2 = sock_path.stat().st_ino
                self.assertNotEqual(ino1, ino2)

                # Exiting the older launcher MUST NOT unlink the newer instance's socket!
                p1.terminate()
                p1.wait(timeout=5)
                self.assertTrue(sock_path.exists(), "old launcher unlinked newer launcher's socket")
                self.assertEqual(sock_path.stat().st_ino, ino2)

                # Abruptly closing an IPC client must not kill p2 via SIGPIPE
                cli = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                cli.connect(str(sock_path))
                cli.close()

                # New --open IPC request still reaches p2 cleanly, and unmanaged WM slot 999 never enters deck
                subprocess.run(
                    [self.launcher, "--open", "--title", "CardDeck-Two", "--", "/bin/sh"],
                    env=env, check=True, timeout=5,
                )
                deadline = time.monotonic() + 4.0
                while time.monotonic() < deadline and (not log.exists() or "CardDeck-Two" not in log.read_text()):
                    time.sleep(0.05)
                self.assertIsNone(p2.poll())
                self.assertIn("CardDeck-Two", log.read_text())
                deck_ids = (state / "deck").read_text().splitlines()
                self.assertNotIn("999", deck_ids)
                self.assertEqual(len(deck_ids), 2)
            finally:
                for proc in (p1, p2):
                    if proc is not None and proc.poll() is None:
                        proc.terminate()
                        proc.wait(timeout=5)
                for p in pids.iterdir():
                    if p.name.isdigit():
                        try:
                            os.kill(int(p.read_text().strip()), signal.SIGTERM)
                        except ProcessLookupError:
                            pass
                os.close(m1); os.close(s1); os.close(m2); os.close(s2)
