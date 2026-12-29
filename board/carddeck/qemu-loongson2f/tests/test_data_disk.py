import os
from pathlib import Path
import subprocess
import tempfile
import unittest


LAUNCHER = Path(__file__).resolve().parents[1] / "run-qemu.sh"


class Loongson2fDataDiskTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.directory = Path(self.temp.name)
        self.disk = self.directory / "data.ext4"
        self.log = self.directory / "format.log"
        self.args = self.directory / "qemu-args"
        self.images = self.directory / "images"
        self.images.mkdir()
        (self.images / "vmlinux").write_bytes(b"kernel")
        (self.images / "rootfs.ext2").write_bytes(b"root image")
        self.command("mke2fs", '#!/bin/sh\nprintf "format\\n" >> "$TEST_LOG"\nexit "${FAIL_FORMAT:-0}"\n')
        self.command(
            "blkid",
            '#!/bin/sh\n[ "${BAD_DISK:-0}" = 1 ] && exit 1\n'
            'case "$3" in TYPE) echo ext4 ;; LABEL) echo carddeck-data ;; esac\n',
        )
        self.command("qemu", '#!/bin/sh\nprintf "%s\\n" "$@" > "$TEST_ARGS"\n')
        self.env = os.environ | {
            "PATH": f"{self.directory}:{os.environ['PATH']}",
            "QEMU": str(self.directory / "qemu"),
            "CARDDECK_IMAGE_DIR": str(self.images),
            "CARDDECK_DATA_DISK": str(self.disk),
            "TEST_LOG": str(self.log),
            "TEST_ARGS": str(self.args),
        }

    def command(self, name, contents):
        path = self.directory / name
        path.write_text(contents)
        path.chmod(0o755)

    def run_launcher(self, **env):
        return subprocess.run(
            [str(LAUNCHER)], env=self.env | env, capture_output=True, text=True
        )

    def test_creation_requires_explicit_request(self):
        result = self.run_launcher()
        self.assertNotEqual(result.returncode, 0)
        self.assertFalse(self.disk.exists())
        self.assertFalse(self.log.exists())

    def test_new_disk_is_created_once_and_existing_disk_is_not_formatted(self):
        result = self.run_launcher(CARDDECK_CREATE_DATA_DISK="1")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.disk.stat().st_size, 1024**3)
        self.assertEqual(self.log.read_text(), "format\n")
        self.assertIn(f"file={self.disk},if=ide,index=1,format=raw",
                      self.args.read_text())
        self.disk.write_bytes(b"existing data")
        result = self.run_launcher(CARDDECK_CREATE_DATA_DISK="1")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.disk.read_bytes(), b"existing data")
        self.assertEqual(self.log.read_text(), "format\n")

    def test_failed_format_does_not_create_disk(self):
        result = self.run_launcher(CARDDECK_CREATE_DATA_DISK="1", FAIL_FORMAT="1")
        self.assertNotEqual(result.returncode, 0)
        self.assertFalse(self.disk.exists())
        self.assertEqual(list(self.directory.glob("data.ext4.*")), [])

    def test_root_image_cannot_be_used_as_data_disk(self):
        root = self.images / "rootfs.ext2"
        result = self.run_launcher(CARDDECK_DATA_DISK=str(root))
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(root.read_bytes(), b"root image")
        self.assertFalse(self.log.exists())

    def test_invalid_existing_disk_is_not_modified_or_launched(self):
        self.disk.write_bytes(b"not an ext4 data disk")
        result = self.run_launcher(BAD_DISK="1")
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(self.disk.read_bytes(), b"not an ext4 data disk")
        self.assertFalse(self.args.exists())
        self.assertFalse(self.log.exists())


if __name__ == "__main__":
    unittest.main()
