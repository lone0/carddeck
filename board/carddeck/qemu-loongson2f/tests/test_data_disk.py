import os
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[4]
LAUNCHER = Path(__file__).resolve().parents[1] / "run-qemu.sh"
S00_DATA = Path(__file__).resolve().parents[1] / "overlay/etc/init.d/S00carddeck-data"
S42_CARDDECK = ROOT / "board/carddeck/x11/overlay/etc/init.d/S42carddeck"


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


class InitGatingAndSeedingTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.dir = Path(self.temp.name)
        self.bin_dir = self.dir / "bin"
        self.bin_dir.mkdir()
        self.persist = self.dir / "persist"
        self.root_src = self.dir / "root"
        self.home_src = self.dir / "home"
        self.var_lib_src = self.dir / "var_lib"
        for d in (self.root_src, self.home_src, self.var_lib_src):
            d.mkdir()
        (self.root_src / ".profile").write_text("export TEST=1\n")
        (self.home_src / "user.txt").write_text("hello\n")
        (self.var_lib_src / "state").write_text("ok\n")
        self.proc_mounts = self.dir / "proc_mounts"
        self.proc_mounts.write_text("")
        self.ready_file = self.dir / "run/carddeck-data.ready"
        self.ssd_log = self.dir / "ssd.log"
        self.xsetroot_log = self.dir / "xsetroot.log"

        self.write_cmd(
            "mount",
            '#!/bin/sh\n'
            '[ "${FAIL_MOUNT:-0}" = 1 ] && exit 1\n'
            'mp=""\n'
            'for arg in "$@"; do mp="$arg"; done\n'
            'printf "mock %s ext4 rw 0 0\\n" "$mp" >> "$CARDDECK_PROC_MOUNTS"\n',
        )
        self.write_cmd(
            "start-stop-daemon",
            '#!/bin/sh\nprintf "ssd:%s\\n" "$*" >> "$TEST_SSD_LOG"\n',
        )
        self.write_cmd(
            "xsetroot",
            '#!/bin/sh\nprintf "xsetroot:%s\\n" "$*" >> "$TEST_XSETROOT_LOG"\n',
        )

        self.env = os.environ | {
            "PATH": f"{self.bin_dir}:{os.environ['PATH']}",
            "CARDDECK_PERSIST_DIR": str(self.persist),
            "CARDDECK_DATA_READY_FILE": str(self.ready_file),
            "CARDDECK_PROC_MOUNTS": str(self.proc_mounts),
            "CARDDECK_ROOT_DIR": str(self.root_src),
            "CARDDECK_HOME_DIR": str(self.home_src),
            "CARDDECK_VAR_LIB_DIR": str(self.var_lib_src),
            "CARDDECK_SKILL_SRC": str(self.dir / "no-skill"),
            "CARDDECK_MOUNT_RETRIES": "2",
            "CARDDECK_MOUNT_SLEEP": "0",
            "CARDDECK_DATA_INIT": str(S00_DATA),
            "TEST_SSD_LOG": str(self.ssd_log),
            "TEST_XSETROOT_LOG": str(self.xsetroot_log),
        }

    def write_cmd(self, name, contents):
        path = self.bin_dir / name
        path.write_text(contents)
        path.chmod(0o755)

    def test_mount_failure_blocks_ready_marker_and_s42carddeck(self):
        res = subprocess.run(
            ["/bin/sh", str(S00_DATA), "start"],
            env=self.env | {"FAIL_MOUNT": "1"},
            capture_output=True, text=True,
        )
        self.assertNotEqual(res.returncode, 0)
        self.assertFalse(self.ready_file.exists())

        s42 = subprocess.run(
            ["/bin/sh", str(S42_CARDDECK), "start"],
            env=self.env,
            capture_output=True, text=True,
        )
        self.assertNotEqual(s42.returncode, 0)
        self.assertIn("FAIL", s42.stdout)
        self.assertFalse(self.ssd_log.exists())
        if Path("/tmp/.X11-unix/X0").is_socket():
            self.assertEqual(
                self.xsetroot_log.read_text(), "xsetroot:-solid #5c1111\n"
            )
        else:
            self.assertFalse(self.xsetroot_log.exists())

    def test_partial_seed_copy_failure_does_not_mark_initialized_and_retries(self):
        cp_count = self.dir / "cp.count"
        self.write_cmd(
            "cp",
            '#!/bin/sh\n'
            'n=$(cat "$TEST_CP_COUNT" 2>/dev/null || echo 0)\n'
            'n=$((n + 1))\n'
            'printf "%s" "$n" > "$TEST_CP_COUNT"\n'
            'if [ "$n" -eq 2 ]; then exit 1; fi\n'
            'exec /bin/cp "$@"\n',
        )
        res = subprocess.run(
            ["/bin/sh", str(S00_DATA), "start"],
            env=self.env | {"TEST_CP_COUNT": str(cp_count)},
            capture_output=True, text=True,
        )
        self.assertNotEqual(res.returncode, 0)
        self.assertFalse((self.persist / ".carddeck-initialized").exists())
        self.assertFalse(self.ready_file.exists())
        self.assertNotIn(str(self.root_src), self.proc_mounts.read_text())

        # Remove wrapper cp so retry uses real cp and completes seeding cleanly
        (self.bin_dir / "cp").unlink()
        res2 = subprocess.run(
            ["/bin/sh", str(S00_DATA), "start"],
            env=self.env,
            capture_output=True, text=True,
        )
        self.assertEqual(res2.returncode, 0, res2.stdout + res2.stderr)
        self.assertTrue((self.persist / ".carddeck-initialized").is_file())
        self.assertTrue(self.ready_file.is_file())
        self.assertTrue((self.persist / "home/user.txt").is_file())
        self.assertTrue((self.persist / "var-lib/state").is_file())
        mounts = self.proc_mounts.read_text()
        self.assertIn(str(self.root_src), mounts)
        self.assertIn(str(self.home_src), mounts)
        self.assertIn(str(self.var_lib_src), mounts)


if __name__ == "__main__":
    unittest.main()
