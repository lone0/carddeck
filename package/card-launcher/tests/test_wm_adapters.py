import os
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[3]
WAYLAND_WM = ROOT / "board/carddeck/wayland/overlay/usr/bin/carddeck-wm"
X11_WM = ROOT / "board/carddeck/x11/overlay/usr/bin/carddeck-wm"


class WaylandWmAdapterTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.path = Path(self.directory.name)
        self.env = dict(
            os.environ,
            STATE=str(self.path),
            PATH=str(self.path) + os.pathsep + os.environ["PATH"],
        )
        self.script("swaymsg", """\
#!/bin/sh
if [ "$1" = "-t" ] && [ "$2" = "get_version" ]; then
    [ ! -e "$STATE/down" ]
elif [ "$1" = "-t" ] && [ "$2" = "get_tree" ]; then
    [ ! -e "$STATE/down" ] || exit 1
    printf '%s\\n' '{"nodes":[{"type":"workspace","nodes":[{"type":"con","id":10,"app_id":"carddeck-launcher"},{"type":"con","id":42,"app_id":"carddeck-card-7"}]}]}'
else
    printf '%s\\n' "$*" >> "$STATE/focus"
    printf '%s\\n' '[{"success":true}]'
fi
""")
        self.script("foot", """\
#!/bin/sh
printf '%s\\n' "$*" >> "$STATE/spawn"
""")

    def script(self, name, content):
        path = self.path / name
        path.write_text(content)
        path.chmod(0o755)

    def test_spawn_focus_wait_and_ping(self):
        subprocess.run(
            [WAYLAND_WM, "spawn", "7", "CardDeck-btop", "--", "card-run", "7"],
            env=self.env, check=True, timeout=5,
        )
        self.assertEqual(
            (self.path / "spawn").read_text().strip(),
            "--app-id=carddeck-card-7 --title=CardDeck-btop card-run 7",
        )
        subprocess.run([WAYLAND_WM, "wait", "7"], env=self.env, check=True, timeout=5)
        slots = subprocess.run(
            [WAYLAND_WM, "slots"], env=self.env, capture_output=True, text=True, check=True, timeout=5
        )
        self.assertEqual(slots.stdout.strip(), "7 2")
        subprocess.run([WAYLAND_WM, "focus", "7"], env=self.env, check=True, timeout=5)
        subprocess.run([WAYLAND_WM, "focus-launcher"], env=self.env, check=True, timeout=5)
        self.assertEqual(
            (self.path / "focus").read_text().splitlines(),
            [
                "-r fullscreen disable; [con_id=42] focus; fullscreen enable",
                "-r fullscreen disable; [con_id=10] focus; fullscreen enable",
            ],
        )
        subprocess.run([WAYLAND_WM, "ping"], env=self.env, check=True, timeout=5)
        (self.path / "down").touch()
        self.assertNotEqual(
            subprocess.run([WAYLAND_WM, "ping"], env=self.env, timeout=5).returncode, 0
        )


class X11WmAdapterTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.path = Path(self.directory.name)
        self.env = dict(
            os.environ,
            DISPLAY=":0.0",
            STATE=str(self.path),
            PATH=str(self.path) + os.pathsep + os.environ["PATH"],
        )
        self.script("ratpoison", """\
#!/bin/sh
if [ "$1" = "-c" ] && [ "$2" = "version" ]; then
    [ ! -e "$STATE/down" ]
elif [ "$1" = "-c" ] && [ "$2" = "windows %n %a" ]; then
    [ ! -e "$STATE/down" ] || exit 1
    printf '%s\\n' '0 carddeck-launcher'
    printf '%s\\n' '2 carddeck-card-7'
else
    printf '%s\\n' "$*" >> "$STATE/focus"
fi
""")
        self.script("xterm", """\
#!/bin/sh
printf '%s\\n' "$*" >> "$STATE/spawn"
""")

    def script(self, name, content):
        path = self.path / name
        path.write_text(content)
        path.chmod(0o755)

    def test_spawn_focus_wait_and_ping(self):
        subprocess.run(
            [X11_WM, "spawn", "7", "CardDeck-btop", "--", "card-run", "7"],
            env=self.env, check=True, timeout=5,
        )
        self.assertEqual(
            (self.path / "spawn").read_text().strip(),
            "-name carddeck-card-7 -T CardDeck-btop -e card-run 7",
        )
        subprocess.run([X11_WM, "wait", "7"], env=self.env, check=True, timeout=5)
        slots = subprocess.run(
            [X11_WM, "slots"], env=self.env, capture_output=True, text=True, check=True, timeout=5
        )
        self.assertEqual(slots.stdout.strip(), "7 2")
        subprocess.run([X11_WM, "focus", "7"], env=self.env, check=True, timeout=5)
        subprocess.run([X11_WM, "focus-launcher"], env=self.env, check=True, timeout=5)
        self.assertEqual(
            (self.path / "focus").read_text().splitlines(),
            ["-c select 2", "-c select 0"],
        )
        subprocess.run([X11_WM, "ping"], env=self.env, check=True, timeout=5)
        (self.path / "down").touch()
        self.assertNotEqual(
            subprocess.run([X11_WM, "ping"], env=self.env, timeout=5).returncode, 0
        )
