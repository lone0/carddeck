import os
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[3]
LAUNCHER = ROOT / "board/carddeck/overlay/usr/bin/carddeck-btop"


class BtopLauncherTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.path = Path(self.directory.name)
        self.env = dict(os.environ, XDG_RUNTIME_DIR=str(self.path),
                        STATE=str(self.path),
                        PATH=str(self.path) + os.pathsep + os.environ["PATH"])
        self.script("swaymsg", """\
#!/bin/sh
if [ "$1" = "-t" ]; then
    [ ! -e "$STATE/fail" ] || exit 1
    if [ -e "$STATE/card" ]; then
        printf '%s\\n' '{"nodes":[{"nodes":[{"id":42,"app_id":"carddeck-btop"}]}]}'
    else
        printf '%s\\n' '{"nodes":[]}'
    fi
else
    printf '%s\\n' "$*" >> "$STATE/focus"
    if [ -e "$STATE/focus-fail" ]; then
        printf '%s\\n' '[{"success":false}]'
    else
        printf '%s\\n' '[{"success":true}]'
    fi
fi
""")
        self.script("foot", """\
#!/bin/sh
printf '%s\\n' "$*" >> "$STATE/launch"
sleep 0.3
: > "$STATE/card"
""")

    def script(self, name, content):
        path = self.path / name
        path.write_text(content)
        path.chmod(0o755)

    def test_concurrent_clicks_reuse_card_and_reopen_after_close(self):
        processes = [subprocess.Popen([LAUNCHER], env=self.env) for _ in range(4)]
        for process in processes:
            self.assertEqual(process.wait(timeout=10), 0)
        self.assertEqual(len((self.path / "launch").read_text().splitlines()), 1)
        self.assertEqual(
            (self.path / "focus").read_text().splitlines(),
            ["-r fullscreen disable; [con_id=42] focus; fullscreen enable"] * 3,
        )
        (self.path / "card").unlink()
        subprocess.run([LAUNCHER], env=self.env, check=True, timeout=10)
        self.assertEqual(len((self.path / "launch").read_text().splitlines()), 2)

    def test_compositor_failure_does_not_launch(self):
        (self.path / "fail").touch()
        result = subprocess.run([LAUNCHER], env=self.env, timeout=10)
        self.assertNotEqual(result.returncode, 0)
        self.assertFalse((self.path / "launch").exists())

    def test_focus_failure_does_not_launch_duplicate(self):
        (self.path / "card").touch()
        (self.path / "focus-fail").touch()
        result = subprocess.run([LAUNCHER], env=self.env, timeout=10)
        self.assertNotEqual(result.returncode, 0)
        self.assertFalse((self.path / "launch").exists())
