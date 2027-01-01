import json
import os
from pathlib import Path
import pty
import select
import signal
import socket
import subprocess
import tempfile
import threading
import time
import unittest


ROOT = Path(__file__).resolve().parents[3]
PACKAGE = Path(__file__).resolve().parents[1]
CARDDECK_BIN = ROOT / "board/carddeck/overlay/usr/bin/carddeck"
S40_WPA = ROOT / "board/carddeck/x11/overlay/etc/init.d/S40wpa_supplicant"


class MockWpaServer:
    """In-process Unix SOCK_DGRAM mock wpa_supplicant control server."""

    def __init__(self, ctrl_dir, iface="wlan0"):
        self.ctrl_dir = Path(ctrl_dir)
        self.ctrl_dir.mkdir(parents=True, exist_ok=True)
        self.sock_path = self.ctrl_dir / iface
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
        self.sock.bind(str(self.sock_path))
        self.sock.settimeout(0.1)
        self.stop_ev = threading.Event()
        self.commands = []
        self.saved_count = 0

        self.state = "COMPLETED"
        self.current_id = 0
        self.networks = {
            0: {"ssid": "HomeNet", "psk": "secret1234", "key_mgmt": "WPA-PSK", "priority": 5},
            1: {"ssid": "CoffeeShop", "psk": "latte9999", "key_mgmt": "WPA-PSK", "priority": 0},
        }
        self.next_id = 2
        self.attached = set()
        self.scan_delay = 0.0
        self.post_scan_results = None
        self.ip6_address = ""
        self.fail_disconnect = False
        self.signal_poll_reply = "RSSI=-54\nLINKSPEED=2882\nNOISE=-92\nFREQUENCY=6115\n"
        self.scan_results = [
            ("aa:bb:cc:dd:ee:01", 5180, -48, "[WPA2-PSK-CCMP][ESS]", "HomeNet"),
            ("aa:bb:cc:dd:ee:02", 6115, -59, "[WPA2-SAE-GCMP-256][ESS]", "LabWiFi7"),
            ("aa:bb:cc:dd:ee:03", 2437, -73, "[ESS]", "PublicOpen"),
        ]
        self.thread = threading.Thread(target=self._serve, daemon=True)
        self.thread.start()

    def close(self):
        self.stop_ev.set()
        self.thread.join(timeout=2)
        self.sock.close()
        if self.sock_path.exists():
            self.sock_path.unlink()

    def _decode_hex_or_quoted(self, val):
        if len(val) >= 2 and val[0] == '"' and val[-1] == '"':
            return val[1:-1]
        try:
            return bytes.fromhex(val).decode("utf-8", errors="replace")
        except ValueError:
            return val

    def _emit_event(self, text):
        for peer in list(self.attached):
            try:
                self.sock.sendto(text.encode("utf-8"), peer)
            except OSError:
                self.attached.discard(peer)

    def _finish_scan_async(self):
        if self.scan_delay > 0:
            time.sleep(self.scan_delay)
        if self.post_scan_results is not None:
            self.scan_results = list(self.post_scan_results)
        self._emit_event("<3>CTRL-EVENT-SCAN-RESULTS \n")

    def _handle(self, msg, addr):
        self.commands.append(msg)
        if msg == "ATTACH":
            self.attached.add(addr)
            return "OK\n"
        if msg == "DETACH":
            self.attached.discard(addr)
            return "OK\n"
        if msg == "STATUS":
            if self.state == "COMPLETED" and self.current_id in self.networks:
                net = self.networks[self.current_id]
                extra_v6 = f"ip6_address={self.ip6_address}\n" if self.ip6_address else ""
                return (
                    f"bssid=aa:bb:cc:dd:ee:01\n"
                    f"freq=6115\n"
                    f"ssid={net['ssid']}\n"
                    f"id={self.current_id}\n"
                    f"mode=station\n"
                    f"pairwise_cipher=GCMP-256\n"
                    f"key_mgmt=SAE\n"
                    f"wpa_state=COMPLETED\n"
                    f"ip_address=192.168.50.23\n"
                    f"{extra_v6}"
                )
            return f"wpa_state={self.state}\n"
        if msg == "SIGNAL_POLL":
            return self.signal_poll_reply
        if msg == "SCAN":
            self._emit_event("<3>CTRL-EVENT-SCAN-STARTED \n")
            if self.scan_delay > 0 or self.post_scan_results is not None:
                threading.Thread(target=self._finish_scan_async, daemon=True).start()
            return "OK\n"
        if msg == "SCAN_RESULTS":
            lines = ["bssid / frequency / signal level / flags / ssid"]
            for b, f, s, fl, ssid in self.scan_results:
                lines.append(f"{b}\t{f}\t{s}\t{fl}\t{ssid}")
            return "\n".join(lines) + "\n"
        if msg == "LIST_NETWORKS":
            lines = ["network id / ssid / bssid / flags"]
            for nid, net in sorted(self.networks.items()):
                flag = "[CURRENT]" if (self.state == "COMPLETED" and nid == self.current_id) else ""
                lines.append(f"{nid}\t{net['ssid']}\tany\t{flag}")
            return "\n".join(lines) + "\n"
        if msg == "ADD_NETWORK":
            nid = self.next_id
            self.next_id += 1
            self.networks[nid] = {"ssid": "", "psk": "", "key_mgmt": "WPA-PSK", "priority": 0}
            return f"{nid}\n"
        if msg.startswith("SET_NETWORK "):
            parts = msg.split(" ", 3)
            nid = int(parts[1])
            key = parts[2]
            val = parts[3] if len(parts) > 3 else ""
            if nid not in self.networks:
                return "FAIL\n"
            if key == "ssid":
                self.networks[nid]["ssid"] = self._decode_hex_or_quoted(val)
            elif key == "psk":
                decoded = self._decode_hex_or_quoted(val)
                if len(decoded) < 8:
                    return "FAIL\n"
                self.networks[nid]["psk"] = decoded
            elif key == "key_mgmt":
                self.networks[nid]["key_mgmt"] = val
            elif key == "priority":
                self.networks[nid]["priority"] = int(val)
            return "OK\n"
        if msg.startswith("GET_NETWORK "):
            parts = msg.split(" ")
            nid = int(parts[1])
            key = parts[2]
            if nid not in self.networks:
                return "FAIL\n"
            return f"{self.networks[nid].get(key, '')}\n"
        if msg.startswith("ENABLE_NETWORK "):
            return "OK\n"
        if msg.startswith("SELECT_NETWORK "):
            nid = int(msg.split()[1])
            if nid not in self.networks:
                return "FAIL\n"
            self.current_id = nid
            self.state = "COMPLETED"
            return "OK\n"
        if msg.startswith("REMOVE_NETWORK "):
            nid = int(msg.split()[1])
            if nid not in self.networks:
                return "FAIL\n"
            del self.networks[nid]
            if self.current_id == nid:
                self.state = "DISCONNECTED"
                self.current_id = -1
            return "OK\n"
        if msg == "DISCONNECT":
            if self.fail_disconnect:
                return "FAIL\n"
            self.state = "DISCONNECTED"
            return "OK\n"
        if msg == "SAVE_CONFIG":
            self.saved_count += 1
            return "OK\n"
        return "FAIL\n"

    def _serve(self):
        while not self.stop_ev.is_set():
            try:
                data, addr = self.sock.recvfrom(4096)
            except socket.timeout:
                continue
            except OSError:
                break
            resp = self._handle(data.decode("utf-8", errors="replace").strip(), addr)
            try:
                self.sock.sendto(resp.encode("utf-8"), addr)
            except OSError:
                pass


def make_fake_sysfs(base_dir, iface="wlan0", rx_bytes=100000, tx_bytes=50000):
    net = Path(base_dir) / "sys_net"
    w = net / iface
    (w / "wireless").mkdir(parents=True)
    stats = w / "statistics"
    stats.mkdir(parents=True)
    (w / "operstate").write_text("up\n")
    vals = {
        "rx_bytes": rx_bytes, "tx_bytes": tx_bytes,
        "rx_packets": 1200, "tx_packets": 900,
        "rx_errors": 2, "tx_errors": 1,
        "rx_dropped": 3, "tx_dropped": 0,
    }
    for k, v in vals.items():
        (stats / k).write_text(f"{v}\n")
    rfkill = Path(base_dir) / "sys_rfkill"
    rfkill.mkdir()
    r0 = rfkill / "rfkill0"
    r0.mkdir()
    (r0 / "type").write_text("wlan\n")
    (r0 / "soft").write_text("0\n")
    (r0 / "hard").write_text("0\n")
    return net, rfkill, stats


def make_fake_iw(path):
    script = Path(path)
    script.write_text("""\
#!/bin/sh
case "$3" in
  info)
    cat << 'EOF'
Interface wlan0
\tifindex 3
\ttype managed
\tchannel 31 (6115 MHz), width: 320 MHz, center1: 6105 MHz
\ttxpower 20.00 dBm
EOF
    ;;
  link)
    cat << 'EOF'
Connected to aa:bb:cc:dd:ee:02 (on wlan0)
\tSSID: LabWiFi7
\tfreq: 6115.0
\tsignal: -54 dBm
\trx bitrate: 2882.4 MBit/s 320MHz EHT-MCS 13 EHT-NSS 2 EHT-GI 0
\ttx bitrate: 2401.9 MBit/s 320MHz EHT-MCS 11 EHT-NSS 2 EHT-GI 0
\tLink 0 BSSID aa:bb:cc:dd:ee:02 freq 6115
\tLink 1 BSSID aa:bb:cc:dd:ee:03 freq 5180
EOF
    ;;
  station)
    cat << 'EOF'
Station aa:bb:cc:dd:ee:02 (on wlan0)
\tinactive time: 120 ms
\trx bytes: 9876543
\trx packets: 10000
\ttx bytes: 4321000
\ttx packets: 5000
\ttx retries: 25
\ttx failed: 2
\trx drop misc: 4
\tbeacon loss: 1
\tsignal: -54 dBm
\tsignal avg: -56 dBm
\texpected throughput: 1842.5Mbps
\tconnected time: 3600 seconds
EOF
    ;;
  survey)
    cat << 'EOF'
Survey data from wlan0
\tfrequency: 6115 MHz [in use]
\tnoise: -92 dBm
EOF
    ;;
esac
""")
    script.chmod(0o755)
    return script


class WifiLauncherAndMonitorTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tempdir = tempfile.TemporaryDirectory()
        cls.launcher = Path(cls.tempdir.name) / "card-launcher"
        cls.wifi_mon = Path(cls.tempdir.name) / "carddeck-wifi"
        cls.card_run = Path(cls.tempdir.name) / "card-run"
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
            flags + [
                str(PACKAGE / "src/carddeck-wifi.c"),
                str(PACKAGE / "src/wifi_ctl.c"),
                "-o", str(cls.wifi_mon),
            ],
            check=True,
        )
        subprocess.run(
            flags + [str(PACKAGE / "src/card-run.c"), "-o", str(cls.card_run)],
            check=True,
        )

    @classmethod
    def tearDownClass(cls):
        cls.tempdir.cleanup()

    def test_launcher_inline_wifi_widget_popup_crud_and_monitor_launch(self):
        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            net, rfkill, _ = make_fake_sysfs(base)
            ctrl_dir = base / "wpa_ctrl"
            wpa = MockWpaServer(ctrl_dir, "wlan0")

            wm = base / "carddeck-wm"
            log = base / "wm.log"
            pids = base / "pids"
            pids.mkdir()
            wm.write_text(f"""\
#!/bin/sh
cmd=$1; shift
case "$cmd" in
  spawn)
    id=$1; title=$2; shift 2
    printf 'spawn %s %s\\n' "$id" "$title" >> "{log}"
    printf '%s\\n' "$$" > "{pids}/$id"
    exec sleep 60
    ;;
  focus) printf 'focus %s\\n' "$1" >> "{log}" ;;
  ping|wait|slots|focus-launcher) exit 0 ;;
esac
""")
            wm.chmod(0o755)

            env = dict(
                os.environ,
                PATH=str(base) + os.pathsep + os.environ["PATH"],
                CARDDECK_STATE_DIR=str(base / "state"),
                CARDDECK_SOCKET=str(base / "launcher.sock"),
                CARDDECK_CARD_RUN=str(self.card_run),
                CARDDECK_WIFI_BIN=str(self.wifi_mon),
                CARDDECK_NET_SYSFS=str(net),
                CARDDECK_RFKILL_SYSFS=str(rfkill),
                CARDDECK_WPA_CTRL_DIR=str(ctrl_dir),
                CARDDECK_WIFI_IFACE="wlan0",
                CARDDECK_NO_FACTORY_SEED="1",
            )
            master, slave = pty.openpty()
            proc = subprocess.Popen(
                [self.launcher], stdin=slave, stdout=slave, stderr=slave, env=env
            )
            out = bytearray()

            def wait_for(needle, timeout=5.0):
                deadline = time.monotonic() + timeout
                while time.monotonic() < deadline:
                    if select.select([master], [], [], 0.05)[0]:
                        out.extend(os.read(master, 4096))
                    if needle in out:
                        return
                self.fail(f"timed out waiting for {needle!r}; out={out[-1200:]!r}")

            try:
                # 1. Dashboard renders two-line Network (row 10) + Address (row 11) with full IP and [w] WiFi / [m] Monitor
                wait_for(b"HomeNet")
                self.assertIn(b"Address  :", out)
                self.assertIn(b"\x1b[11;14H", out)
                self.assertIn(b"192.168.50.23", out)
                self.assertIn(b"[w] WiFi", out)
                self.assertIn(b"[m] Monitor", out)

                # 2. Click [w] WiFi at exact UTF-8 display column (row 10, col 29) -> opens pop-up
                out.clear()
                os.write(master, b"\x1b[<0;29;10M")
                wait_for(b"PublicOpen")
                self.assertIn(b"CARD-DECK: WIFI PROFILES", out)
                self.assertIn(b"HomeNet", out)
                self.assertIn(b"CoffeeShop", out)
                self.assertIn(b"LabWiFi7", out)

                # 3. Navigate down to CoffeeShop (saved idx 1) -> Enter switches profile
                out.clear()
                os.write(master, b"j\n")
                wait_for(b"Switching to saved network 'CoffeeShop'")
                self.assertEqual(wpa.current_id, 1)

                # 4. Edit CoffeeShop ('e') -> keep SSID, new PSK, priority 10
                out.clear()
                os.write(master, b"e")
                wait_for(b"New SSID")
                os.write(master, b"\n")
                wait_for(b"New passphrase")
                os.write(master, b"newpass1234\n")
                wait_for(b"Priority integer")
                os.write(master, b"10\n")
                wait_for(b"Updated profile [1]")
                self.assertEqual(wpa.networks[1]["psk"], "newpass1234")
                self.assertEqual(wpa.networks[1]["priority"], 10)

                # 5. Forget CoffeeShop ('d')
                out.clear()
                os.write(master, b"d")
                wait_for(b"Forgot saved network 'CoffeeShop'")
                self.assertNotIn(1, wpa.networks)

                # 6. After forgetting CoffeeShop (cursor stays at 1 = scan[0] HomeNet),
                # Enter reconnects saved HomeNet, then 'j' moves to scan[1] LabWiFi7 (WPA3 -> PSK prompt)
                out.clear()
                os.write(master, b"\n")  # cursor 1 -> HomeNet scan (already saved)
                wait_for(b"Switching to saved network 'HomeNet'")
                out.clear()
                os.write(master, b"j\n")  # cursor 2 -> LabWiFi7 (secured, prompts masked PSK)
                wait_for(b"Passphrase (Enter=connect")
                os.write(master, b"wifi7pass99\n")
                wait_for(b"Saved & connecting to 'LabWiFi7'")
                self.assertEqual(wpa.networks[wpa.current_id]["ssid"], "LabWiFi7")
                self.assertEqual(wpa.networks[wpa.current_id]["psk"], "wifi7pass99")
                self.assertGreaterEqual(wpa.saved_count, 3)

                # 7. Press bare Esc -> closes pop-up and returns to dashboard showing LabWiFi7 live!
                out.clear()
                os.write(master, b"\x1b")
                wait_for(b"CARD-DECK: LAUNCHER")
                wait_for(b"LabWiFi7")

                # 8. Press 'm' -> launches long-lived CardDeck-WiFi monitor card (singleton)
                os.write(master, b"m")
                deadline = time.monotonic() + 4.0
                while time.monotonic() < deadline and (not log.exists() or "spawn 1 CardDeck-WiFi" not in log.read_text()):
                    time.sleep(0.05)
                self.assertIn("spawn 1 CardDeck-WiFi", log.read_text())
                # Second 'm' focuses existing monitor card instead of duplicating
                os.write(master, b"m")
                deadline = time.monotonic() + 4.0
                while time.monotonic() < deadline and "focus 1" not in log.read_text():
                    time.sleep(0.05)
                self.assertIn("focus 1", log.read_text())
            finally:
                proc.terminate(); proc.wait(timeout=5)
                for p in pids.iterdir():
                    if p.name.isdigit():
                        try:
                            os.kill(int(p.read_text().strip()), signal.SIGTERM)
                        except ProcessLookupError:
                            pass
                os.close(master); os.close(slave)
                wpa.close()

    def test_wifi_monitor_card_diagnostics_wifi7_chart_and_focus_pause(self):
        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            net, rfkill, stats = make_fake_sysfs(base, rx_bytes=1000000, tx_bytes=500000)
            ctrl_dir = base / "wpa_ctrl"
            wpa = MockWpaServer(ctrl_dir, "wlan0")
            fake_iw = make_fake_iw(base / "iw")

            env = dict(
                os.environ,
                CARDDECK_NET_SYSFS=str(net),
                CARDDECK_RFKILL_SYSFS=str(rfkill),
                CARDDECK_WPA_CTRL_DIR=str(ctrl_dir),
                CARDDECK_WIFI_IFACE="wlan0",
                CARDDECK_IW_BIN=str(fake_iw),
            )
            try:
                # 1a. --once snapshot at YeeLoong 128x37 checks wide two-pane layout, RF / Wi-Fi 7 / Nearby APs / full-width charts
                import re
                wide_env = dict(env, COLUMNS="128", LINES="37")
                res = subprocess.run(
                    [self.wifi_mon, "--once"], capture_output=True, text=True, env=wide_env, check=True, timeout=5
                )
                txt = res.stdout
                self.assertIn("CARD-DECK: WIFI MONITOR", txt)
                self.assertIn("Wi-Fi 7 (802.11be / EHT)", txt)
                self.assertIn("6 GHz", txt)
                self.assertIn("ch 31", txt)
                self.assertIn("(6115 MHz)", txt)
                self.assertIn("320 MHz", txt)
                self.assertIn("EHT-MCS 13", txt)
                self.assertIn("MLO active (2 links)", txt)
                self.assertIn("SNR: 38 dB", txt)  # -54 - (-92) = 38 dB
                self.assertIn("retries 25 (0.50%)", txt)
                self.assertIn("failed 2 (0.04%)", txt)
                self.assertIn("beacon loss 1", txt)
                self.assertIn("Nearby APs", txt)
                self.assertIn("LabWiFi7", txt)
                self.assertIn("Throughput History (112s)", txt)
                self.assertIn("Signal History (112s)", txt)
                # Every framed line must use the full 128-column width (no blank right pane!)
                ansi_re = re.compile(r"\x1b\[[0-9;?]*[A-Za-z]")
                plain_lines = [
                    p for p in (ansi_re.sub("", ln) for ln in txt.splitlines()) if p.strip()
                ]
                self.assertEqual(len(plain_lines), 36)
                for ln in plain_lines:
                    self.assertEqual(len(ln), 128, f"line width {len(ln)} != 128: {ln!r}")

                # 1b. --once snapshot at narrow 80x24 stacks cleanly within 80 columns
                narrow_env = dict(env, COLUMNS="80", LINES="24")
                res_n = subprocess.run(
                    [self.wifi_mon, "--once"], capture_output=True, text=True, env=narrow_env, check=True, timeout=5
                )
                self.assertIn("Throughput (64s)", res_n.stdout)
                for ln in [p for p in (ansi_re.sub("", l) for l in res_n.stdout.splitlines()) if p.strip()]:
                    self.assertEqual(len(ln), 80, f"narrow line width {len(ln)} != 80: {ln!r}")

                # 2. Interactive PTY: verify throughput chart updates on counter delta AND pauses on FocusOut (\x1b[O)
                master, slave = pty.openpty()
                proc = subprocess.Popen(
                    [self.wifi_mon], stdin=slave, stdout=slave, stderr=slave, env=wide_env
                )
                out = bytearray()
                try:
                    deadline = time.monotonic() + 4.0
                    while time.monotonic() < deadline and b"Signal History" not in out:
                        if select.select([master], [], [], 0.05)[0]:
                            out.extend(os.read(master, 4096))
                    # Press 's' -> triggers wpa_supplicant SCAN
                    os.write(master, b"s")
                    deadline = time.monotonic() + 2.0
                    while time.monotonic() < deadline and "SCAN" not in wpa.commands:
                        if select.select([master], [], [], 0.05)[0]:
                            out.extend(os.read(master, 4096))
                    self.assertIn("SCAN", wpa.commands)

                    # Bump RX bytes by 2 MiB -> next 1s tick should display Mbps rate
                    (stats / "rx_bytes").write_text("3097152\n")
                    out.clear()
                    deadline = time.monotonic() + 3.0
                    while time.monotonic() < deadline and b"Mbps" not in out:
                        if select.select([master], [], [], 0.05)[0]:
                            out.extend(os.read(master, 4096))
                    self.assertIn(b"Mbps", out)

                    # Send FocusOut (\x1b[O): monitor skips terminal redraws while unfocused
                    # BUT continues lightweight 1s background sampling for the 60s chart!
                    os.write(master, b"\x1b[O")
                    time.sleep(0.15)
                    while select.select([master], [], [], 0.02)[0]:
                        os.read(master, 4096)
                    # Simulate a 3 MiB transfer while monitor card is hidden behind another card
                    (stats / "rx_bytes").write_text("6242880\n")
                    quiet = bytearray()
                    end_q = time.monotonic() + 1.5
                    while time.monotonic() < end_q:
                        if select.select([master], [], [], 0.05)[0]:
                            quiet.extend(os.read(master, 4096))
                    self.assertEqual(len(quiet), 0, f"monitor drew while unfocused: {quiet!r}")

                    # Send FocusIn (\x1b[I): immediately redraws with background-sampled peak Mbps!
                    resumed = bytearray()
                    os.write(master, b"\x1b[I")
                    deadline = time.monotonic() + 3.0
                    while time.monotonic() < deadline and b"peak " not in resumed:
                        if select.select([master], [], [], 0.05)[0]:
                            resumed.extend(os.read(master, 4096))
                    self.assertIn(b"Mbps", resumed)

                    # Clean quit with 'q'
                    os.write(master, b"q")
                    self.assertEqual(proc.wait(timeout=5), 0)
                finally:
                    if proc.poll() is None:
                        proc.kill(); proc.wait(timeout=5)
                    os.close(master); os.close(slave)
            finally:
                wpa.close()

    def test_carddeck_wifi_cli_json_and_profile_commands(self):
        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            net, rfkill, _ = make_fake_sysfs(base)
            ctrl_dir = base / "wpa_ctrl"
            # Mock wpa_cli shell wrapper talking to our python MockWpaServer via a tiny script
            wpa = MockWpaServer(ctrl_dir, "wlan0")
            fake_cli = base / "wpa_cli"
            fake_cli.write_text("""\
#!/usr/bin/env python3
import os, socket, sys, tempfile
args = sys.argv[1:]
ctrl = "/var/run/wpa_supplicant"
iface = "wlan0"
i = 0
while i < len(args):
    if args[i] == "-p": ctrl = args[i+1]; i += 2
    elif args[i] == "-i": iface = args[i+1]; i += 2
    else: break
cmd = " ".join(args[i:]).upper() if args[i] in ("status","scan","scan_results","list_networks","add_network","save_config","disconnect","signal_poll") else (args[i].upper() + " " + " ".join(args[i+1:]))
s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
local = os.path.join(tempfile.gettempdir(), f"mock-cli-{os.getpid()}.sock")
if os.path.exists(local): os.unlink(local)
s.bind(local)
try:
    s.sendto(cmd.encode(), os.path.join(ctrl, iface))
    s.settimeout(2.0)
    data, _ = s.recvfrom(8192)
    sys.stdout.write(data.decode())
finally:
    s.close()
    if os.path.exists(local): os.unlink(local)
""")
            fake_cli.chmod(0o755)
            env = dict(
                os.environ,
                CARDDECK_NET_SYSFS=str(net),
                CARDDECK_RFKILL_SYSFS=str(rfkill),
                CARDDECK_WPA_CTRL_DIR=str(ctrl_dir),
                CARDDECK_WIFI_IFACE="wlan0",
                CARDDECK_WPA_CLI_BIN=str(fake_cli),
            )
            try:
                r = subprocess.run([CARDDECK_BIN, "wifi", "status", "--json"],
                                   capture_output=True, text=True, env=env, check=True)
                st = json.loads(r.stdout)
                self.assertEqual(st["iface"], "wlan0")
                self.assertEqual(st["ssid"], "HomeNet")
                self.assertEqual(st["signal_dbm"], -54)

                r = subprocess.run([CARDDECK_BIN, "wifi", "saved", "--json"],
                                   capture_output=True, text=True, env=env, check=True)
                saved = json.loads(r.stdout)
                self.assertEqual(len(saved), 2)

                subprocess.run([CARDDECK_BIN, "wifi", "connect", "NewAP", "passphrase123"],
                               env=env, check=True, stdout=subprocess.DEVNULL)
                self.assertEqual(wpa.networks[wpa.current_id]["ssid"], "NewAP")

                # Reconnecting an existing WPA profile without passphrase must preserve its WPA settings
                saved_before = wpa.saved_count
                subprocess.run([CARDDECK_BIN, "wifi", "connect", "HomeNet"],
                               env=env, check=True, stdout=subprocess.DEVNULL)
                self.assertEqual(wpa.current_id, 0)
                self.assertEqual(wpa.networks[0]["key_mgmt"], "WPA-PSK")
                self.assertEqual(wpa.networks[0]["psk"], "secret1234")
                self.assertEqual(wpa.saved_count, saved_before + 1)

                # Connecting a brand-new SSID without passphrase configures an open network
                subprocess.run([CARDDECK_BIN, "wifi", "connect", "OpenCafe"],
                               env=env, check=True, stdout=subprocess.DEVNULL)
                self.assertEqual(wpa.networks[wpa.current_id]["ssid"], "OpenCafe")
                self.assertEqual(wpa.networks[wpa.current_id]["key_mgmt"], "NONE")

                # Failed wpa_supplicant responses (which real wpa_cli prints as FAIL with exit 0) must propagate non-zero and not save_config
                saved_before = wpa.saved_count
                nets_before = set(wpa.networks.keys())
                bad_psk = subprocess.run(
                    [CARDDECK_BIN, "wifi", "connect", "BadNet", "123"],
                    capture_output=True, text=True, env=env,
                )
                self.assertNotEqual(bad_psk.returncode, 0)
                self.assertEqual(set(wpa.networks.keys()), nets_before)
                self.assertEqual(wpa.saved_count, saved_before)

                bad_forget = subprocess.run(
                    [CARDDECK_BIN, "wifi", "forget", "999"],
                    capture_output=True, text=True, env=env,
                )
                self.assertNotEqual(bad_forget.returncode, 0)
                self.assertNotIn("Forgot WiFi profile", bad_forget.stdout)
                self.assertEqual(wpa.saved_count, saved_before)

                bad_edit = subprocess.run(
                    [CARDDECK_BIN, "wifi", "edit", "999", "--priority", "5"],
                    capture_output=True, text=True, env=env,
                )
                self.assertNotEqual(bad_edit.returncode, 0)
                self.assertNotIn("Updated WiFi profile", bad_edit.stdout)
                self.assertEqual(wpa.saved_count, saved_before)

                bad_edit_psk = subprocess.run(
                    [CARDDECK_BIN, "wifi", "edit", "0", "--psk", "123"],
                    capture_output=True, text=True, env=env,
                )
                self.assertNotEqual(bad_edit_psk.returncode, 0)
                self.assertEqual(wpa.networks[0]["psk"], "secret1234")
                self.assertEqual(wpa.saved_count, saved_before)

                wpa.fail_disconnect = True
                bad_disc = subprocess.run(
                    [CARDDECK_BIN, "wifi", "disconnect"],
                    capture_output=True, text=True, env=env,
                )
                self.assertNotEqual(bad_disc.returncode, 0)
                self.assertNotIn("Disconnected", bad_disc.stdout)
                wpa.fail_disconnect = False

                subprocess.run([CARDDECK_BIN, "wifi", "forget", "1"],
                               env=env, check=True, stdout=subprocess.DEVNULL)
                self.assertNotIn(1, wpa.networks)
            finally:
                wpa.close()

    def test_wifi_popup_scrolling_hit_testing_and_split_escape_sequences(self):
        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            net, rfkill, _ = make_fake_sysfs(base)
            ctrl_dir = base / "wpa_ctrl"
            wpa = MockWpaServer(ctrl_dir, "wlan0")
            wpa.networks = {
                i: {"ssid": f"SavedNet{i:02d}", "psk": "secret1234", "key_mgmt": "WPA-PSK", "priority": i}
                for i in range(10)
            }
            wpa.next_id = 10
            wpa.current_id = 0
            wpa.scan_results = [
                (f"aa:bb:cc:dd:ee:{i:02x}", 5180, -40 - i, "[WPA2-PSK-CCMP][ESS]", f"ScanNet{i:02d}")
                for i in range(12)
            ]

            wm = base / "carddeck-wm"
            wm.write_text("#!/bin/sh\nexit 0\n")
            wm.chmod(0o755)
            env = dict(
                os.environ,
                PATH=str(base) + os.pathsep + os.environ["PATH"],
                CARDDECK_STATE_DIR=str(base / "state"),
                CARDDECK_SOCKET=str(base / "launcher.sock"),
                CARDDECK_CARD_RUN=str(self.card_run),
                CARDDECK_NET_SYSFS=str(net),
                CARDDECK_RFKILL_SYSFS=str(rfkill),
                CARDDECK_WPA_CTRL_DIR=str(ctrl_dir),
                CARDDECK_WIFI_IFACE="wlan0",
                CARDDECK_NO_FACTORY_SEED="1",
            )
            master, slave = pty.openpty()
            proc = subprocess.Popen(
                [self.launcher], stdin=slave, stdout=slave, stderr=slave, env=env
            )
            out = bytearray()

            def wait_for(needle, timeout=5.0):
                deadline = time.monotonic() + timeout
                while time.monotonic() < deadline:
                    if select.select([master], [], [], 0.05)[0]:
                        out.extend(os.read(master, 4096))
                    if needle in out:
                        return
                self.fail(f"timed out waiting for {needle!r}; out={out[-1200:]!r}")

            try:
                wait_for(b"SavedNet00")
                out.clear()
                os.write(master, b"w")
                wait_for(b"SavedNet07")
                self.assertNotIn(b"SavedNet08", out)
                self.assertNotIn(b"ScanNet10", out)

                # Pressing 'j' 8 times scrolls SavedNet08 into view
                out.clear()
                os.write(master, b"j" * 8)
                wait_for(b"SavedNet08")

                # Clicking blank separator row (row 15) must NOT act on unseen SavedNet08/09
                os.write(master, b"\x1b[<0;10;15M")
                time.sleep(0.15)
                self.assertEqual(wpa.current_id, 0)

                # Clicking first visible saved row (row 7) while scrolled by 1 activates SavedNet01
                out.clear()
                os.write(master, b"\x1b[<0;10;7M")
                wait_for(b"Switching to saved network 'SavedNet01'")
                self.assertEqual(wpa.current_id, 1)

                # Move back to SavedNet08 via 'j' * 7, then Enter activates SavedNet08
                out.clear()
                os.write(master, b"j" * 7 + b"\n")
                wait_for(b"Switching to saved network 'SavedNet08'")
                self.assertEqual(wpa.current_id, 8)

                # Split escape sequence across reads (ESC, wait 250ms, then [A) must move Up to SavedNet07, not close popup
                out.clear()
                os.write(master, b"\x1b")
                time.sleep(0.25)
                os.write(master, b"[A\n")
                wait_for(b"Switching to saved network 'SavedNet07'")
                self.assertNotIn(b"CARD-DECK: LAUNCHER", out)
                self.assertEqual(wpa.current_id, 7)

                # Scroll down into ScanNet11 (beyond first 10 visible scan entries)
                out.clear()
                os.write(master, b"j" * 14)
                wait_for(b"ScanNet11")

                # Split SGR mouse sequence across reads (ESC, wait 250ms, then [<0;10;7M) clicks visible row 7
                # Scroll back to top of saved first so row 7 is SavedNet00
                os.write(master, b"k" * 21)
                wait_for(b"SavedNet00")
                out.clear()
                os.write(master, b"\x1b")
                time.sleep(0.25)
                os.write(master, b"[<0;10;7M")
                wait_for(b"Switching to saved network 'SavedNet00'")
                self.assertEqual(wpa.current_id, 0)

                # Isolated bare ESC still closes the popup after the short escape timeout
                out.clear()
                os.write(master, b"\x1b")
                wait_for(b"CARD-DECK: LAUNCHER")
            finally:
                proc.terminate(); proc.wait(timeout=5)
                os.close(master); os.close(slave)
                wpa.close()

    def test_rfkill_event_updates_launcher_immediately(self):
        import struct

        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            net, rfkill, _ = make_fake_sysfs(base)
            ctrl_dir = base / "wpa_ctrl"
            wpa = MockWpaServer(ctrl_dir, "wlan0")
            fifo = base / "rfkill.fifo"
            os.mkfifo(fifo)
            # Keep writer end open so launcher open(O_RDONLY|O_NONBLOCK) sees live stream
            wfd = os.open(fifo, os.O_RDWR | os.O_NONBLOCK)

            wm = base / "carddeck-wm"
            wm.write_text("#!/bin/sh\nexit 0\n")
            wm.chmod(0o755)

            env = dict(
                os.environ,
                PATH=str(base) + os.pathsep + os.environ["PATH"],
                CARDDECK_STATE_DIR=str(base / "state"),
                CARDDECK_SOCKET=str(base / "launcher.sock"),
                CARDDECK_CARD_RUN=str(self.card_run),
                CARDDECK_NET_SYSFS=str(net),
                CARDDECK_RFKILL_SYSFS=str(rfkill),
                CARDDECK_RFKILL_DEV=str(fifo),
                CARDDECK_WPA_CTRL_DIR=str(ctrl_dir),
                CARDDECK_WIFI_IFACE="wlan0",
                CARDDECK_NO_FACTORY_SEED="1",
            )
            master, slave = pty.openpty()
            proc = subprocess.Popen(
                [self.launcher], stdin=slave, stdout=slave, stderr=slave, env=env
            )
            out = bytearray()
            try:
                deadline = time.monotonic() + 4.0
                while time.monotonic() < deadline and b"HomeNet" not in out:
                    if select.select([master], [], [], 0.05)[0]:
                        out.extend(os.read(master, 4096))
                self.assertIn(b"HomeNet", out)

                # Flip rfkill0 hard=1 and emit an 8-byte struct rfkill_event (idx=0, type=WLAN=1, op=CHANGE=2, soft=0, hard=1)
                out.clear()
                (rfkill / "rfkill0" / "hard").write_text("1\n")
                t0 = time.monotonic()
                os.write(wfd, struct.pack("<IBBBB", 0, 1, 2, 0, 1))
                # Must reflect in < 0.6s (proving immediate /dev/rfkill wakeup, not 2s timer)
                deadline = t0 + 0.6
                while time.monotonic() < deadline and b"WiFi off (hardware rfkill)" not in out:
                    if select.select([master], [], [], 0.02)[0]:
                        out.extend(os.read(master, 4096))
                elapsed = time.monotonic() - t0
                self.assertIn(b"WiFi off (hardware rfkill)", out)
                self.assertLess(elapsed, 0.6)
            finally:
                proc.terminate(); proc.wait(timeout=5)
                os.close(wfd)
                os.close(master); os.close(slave)
                wpa.close()

    def test_async_wpa_scan_results_event_populates_monitor_and_popup(self):
        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            net, rfkill, _ = make_fake_sysfs(base)
            ctrl_dir = base / "wpa_ctrl"
            wpa = MockWpaServer(ctrl_dir, "wlan0")
            fake_iw = make_fake_iw(base / "iw")

            # Simulate expired wpa_supplicant BSS cache: only connected AP at startup,
            # then 4 APs delivered asynchronously 0.35s after SCAN via CTRL-EVENT-SCAN-RESULTS
            wpa.scan_results = [
                ("aa:bb:cc:dd:ee:01", 5180, -48, "[WPA2-PSK-CCMP][ESS]", "HomeNet"),
            ]
            wpa.scan_delay = 0.35
            wpa.post_scan_results = [
                ("aa:bb:cc:dd:ee:01", 5180, -48, "[WPA2-PSK-CCMP][ESS]", "HomeNet"),
                ("aa:bb:cc:dd:ee:02", 6115, -55, "[WPA2-SAE-GCMP-256][ESS]", "LabWiFi7"),
                ("aa:bb:cc:dd:ee:03", 2437, -64, "[ESS]", "PublicOpen"),
                ("aa:bb:cc:dd:ee:04", 2462, -71, "[WPA2-PSK-CCMP][ESS]", "NeighborAP"),
            ]

            wm = base / "carddeck-wm"
            wm.write_text("#!/bin/sh\nexit 0\n")
            wm.chmod(0o755)

            env = dict(
                os.environ,
                PATH=str(base) + os.pathsep + os.environ["PATH"],
                COLUMNS="128",
                LINES="37",
                CARDDECK_STATE_DIR=str(base / "state"),
                CARDDECK_SOCKET=str(base / "launcher.sock"),
                CARDDECK_CARD_RUN=str(self.card_run),
                CARDDECK_NET_SYSFS=str(net),
                CARDDECK_RFKILL_SYSFS=str(rfkill),
                CARDDECK_WPA_CTRL_DIR=str(ctrl_dir),
                CARDDECK_WIFI_IFACE="wlan0",
                CARDDECK_IW_BIN=str(fake_iw),
                CARDDECK_NO_FACTORY_SEED="1",
            )
            try:
                # 1. carddeck-wifi starts with 1 cached AP -> auto-triggers SCAN -> populates 4 APs on CTRL-EVENT-SCAN-RESULTS
                master, slave = pty.openpty()
                proc = subprocess.Popen([self.wifi_mon], stdin=slave, stdout=slave, stderr=slave, env=env)
                out = bytearray()
                try:
                    deadline = time.monotonic() + 3.0
                    while time.monotonic() < deadline and b"NeighborAP" not in out:
                        if select.select([master], [], [], 0.05)[0]:
                            out.extend(os.read(master, 4096))
                    self.assertIn(b"NeighborAP", out)
                    self.assertIn(b"4 APs", out)
                    os.write(master, b"q")
                    self.assertEqual(proc.wait(timeout=5), 0)
                finally:
                    if proc.poll() is None:
                        proc.kill(); proc.wait(timeout=5)
                    os.close(master); os.close(slave)

                # 2. Reset cache back to 1 AP and test [w] WiFi inline pop-up async scan event
                wpa.scan_results = [
                    ("aa:bb:cc:dd:ee:01", 5180, -48, "[WPA2-PSK-CCMP][ESS]", "HomeNet"),
                ]
                master, slave = pty.openpty()
                proc = subprocess.Popen([self.launcher], stdin=slave, stdout=slave, stderr=slave, env=env)
                out = bytearray()
                try:
                    deadline = time.monotonic() + 3.0
                    while time.monotonic() < deadline and b"HomeNet" not in out:
                        if select.select([master], [], [], 0.05)[0]:
                            out.extend(os.read(master, 4096))
                    out.clear()
                    os.write(master, b"w")
                    deadline = time.monotonic() + 3.0
                    while time.monotonic() < deadline and b"Scan complete (4 nearby networks)" not in out:
                        if select.select([master], [], [], 0.05)[0]:
                            out.extend(os.read(master, 4096))
                    self.assertIn(b"NeighborAP", out)
                    self.assertIn(b"Scan complete (4 nearby networks)", out)
                finally:
                    proc.terminate(); proc.wait(timeout=5)
                    os.close(master); os.close(slave)

                # 3. Reset cache back to 1 AP and verify carddeck-wifi --scan-wait waits for async scan completion
                wpa.scan_results = [
                    ("aa:bb:cc:dd:ee:01", 5180, -48, "[WPA2-PSK-CCMP][ESS]", "HomeNet"),
                ]
                t0 = time.monotonic()
                subprocess.run([self.wifi_mon, "--scan-wait"], env=env, check=True, timeout=5)
                dt = time.monotonic() - t0
                self.assertGreaterEqual(dt, 0.25)
                self.assertEqual(len(wpa.scan_results), 4)
            finally:
                wpa.close()

    def test_rtl8187_positive_rssi_beacon_fallback_and_full_39char_ipv6(self):
        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            net, rfkill, _ = make_fake_sysfs(base)
            ctrl_dir = base / "wpa_ctrl"
            wpa = MockWpaServer(ctrl_dir, "wlan0")
            fake_iw = make_fake_iw(base / "iw")

            # Exact rtl8187 saturated positive RSSI + AVG_BEACON_RSSI + max 39-char IPv6
            full_v6 = "2001:0db8:85a3:0000:0000:8a2e:0370:7334"
            wpa.ip6_address = full_v6
            wpa.signal_poll_reply = (
                "RSSI=13\nLINKSPEED=54\nNOISE=9999\nFREQUENCY=2437\n"
                "AVG_RSSI=106\nAVG_BEACON_RSSI=-23\n"
            )
            wm = base / "carddeck-wm"
            wm.write_text("#!/bin/sh\nexit 0\n")
            wm.chmod(0o755)
            env = dict(
                os.environ,
                PATH=str(base) + os.pathsep + os.environ["PATH"],
                COLUMNS="127",
                LINES="37",
                CARDDECK_STATE_DIR=str(base / "state"),
                CARDDECK_SOCKET=str(base / "launcher.sock"),
                CARDDECK_CARD_RUN=str(self.card_run),
                CARDDECK_NET_SYSFS=str(net),
                CARDDECK_RFKILL_SYSFS=str(rfkill),
                CARDDECK_WPA_CTRL_DIR=str(ctrl_dir),
                CARDDECK_WIFI_IFACE="wlan0",
                CARDDECK_IW_BIN=str(fake_iw),
                CARDDECK_NO_FACTORY_SEED="1",
            )
            try:
                # 1. Launcher renders full green bars (not "----") and full 39-char IPv6 untruncated on Row 11
                master, slave = pty.openpty()
                proc = subprocess.Popen([self.launcher], stdin=slave, stdout=slave, stderr=slave, env=env)
                out = bytearray()
                try:
                    deadline = time.monotonic() + 4.0
                    while time.monotonic() < deadline and full_v6.encode() not in out:
                        if select.select([master], [], [], 0.05)[0]:
                            out.extend(os.read(master, 4096))
                    self.assertIn(full_v6.encode(), out)
                    self.assertIn(f"192.168.50.23  |  {full_v6}".encode(), out)
                    self.assertIn("▂▄▆█".encode("utf-8"), out)
                    self.assertNotIn(b"---- HomeNet", out)
                finally:
                    proc.terminate(); proc.wait(timeout=5)
                    os.close(master); os.close(slave)

                # 2. Pure positive RSSI (no AVG_BEACON_RSSI) still yields full signal bars
                wpa.signal_poll_reply = "RSSI=11\nLINKSPEED=54\nNOISE=9999\nFREQUENCY=2437\n"
                master, slave = pty.openpty()
                proc = subprocess.Popen([self.launcher], stdin=slave, stdout=slave, stderr=slave, env=env)
                out = bytearray()
                try:
                    deadline = time.monotonic() + 4.0
                    while time.monotonic() < deadline and b"HomeNet" not in out:
                        if select.select([master], [], [], 0.05)[0]:
                            out.extend(os.read(master, 4096))
                    self.assertIn("▂▄▆█".encode("utf-8"), out)
                    self.assertNotIn(b"---- HomeNet", out)
                finally:
                    proc.terminate(); proc.wait(timeout=5)
                    os.close(master); os.close(slave)

                # 3. carddeck-wifi --once also displays full 39-char IPv6 and -23 dBm when iw link lacks signal
                wpa.signal_poll_reply = "RSSI=13\nAVG_BEACON_RSSI=-23\nFREQUENCY=2437\n"
                res = subprocess.run(
                    [self.wifi_mon, "--once"], capture_output=True, text=True,
                    env=dict(env, CARDDECK_IW_BIN="/bin/false"), check=True, timeout=5,
                )
                self.assertIn(full_v6, res.stdout)
                self.assertIn("-23 dBm", res.stdout)
            finally:
                wpa.close()

    def test_wifi_monitor_no_xenl_right_border_clip_and_sigwinch_reflow(self):
        import fcntl, re, struct, termios

        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            net, rfkill, _ = make_fake_sysfs(base)
            ctrl_dir = base / "wpa_ctrl"
            wpa = MockWpaServer(ctrl_dir, "wlan0")
            fake_iw = make_fake_iw(base / "iw")
            env = dict(
                os.environ,
                CARDDECK_NET_SYSFS=str(net),
                CARDDECK_RFKILL_SYSFS=str(rfkill),
                CARDDECK_WPA_CTRL_DIR=str(ctrl_dir),
                CARDDECK_WIFI_IFACE="wlan0",
                CARDDECK_IW_BIN=str(fake_iw),
            )
            try:
                # 1. Exact YeeLoong 127x37 check: NO \x1b[K on full-width lines (prevents VT100 xenl right-column erase)
                res = subprocess.run(
                    [self.wifi_mon, "--once"], capture_output=True, text=True,
                    env=dict(env, COLUMNS="127", LINES="37"), check=True, timeout=5,
                )
                self.assertNotIn("\x1b[K", res.stdout)
                ansi_re = re.compile(r"\x1b\[[0-9;?]*[A-Za-z]")
                plain = [p for p in (ansi_re.sub("", ln) for ln in res.stdout.splitlines()) if p.strip()]
                self.assertEqual(len(plain), 36)
                self.assertTrue(plain[0].endswith("[q] Close"), f"header clipped: {plain[0]!r}")
                for ln in plain[1:]:
                    self.assertEqual(len(ln), 127)
                    self.assertIn(ln[-1], ("┐", "│", "┤", "┘"), f"right border missing: {ln!r}")

                # 2. Live PTY resize 80x24 -> 127x37 via TIOCSWINSZ + SIGWINCH reflows dynamically
                master, slave = pty.openpty()
                fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 24, 80, 0, 0))
                proc = subprocess.Popen([self.wifi_mon], stdin=slave, stdout=slave, stderr=slave, env=env)
                out = bytearray()
                try:
                    deadline = time.monotonic() + 3.0
                    while time.monotonic() < deadline and b"Throughput (64s)" not in out:
                        if select.select([master], [], [], 0.05)[0]:
                            out.extend(os.read(master, 4096))
                    self.assertIn(b"Throughput (64s)", out)

                    out.clear()
                    fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 37, 127, 0, 0))
                    os.kill(proc.pid, signal.SIGWINCH)
                    deadline = time.monotonic() + 3.0
                    while time.monotonic() < deadline and b"Throughput History (111s)" not in out:
                        if select.select([master], [], [], 0.05)[0]:
                            out.extend(os.read(master, 4096))
                    self.assertIn(b"Throughput History (111s)", out)
                    self.assertIn(b"Nearby APs", out)
                    os.write(master, b"q")
                    self.assertEqual(proc.wait(timeout=5), 0)
                finally:
                    if proc.poll() is None:
                        proc.kill(); proc.wait(timeout=5)
                    os.close(master); os.close(slave)
            finally:
                wpa.close()

    def test_unicode_ssid_cjk_alignment_bad_psk_rejection_and_auth_fail_event(self):
        import re, unicodedata

        def disp_width(s):
            return sum(2 if unicodedata.east_asian_width(ch) in ("W", "F") else 1 for ch in s)

        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            net, rfkill, _ = make_fake_sysfs(base)
            ctrl_dir = base / "wpa_ctrl"
            wpa = MockWpaServer(ctrl_dir, "wlan0")
            fake_iw = make_fake_iw(base / "iw")

            # wpa_supplicant escapes non-ASCII bytes in SCAN_RESULTS as \xNN
            cjk_ssid = '客厅 "WiFi"'
            cjk_escaped = "".join(
                f"\\x{b:02x}" if b >= 0x80 else chr(b) for b in cjk_ssid.encode("utf-8")
            )
            wpa.scan_results = [
                ("aa:bb:cc:dd:ee:01", 5180, -48, "[WPA2-PSK-CCMP][ESS]", "HomeNet"),
                ("aa:bb:cc:dd:ee:05", 2437, -57, "[WPA2-PSK-CCMP][ESS]", cjk_escaped),
            ]
            wm = base / "carddeck-wm"
            wm.write_text("#!/bin/sh\nexit 0\n")
            wm.chmod(0o755)
            env = dict(
                os.environ,
                PATH=str(base) + os.pathsep + os.environ["PATH"],
                COLUMNS="127",
                LINES="37",
                CARDDECK_STATE_DIR=str(base / "state"),
                CARDDECK_SOCKET=str(base / "launcher.sock"),
                CARDDECK_CARD_RUN=str(self.card_run),
                CARDDECK_NET_SYSFS=str(net),
                CARDDECK_RFKILL_SYSFS=str(rfkill),
                CARDDECK_WPA_CTRL_DIR=str(ctrl_dir),
                CARDDECK_WIFI_IFACE="wlan0",
                CARDDECK_IW_BIN=str(fake_iw),
                CARDDECK_NO_FACTORY_SEED="1",
            )
            try:
                # 1. carddeck-wifi decodes \xNN CJK SSID and keeps exact 127-col display width alignment
                res = subprocess.run(
                    [self.wifi_mon, "--once"], capture_output=True, text=True, env=env, check=True, timeout=5
                )
                self.assertIn(cjk_ssid, res.stdout)
                ansi_re = re.compile(r"\x1b\[[0-9;?]*[A-Za-z]")
                for ln in [p for p in (ansi_re.sub("", l) for l in res.stdout.splitlines()) if p.strip()]:
                    self.assertEqual(disp_width(ln), 127, f"CJK display width {disp_width(ln)} != 127: {ln!r}")

                # 2. In [w] WiFi popup: < 8-char PSK is rejected cleanly, masked as '***', and CTRL-EVENT-SSID-TEMP-DISABLED shows auth error
                master, slave = pty.openpty()
                proc = subprocess.Popen([self.launcher], stdin=slave, stdout=slave, stderr=slave, env=env)
                out = bytearray()
                try:
                    deadline = time.monotonic() + 4.0
                    while time.monotonic() < deadline and b"HomeNet" not in out:
                        if select.select([master], [], [], 0.05)[0]:
                            out.extend(os.read(master, 4096))
                    out.clear()
                    os.write(master, b"w")
                    deadline = time.monotonic() + 4.0
                    while time.monotonic() < deadline and cjk_ssid.encode("utf-8") not in out:
                        if select.select([master], [], [], 0.05)[0]:
                            out.extend(os.read(master, 4096))
                    self.assertIn(cjk_ssid.encode("utf-8"), out)

                    # Add hidden CJK SSID with too-short PSK "123" -> masked as "***" and rejected cleanly
                    out.clear()
                    os.write(master, b"a")
                    deadline = time.monotonic() + 2.0
                    while time.monotonic() < deadline and b"New SSID" not in out:
                        if select.select([master], [], [], 0.05)[0]:
                            out.extend(os.read(master, 4096))
                    os.write(master, cjk_ssid.encode("utf-8") + b"\n")
                    deadline = time.monotonic() + 2.0
                    while time.monotonic() < deadline and b"Passphrase" not in out:
                        if select.select([master], [], [], 0.05)[0]:
                            out.extend(os.read(master, 4096))
                    out.clear()
                    os.write(master, b"123")
                    deadline = time.monotonic() + 2.0
                    while time.monotonic() < deadline and b"***" not in out:
                        if select.select([master], [], [], 0.05)[0]:
                            out.extend(os.read(master, 4096))
                    self.assertNotIn(b"123", out)
                    os.write(master, b"\n")
                    deadline = time.monotonic() + 2.0
                    while time.monotonic() < deadline and b"passphrase must be 8-63 characters" not in out:
                        if select.select([master], [], [], 0.05)[0]:
                            out.extend(os.read(master, 4096))
                    self.assertIn(b"passphrase must be 8-63 characters", out)

                    # Push CTRL-EVENT-SSID-TEMP-DISABLED -> shows clear auth failure banner without crashing
                    out.clear()
                    wpa._emit_event("<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"HomeNet\" reason=WRONG_KEY\n")
                    deadline = time.monotonic() + 2.0
                    while time.monotonic() < deadline and b"Authentication failed" not in out:
                        if select.select([master], [], [], 0.05)[0]:
                            out.extend(os.read(master, 4096))
                    self.assertIn(b"Authentication failed (check passphrase)", out)
                    self.assertIsNone(proc.poll())
                finally:
                    proc.terminate(); proc.wait(timeout=5)
                    os.close(master); os.close(slave)
            finally:
                wpa.close()

    def test_wired_only_fallback_disconnected_rfkill_and_chart_reset(self):
        import re

        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            # 1. Wired-only sysfs (ARPHRD_ETHER type=1, no wireless directory)
            net_wired = base / "sys_wired"
            eth = net_wired / "eth0"
            (eth / "statistics").mkdir(parents=True)
            (eth / "type").write_text("1\n")
            (eth / "operstate").write_text("up\n")
            for k in ("rx_bytes", "tx_bytes", "rx_packets", "tx_packets", "rx_errors", "tx_errors", "rx_dropped", "tx_dropped"):
                (eth / "statistics" / k).write_text("0\n")
            rf_empty = base / "rf_empty"
            rf_empty.mkdir()

            wm = base / "carddeck-wm"
            wm.write_text("#!/bin/sh\nexit 0\n")
            wm.chmod(0o755)
            env_wired = dict(
                os.environ,
                PATH=str(base) + os.pathsep + os.environ["PATH"],
                COLUMNS="127",
                LINES="37",
                CARDDECK_STATE_DIR=str(base / "state_w"),
                CARDDECK_SOCKET=str(base / "launcher_w.sock"),
                CARDDECK_CARD_RUN=str(self.card_run),
                CARDDECK_NET_SYSFS=str(net_wired),
                CARDDECK_RFKILL_SYSFS=str(rf_empty),
                CARDDECK_WPA_CTRL_DIR=str(base / "no_wpa"),
                CARDDECK_NO_FACTORY_SEED="1",
            )
            res = subprocess.run(
                [self.wifi_mon, "--once"], capture_output=True, text=True, env=env_wired, check=True, timeout=5
            )
            self.assertIn("none (no wireless adapter)", res.stdout)
            self.assertIn("Wired NIC: eth0", res.stdout)
            ansi_re = re.compile(r"\x1b\[[0-9;?]*[A-Za-z]")
            for ln in [p for p in (ansi_re.sub("", l) for l in res.stdout.splitlines()) if p.strip()]:
                self.assertEqual(len(ln), 127)

            master, slave = pty.openpty()
            proc = subprocess.Popen([self.launcher], stdin=slave, stdout=slave, stderr=slave, env=env_wired)
            out = bytearray()
            try:
                deadline = time.monotonic() + 4.0
                while time.monotonic() < deadline and b"Wired eth0" not in out:
                    if select.select([master], [], [], 0.05)[0]:
                        out.extend(os.read(master, 4096))
                self.assertIn(b"Wired eth0", out)
                out.clear()
                os.write(master, b"w")
                deadline = time.monotonic() + 2.0
                while time.monotonic() < deadline and b"No wireless adapter detected." not in out:
                    if select.select([master], [], [], 0.05)[0]:
                        out.extend(os.read(master, 4096))
                self.assertIn(b"No wireless adapter detected.", out)
            finally:
                proc.terminate(); proc.wait(timeout=5)
                os.close(master); os.close(slave)

            # 2. Disconnected + soft rfkill state AND [r] chart reset in carddeck-wifi
            net, rfkill, stats = make_fake_sysfs(base, rx_bytes=1000000, tx_bytes=500000)
            ctrl_dir = base / "wpa_ctrl"
            wpa = MockWpaServer(ctrl_dir, "wlan0")
            wpa.state = "DISCONNECTED"
            (rfkill / "rfkill0" / "soft").write_text("1\n")
            env_disc = dict(
                os.environ,
                COLUMNS="127",
                LINES="37",
                CARDDECK_NET_SYSFS=str(net),
                CARDDECK_RFKILL_SYSFS=str(rfkill),
                CARDDECK_WPA_CTRL_DIR=str(ctrl_dir),
                CARDDECK_WIFI_IFACE="wlan0",
                CARDDECK_IW_BIN="/bin/false",
            )
            try:
                master, slave = pty.openpty()
                proc = subprocess.Popen([self.wifi_mon], stdin=slave, stdout=slave, stderr=slave, env=env_disc)
                out = bytearray()
                try:
                    deadline = time.monotonic() + 4.0
                    while time.monotonic() < deadline and b"BLOCKED" not in out:
                        if select.select([master], [], [], 0.05)[0]:
                            out.extend(os.read(master, 4096))
                    self.assertIn(b"DISCONNECTED", out)
                    self.assertIn(b"BLOCKED", out)

                    # Spike RX to 4 MiB -> Mbps peak appears -> press 'r' -> peak resets to 1.0 KiB/s
                    (stats / "rx_bytes").write_text("5194304\n")
                    out.clear()
                    deadline = time.monotonic() + 3.0
                    while time.monotonic() < deadline and b"Mbps" not in out:
                        if select.select([master], [], [], 0.05)[0]:
                            out.extend(os.read(master, 4096))
                    self.assertIn(b"Mbps", out)

                    out.clear()
                    os.write(master, b"r")
                    deadline = time.monotonic() + 3.0
                    while time.monotonic() < deadline and b"peak 1.0 KiB/s" not in out:
                        if select.select([master], [], [], 0.05)[0]:
                            out.extend(os.read(master, 4096))
                    self.assertIn(b"peak 1.0 KiB/s", out)
                    os.write(master, b"q")
                    self.assertEqual(proc.wait(timeout=5), 0)
                finally:
                    if proc.poll() is None:
                        proc.kill(); proc.wait(timeout=5)
                    os.close(master); os.close(slave)
            finally:
                wpa.close()

    def test_s40_wpa_migration_wired_exit_and_wpa_restart_reattach(self):
        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            # 1. S40wpa_supplicant exits 0 silently on wired-only hardware
            net_wired = base / "sys_wired"
            (net_wired / "eth0").mkdir(parents=True)
            fake_wpa = base / "wpa_supplicant"
            wpa_log = base / "wpa.log"
            fake_wpa.write_text(f"#!/bin/sh\necho \"$@\" >> \"{wpa_log}\"\n")
            fake_wpa.chmod(0o755)
            env_s40_w = dict(
                os.environ,
                CARDDECK_NET_SYSFS=str(net_wired),
                CARDDECK_STATE_DIR=str(base / "st_w"),
                CARDDECK_WPA_CTRL_DIR=str(base / "ctrl_w"),
                CARDDECK_WPA_PIDFILE=str(base / "wpa_w.pid"),
                CARDDECK_WPA_BIN=str(fake_wpa),
            )
            subprocess.run([str(S40_WPA), "start"], env=env_s40_w, check=True)
            self.assertFalse(wpa_log.exists())

            # 2. S40wpa_supplicant migrates legacy /etc/wpa_supplicant.conf, injects ctrl_interface & update_config=1, sets 0600
            net, rfkill, _ = make_fake_sysfs(base)
            legacy = base / "legacy_wpa.conf"
            legacy.write_text('network={\n\tssid="LegacyAP"\n\tpsk="legacy1234"\n}\n')
            st_dir = base / "state"
            ctrl_dir = base / "wpa_ctrl"
            env_s40 = dict(
                os.environ,
                CARDDECK_NET_SYSFS=str(net),
                CARDDECK_STATE_DIR=str(st_dir),
                CARDDECK_LEGACY_WPA_CONF=str(legacy),
                CARDDECK_WPA_CTRL_DIR=str(ctrl_dir),
                CARDDECK_WPA_PIDFILE=str(base / "wpa.pid"),
                CARDDECK_WPA_BIN=str(fake_wpa),
            )
            subprocess.run([str(S40_WPA), "start"], env=env_s40, check=True)
            migrated = st_dir / "wpa_supplicant.conf"
            self.assertTrue(migrated.exists())
            self.assertEqual(migrated.stat().st_mode & 0o777, 0o600)
            txt = migrated.read_text()
            self.assertIn(f"ctrl_interface={ctrl_dir}", txt)
            self.assertIn("update_config=1", txt)
            self.assertIn('ssid="LegacyAP"', txt)
            self.assertIn("-i wlan0", wpa_log.read_text())

            # 3. carddeck-wifi survives wpa_supplicant CTRL-EVENT-TERMINATING + restart and re-attaches cleanly
            wpa1 = MockWpaServer(ctrl_dir, "wlan0")
            wpa2 = None
            env_mon = dict(
                os.environ,
                COLUMNS="127",
                LINES="37",
                CARDDECK_NET_SYSFS=str(net),
                CARDDECK_RFKILL_SYSFS=str(rfkill),
                CARDDECK_WPA_CTRL_DIR=str(ctrl_dir),
                CARDDECK_WIFI_IFACE="wlan0",
                CARDDECK_IW_BIN="/bin/false",
            )
            master, slave = pty.openpty()
            proc = subprocess.Popen([self.wifi_mon], stdin=slave, stdout=slave, stderr=slave, env=env_mon)
            out = bytearray()
            try:
                deadline = time.monotonic() + 4.0
                while time.monotonic() < deadline and b"HomeNet" not in out:
                    if select.select([master], [], [], 0.05)[0]:
                        out.extend(os.read(master, 4096))
                self.assertTrue(len(wpa1.attached) >= 1)

                # Simulate S40wpa_supplicant restart: emit TERMINATING, stop wpa1, start fresh wpa2 with new AP!
                wpa1._emit_event("<3>CTRL-EVENT-TERMINATING\n")
                time.sleep(0.15)
                wpa1.close()
                wpa1 = None

                wpa2 = MockWpaServer(ctrl_dir, "wlan0")
                wpa2.scan_delay = 0.15
                wpa2.post_scan_results = [
                    ("aa:bb:cc:dd:ee:01", 5180, -48, "[WPA2-PSK-CCMP][ESS]", "HomeNet"),
                    ("aa:bb:cc:dd:ee:09", 2437, -50, "[WPA2-PSK-CCMP][ESS]", "ReattachedAP"),
                ]
                # Wait for carddeck-wifi to automatically re-attach to wpa2 on its 1s loop
                deadline = time.monotonic() + 4.0
                while time.monotonic() < deadline and len(wpa2.attached) == 0:
                    if select.select([master], [], [], 0.05)[0]:
                        out.extend(os.read(master, 4096))
                self.assertGreaterEqual(len(wpa2.attached), 1, "carddeck-wifi failed to re-attach after wpa restart")

                # Press 's' -> new wpa2 receives SCAN and delivers ReattachedAP via CTRL-EVENT-SCAN-RESULTS!
                out.clear()
                os.write(master, b"s")
                deadline = time.monotonic() + 4.0
                while time.monotonic() < deadline and b"ReattachedAP" not in out:
                    if select.select([master], [], [], 0.05)[0]:
                        out.extend(os.read(master, 4096))
                self.assertIn(b"ReattachedAP", out)
                os.write(master, b"q")
                self.assertEqual(proc.wait(timeout=5), 0)
            finally:
                if proc.poll() is None:
                    proc.kill(); proc.wait(timeout=5)
                os.close(master); os.close(slave)
                if wpa1 is not None:
                    wpa1.close()
                if wpa2 is not None:
                    wpa2.close()

    def test_wifi_popup_short_terminal_viewport_and_rendered_hit_testing(self):
        import fcntl, struct, termios, unicodedata

        class VtScreen:
            def __init__(self, rows, cols):
                self.rows = rows
                self.cols = cols
                self.grid = [[" "] * cols for _ in range(rows)]
                self.r = 0
                self.c = 0
                self.pending_wrap = False
                self.scroll_count = 0
                self._buf = bytearray()

            def resize(self, rows, cols):
                self.rows = rows
                self.cols = cols
                self.grid = [[" "] * cols for _ in range(rows)]
                self.r = 0
                self.c = 0
                self.pending_wrap = False

            def _newline(self):
                self.pending_wrap = False
                if self.r + 1 >= self.rows:
                    self.grid.pop(0)
                    self.grid.append([" "] * self.cols)
                    self.scroll_count += 1
                else:
                    self.r += 1

            def _put_char(self, ch):
                w = 2 if unicodedata.east_asian_width(ch) in ("W", "F") else 1
                if self.pending_wrap or self.c + w > self.cols:
                    self._newline()
                    self.c = 0
                self.grid[self.r][self.c] = ch
                if w == 2 and self.c + 1 < self.cols:
                    self.grid[self.r][self.c + 1] = ""
                self.c += w
                if self.c >= self.cols:
                    self.c = self.cols - 1
                    self.pending_wrap = True

            def feed(self, data: bytes):
                self._buf.extend(data)
                text = self._buf.decode("utf-8", errors="ignore")
                # Keep trailing incomplete UTF-8 sequence if any
                for tail in range(1, min(4, len(self._buf)) + 1):
                    try:
                        self._buf[-tail:].decode("utf-8")
                    except UnicodeDecodeError:
                        if tail < len(self._buf) and (self._buf[-tail] & 0x80):
                            text = self._buf[:-tail].decode("utf-8", errors="ignore")
                            self._buf = self._buf[-tail:]
                            break
                else:
                    self._buf.clear()

                i = 0
                n = len(text)
                while i < n:
                    ch = text[i]
                    if ch == "\x1b" and i + 1 < n and text[i + 1] == "[":
                        j = i + 2
                        while j < n and not ("@" <= text[j] <= "~"):
                            j += 1
                        if j >= n:
                            self._buf = bytearray(text[i:].encode("utf-8")) + self._buf
                            break
                        params = text[i + 2:j]
                        cmd = text[j]
                        i = j + 1
                        if cmd == "H":
                            parts = params.split(";") if params else []
                            rr = int(parts[0]) - 1 if len(parts) >= 1 and parts[0] else 0
                            cc = int(parts[1]) - 1 if len(parts) >= 2 and parts[1] else 0
                            self.r = max(0, min(self.rows - 1, rr))
                            self.c = max(0, min(self.cols - 1, cc))
                            self.pending_wrap = False
                        elif cmd == "J":
                            mode = int(params) if params.isdigit() else 0
                            if mode == 2:
                                self.grid = [[" "] * self.cols for _ in range(self.rows)]
                            elif mode == 0:
                                for x in range(self.c, self.cols):
                                    self.grid[self.r][x] = " "
                                for row_idx in range(self.r + 1, self.rows):
                                    self.grid[row_idx] = [" "] * self.cols
                        elif cmd == "K":
                            for x in range(self.c, self.cols):
                                self.grid[self.r][x] = " "
                        continue
                    if ch == "\r":
                        self.c = 0
                        self.pending_wrap = False
                    elif ch == "\n":
                        self._newline()
                    elif ch == "\b":
                        self.c = max(0, self.c - 1)
                        self.pending_wrap = False
                    elif ord(ch) >= 0x20:
                        self._put_char(ch)
                    i += 1

            def lines(self):
                return ["".join(row).rstrip() for row in self.grid]

            def find_row(self, needle):
                for idx, ln in enumerate(self.lines(), start=1):
                    if needle in ln:
                        return idx
                return None

        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            net, rfkill, _ = make_fake_sysfs(base)
            ctrl_dir = base / "wpa_ctrl"
            wpa = MockWpaServer(ctrl_dir, "wlan0")
            # Long connected SSID that would exceed 80 columns on the Status line if unclipped
            long_ssid = "VeryLongEnterpriseNetworkName001"
            wpa.networks = {
                0: {"ssid": long_ssid, "psk": "secret1234", "key_mgmt": "WPA-PSK", "priority": 0},
                **{
                    i: {"ssid": f"SavedNet{i:02d}", "psk": "secret1234", "key_mgmt": "WPA-PSK", "priority": i}
                    for i in range(1, 8)
                },
            }
            wpa.next_id = 8
            wpa.current_id = 0
            wpa.scan_results = [
                ("aa:bb:cc:dd:ee:00", 5180, -40, "[ESS]", "ScanNet00"),
                *[
                    (f"aa:bb:cc:dd:ee:{i:02x}", 5180, -40 - i, "[WPA2-PSK-CCMP][ESS]", f"ScanNet{i:02d}")
                    for i in range(1, 10)
                ],
            ]
            wpa.scan_delay = 0.05
            wpa.post_scan_results = list(wpa.scan_results)

            wm = base / "carddeck-wm"
            wm.write_text("#!/bin/sh\nexit 0\n")
            wm.chmod(0o755)
            env = dict(
                os.environ,
                PATH=str(base) + os.pathsep + os.environ["PATH"],
                CARDDECK_STATE_DIR=str(base / "state"),
                CARDDECK_SOCKET=str(base / "launcher.sock"),
                CARDDECK_CARD_RUN=str(self.card_run),
                CARDDECK_NET_SYSFS=str(net),
                CARDDECK_RFKILL_SYSFS=str(rfkill),
                CARDDECK_WPA_CTRL_DIR=str(ctrl_dir),
                CARDDECK_WIFI_IFACE="wlan0",
                CARDDECK_NO_FACTORY_SEED="1",
            )
            master, slave = pty.openpty()
            # Real 80x24 short terminal via TIOCSWINSZ (reproduces the GNU screen 80x24 setup)
            fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 24, 80, 0, 0))
            proc = subprocess.Popen(
                [self.launcher], stdin=slave, stdout=slave, stderr=slave, env=env
            )
            screen = VtScreen(24, 80)
            raw_out = bytearray()

            def drain_until(needle, timeout=5.0):
                deadline = time.monotonic() + timeout
                while time.monotonic() < deadline:
                    if select.select([master], [], [], 0.05)[0]:
                        chunk = os.read(master, 4096)
                        raw_out.extend(chunk)
                        screen.feed(chunk)
                    if screen.find_row(needle) is not None:
                        return
                self.fail(
                    f"timed out waiting for {needle!r} on screen; lines={screen.lines()!r}"
                )

            try:
                drain_until(long_ssid[:20])
                screen.scroll_count = 0
                os.write(master, b"w")
                drain_until("Scan complete (10 nearby networks)")

                # 1. Popup MUST fit inside 80x24 without scrolling the terminal or wrapping Status
                self.assertEqual(screen.scroll_count, 0, f"80x24 terminal scrolled: {screen.lines()!r}")
                self.assertEqual(screen.find_row("CARD-DECK: WIFI PROFILES"), 1)
                self.assertIsNotNone(screen.find_row("Saved Networks (1-7/8)"))
                self.assertIsNotNone(screen.find_row("Nearby Networks (1-7/10)"))
                self.assertIsNotNone(screen.find_row("ScanNet00"))
                self.assertIsNone(screen.find_row("SavedNet07"))
                self.assertIsNone(screen.find_row("ScanNet07"))

                # 2. Clicking ScanNet00 at its ACTUAL rendered screen row must connect ScanNet00 (NOT SavedNet05!)
                scan0_row = screen.find_row("ScanNet00")
                self.assertIsNotNone(scan0_row)
                os.write(master, f"\x1b[<0;10;{scan0_row}M".encode())
                drain_until("Connected to open network 'ScanNet00'")
                self.assertNotEqual(wpa.current_id, 5)
                self.assertEqual(wpa.networks[wpa.current_id]["ssid"], "ScanNet00")
                self.assertEqual(screen.scroll_count, 0)

                # 3. Scroll up to SavedNet00 (SavedNet07 leaves viewport), then down to SavedNet07 and click it
                os.write(master, b"k" * 8)
                drain_until(long_ssid[:20])
                self.assertIsNone(screen.find_row("SavedNet07"))
                os.write(master, b"j" * 7)
                drain_until("SavedNet07")
                self.assertEqual(screen.scroll_count, 0)
                saved7_row = screen.find_row("SavedNet07")
                self.assertIsNotNone(saved7_row)
                os.write(master, f"\x1b[<0;10;{saved7_row}M".encode())
                drain_until("Switching to saved network 'SavedNet07'")
                self.assertEqual(wpa.current_id, 7)

                # 4. Scroll down into Nearby viewport to bring ScanNet09 into view and click it
                os.write(master, b"j" * 11)
                drain_until("ScanNet09")
                self.assertEqual(screen.scroll_count, 0)
                scan9_row = screen.find_row("ScanNet09")
                self.assertIsNotNone(scan9_row)
                os.write(master, f"\x1b[<0;10;{scan9_row}M".encode())
                drain_until("Passphrase (Enter=connect")
                self.assertEqual(screen.scroll_count, 0)
                os.write(master, b"\x1b")
                drain_until("Cancelled")

                # 5. Shrink even further to 50x16 via TIOCSWINSZ + SIGWINCH -> no wrap, no scroll, click works
                fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 16, 50, 0, 0))
                screen.resize(16, 50)
                os.kill(proc.pid, signal.SIGWINCH)
                drain_until("ScanNet09")
                self.assertEqual(screen.scroll_count, 0)
                self.assertEqual(screen.find_row("CARD-DECK: WIFI PROFILES"), 1)
                scan9_short_row = screen.find_row("ScanNet09")
                self.assertIsNotNone(scan9_short_row)
                self.assertLessEqual(scan9_short_row, 15)
                os.write(master, f"\x1b[<0;10;{scan9_short_row}M".encode())
                drain_until("Passphrase (Enter=connect")
                self.assertEqual(screen.scroll_count, 0)
                os.write(master, b"\x1b")
                drain_until("Cancelled")

                # 6. Expand to 127x37 via TIOCSWINSZ + SIGWINCH -> SavedNet01..07 + ScanNet00..09 visible at once
                fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 37, 127, 0, 0))
                screen.resize(37, 127)
                os.kill(proc.pid, signal.SIGWINCH)
                drain_until("ScanNet09")
                self.assertEqual(screen.scroll_count, 0)
                self.assertIsNotNone(screen.find_row("SavedNet01"))
                self.assertIsNotNone(screen.find_row("SavedNet07"))
                self.assertIsNotNone(screen.find_row("ScanNet00"))
                self.assertIsNotNone(screen.find_row("ScanNet09"))
                scan0_wide_row = screen.find_row("ScanNet00")
                os.write(master, f"\x1b[<0;10;{scan0_wide_row}M".encode())
                drain_until("Switching to saved network 'ScanNet00'")
                self.assertEqual(wpa.networks[wpa.current_id]["ssid"], "ScanNet00")
            finally:
                proc.terminate(); proc.wait(timeout=5)
                os.close(master); os.close(slave)
                wpa.close()

    def test_wifi_popup_tiny_terminal_visibility_and_action_guards(self):
        import fcntl, struct, termios

        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            net, rfkill, _ = make_fake_sysfs(base)
            ctrl_dir = base / "wpa_ctrl"
            wpa = MockWpaServer(ctrl_dir, "wlan0")
            wpa.networks = {
                0: {"ssid": "SavedZero", "psk": "secret1234", "key_mgmt": "WPA-PSK", "priority": 0},
                1: {"ssid": "SavedOne", "psk": "secret1234", "key_mgmt": "WPA-PSK", "priority": 1},
            }
            wpa.next_id = 2
            wpa.current_id = 1
            wpa.scan_results = [
                ("aa:bb:cc:dd:ee:00", 5180, -40, "[ESS]", "ScanZero"),
            ]
            wpa.scan_delay = 0.05
            wpa.post_scan_results = list(wpa.scan_results)

            wm = base / "carddeck-wm"
            wm.write_text("#!/bin/sh\nexit 0\n")
            wm.chmod(0o755)
            env = dict(
                os.environ,
                PATH=str(base) + os.pathsep + os.environ["PATH"],
                CARDDECK_STATE_DIR=str(base / "state"),
                CARDDECK_SOCKET=str(base / "launcher.sock"),
                CARDDECK_CARD_RUN=str(self.card_run),
                CARDDECK_NET_SYSFS=str(net),
                CARDDECK_RFKILL_SYSFS=str(rfkill),
                CARDDECK_WPA_CTRL_DIR=str(ctrl_dir),
                CARDDECK_WIFI_IFACE="wlan0",
                CARDDECK_NO_FACTORY_SEED="1",
            )
            master, slave = pty.openpty()
            # 80x7: 1 list row available; when cursor starts at SavedZero, SavedZero MUST be rendered
            fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 7, 80, 0, 0))
            proc = subprocess.Popen(
                [self.launcher], stdin=slave, stdout=slave, stderr=slave, env=env
            )
            out = bytearray()

            def wait_for(needle, timeout=5.0):
                deadline = time.monotonic() + timeout
                while time.monotonic() < deadline:
                    if select.select([master], [], [], 0.05)[0]:
                        out.extend(os.read(master, 4096))
                    if needle in out:
                        return
                self.fail(f"timed out waiting for {needle!r}; out={out[-1200:]!r}")

            def last_frame():
                return bytes(out.split(b"\x1b[H\x1b[2J")[-1])

            try:
                wait_for(b"SavedOne")
                out.clear()
                os.write(master, b"w")
                wait_for(b"Scan complete (1 nearby networks)")
                frame = last_frame()
                self.assertIn(b"[0]", frame)
                self.assertIn(b"SavedZero", frame)

                # Moving cursor into Nearby section swaps the 1 visible list row to ScanZero
                out.clear()
                os.write(master, b"jj")
                wait_for(b"ScanZero")
                frame = last_frame()
                self.assertIn(b"ScanZero", frame)
                self.assertNotIn(b"[0]", frame)
                self.assertNotIn(b"[1]", frame)

                # Moving back to SavedZero makes SavedZero visible again; Enter connects it
                out.clear()
                os.write(master, b"kk")
                wait_for(b"[0]")
                os.write(master, b"\n")
                wait_for(b"Switching to saved network 'SavedZero'")
                self.assertEqual(wpa.current_id, 0)

                # Shrink to 80x6 (0 list rows available): selection is hidden; d, e, Enter must NOT act
                out.clear()
                fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 6, 80, 0, 0))
                os.kill(proc.pid, signal.SIGWINCH)
                wait_for(b"Terminal too short to display selection; resize taller")
                frame = last_frame()
                self.assertNotIn(b"[0]", frame)
                self.assertNotIn(b"[1]", frame)
                self.assertNotIn(b"ScanZero", frame)

                os.write(master, b"d")
                wait_for(b"\x1b[1;31mTerminal too short to display selection; resize taller")
                self.assertEqual(set(wpa.networks.keys()), {0, 1})

                out.clear()
                os.write(master, b"e")
                wait_for(b"\x1b[1;31mTerminal too short to display selection; resize taller")
                self.assertNotIn(b"New SSID", out)

                out.clear()
                os.write(master, b"j\n")
                wait_for(b"\x1b[1;31mTerminal too short to display selection; resize taller")
                self.assertEqual(wpa.current_id, 0)

                # 80x7 with 0 scan results also has list_avail == 0 (scan placeholder takes the 1 row): d must NOT delete SavedZero
                wpa.scan_results = []
                wpa.post_scan_results = []
                fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 7, 80, 0, 0))
                os.kill(proc.pid, signal.SIGWINCH)
                out.clear()
                os.write(master, b"s")
                wait_for(b"no scan results")
                out.clear()
                os.write(master, b"d")
                wait_for(b"\x1b[1;31mTerminal too short to display selection; resize taller")
                self.assertEqual(set(wpa.networks.keys()), {0, 1})
            finally:
                proc.terminate(); proc.wait(timeout=5)
                os.close(master); os.close(slave)
                wpa.close()
