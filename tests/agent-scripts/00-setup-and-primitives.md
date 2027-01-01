# 00 — Agent Test Setup, Safety Rules & Reusable Primitives

Read this file first before running any playbook in `tests/agent-scripts/`.
Every script in this folder is designed for an AI agent with **zero prior
knowledge of CardDeck** to execute end-to-end against a real physical target
over SSH (plus optional human-in-the-loop prompts for physical switches/audio).

---

## 1. What CardDeck Is (30-second orientation)

- **CardDeck** replaces desktop windows with fullscreen, lifecycle-managed TUI
  terminal **Cards** owned by `/usr/bin/card-launcher` (always on WM Slot `0`,
  titled `CardDeck-Launcher`).
- Each managed card runs `/usr/bin/card-run <id>` inside `xterm` (X11 /
  `ratpoison`) or `foot` (Wayland / `sway`).
- **Unmanaged Windows** are windows opened directly (outside `card-launcher`);
  they look the same in the WM but must never appear in persistent `deck`.
- **Persistent state** lives under `/var/lib/carddeck/` (`deck`, `next-id`,
  `.key`, `cards/<id>/`, `shortcuts/<hash>/`, `wpa_supplicant.conf`) and user
  definitions live under `~/.config/carddeck/cards.d/*.card`.
- **On-device CLI:** `/usr/bin/carddeck` (`info`, `cards`, `defs`, `shortcuts`,
  `wifi`, `im`, `reload`, `docs` — most support `--json`).
- **Stateless WM adapter:** `/usr/bin/carddeck-wm` (`spawn`, `focus`, `slots`,
  `wait`, `ping`, `focus-launcher`).

---

## 2. Inputs You Need Before Starting

Ask the user (or read from the run request) for:

- `TARGET_HOST`: SSH address of the real machine (e.g., `root@192.168.28.167`).
- `TARGET_AUTH`: SSH key or password (never log or commit credentials).
- `SUITE_SCOPE`: Which playbooks (`01`–`06`) to run, and whether destructive
  reboot / rootfs-replacement tests (`DATA-01`, `DATA-02`, `CARD-01`) are
  authorized on this machine.

---

## 3. Initial Target Discovery (Run Once)

Connect over SSH and collect the baseline facts:

```sh
uname -a
cat /etc/issue 2>/dev/null || true
XDG_RUNTIME_DIR=/run/user/0 carddeck info --json
```

Record from the output:
1. `STACK`: `x11` (`ratpoison` + `xterm`) or `wayland` (`sway` + `foot`).
2. `ARCH`: e.g., `mips64` (Lemote YeeLoong 8089) or `x86_64`.
3. `KERNEL`: exact `uname -r` string.
4. `WIFI_IFACE`: wireless interface from `carddeck wifi status --json` (or
   `none` on wired-only machines).

### Mandatory Environment Prefix for Remote GUI / CLI Commands

When invoking `carddeck`, `card-launcher --open`, `ratpoison`, `swaymsg`, or
X11 tools over a non-graphical SSH shell, **always** export:

- **On X11 targets:**
  ```sh
  export DISPLAY=:0.0
  export XDG_RUNTIME_DIR=/run/user/0
  export DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/0/bus
  ```
- **On Wayland targets:**
  ```sh
  export XDG_RUNTIME_DIR=/run/user/0
  export SWAYSOCK=$(ls /run/user/0/sway-ipc.*.sock 2>/dev/null | head -n 1)
  export WAYLAND_DISPLAY=$(ls /run/user/0/wayland-* 2>/dev/null | grep -v '\.lock$' | head -n 1 | xargs -r basename)
  ```

---

## 4. Safety Rules & State Backup Primitive

1. **Always back up user state before any mutating test:**
   ```sh
   BACKUP="/tmp/carddeck-test-backup-$(date +%s).tar.gz"
   tar -czf "$BACKUP" \
     /var/lib/carddeck \
     /root/.config/carddeck \
     /root/.bashrc \
     /root/.Xresources \
     /root/.local/share/fcitx5/rime 2>/dev/null || true
   ls -lh "$BACKUP"
   ```
2. **Always restore user state after destructive or fresh-boot tests:**
   ```sh
   # Stop CardDeck cleanly, restore backup, restart
   /etc/init.d/S42carddeck stop 2>/dev/null || systemctl stop carddeck 2>/dev/null || true
   rm -rf /var/lib/carddeck /root/.config/carddeck
   tar -xzf "$BACKUP" -C /
   /etc/init.d/S42carddeck start 2>/dev/null || systemctl start carddeck 2>/dev/null || true
   ```
3. **Never overwrite real user partitions or format disks.** When flashing a
   rootfs tarball (`DATA-01`/`DATA-02`), upload to ext4 `/` (not tmpfs
   `/var/tmp`), verify `sha256sum` and `gzip -t`, and exclude `./var`,
   `./etc/resolv.conf`, and machine-specific network configs.
4. **Never commit secrets** (Wi-Fi passphrases, `/var/lib/carddeck/.key`,
   `env.enc`, SSH passwords) into logs or repository files.

---

## 5. Reusable Primitives

### Primitive A — Capture a Lossless Screenshot & Inspect with Vision

Whenever a playbook says **"Capture screenshot `<name>.png` and visually verify..."**:

- **On Wayland:**
  ```sh
  grim /tmp/shot.png
  ```
  Download `/tmp/shot.png` to your local workspace (`$TMPDIR/<name>.png`) and
  open it with your image-reading / vision tool.

- **On X11 (e.g., Lemote YeeLoong 8089, zero extra X11 utilities required):**
  Compile a tiny `XGetImage` → PPM helper using the target's cross-compiler
  (or target `cc` if installed) once per session, upload it to `/tmp/xgrab`:
  ```c
  #include <stdio.h>
  #include <stdlib.h>
  #include <stdint.h>
  #include <X11/Xlib.h>
  #include <X11/Xutil.h>
  static int sh(unsigned long m){int s=0;if(!m)return 0;while((m&1UL)==0){m>>=1;s++;}return s;}
  static int bt(unsigned long m){int b=0;while(m){b+=(int)(m&1UL);m>>=1;}return b;}
  int main(void){
    Display *d=XOpenDisplay(NULL); if(!d) return 1;
    Window r=DefaultRootWindow(d); XWindowAttributes a; XGetWindowAttributes(d,r,&a);
    XImage *img=XGetImage(d,r,0,0,(unsigned)a.width,(unsigned)a.height,AllPlanes,ZPixmap);
    if(!img) return 1;
    int rs=sh(img->red_mask),rb=bt(img->red_mask),gs=sh(img->green_mask),gb=bt(img->green_mask),bs=sh(img->blue_mask),bb=bt(img->blue_mask);
    unsigned long rm=(1UL<<rb)-1,gm=(1UL<<gb)-1,bm=(1UL<<bb)-1;
    printf("P6\n%d %d\n255\n",img->width,img->height);
    unsigned char *row=malloc((size_t)img->width*3);
    for(int y=0;y<img->height;y++){
      for(int x=0;x<img->width;x++){
        unsigned long p=XGetPixel(img,x,y);
        row[x*3+0]=(unsigned char)(rm?(((p&img->red_mask)>>rs)*255/rm):0);
        row[x*3+1]=(unsigned char)(gm?(((p&img->green_mask)>>gs)*255/gm):0);
        row[x*3+2]=(unsigned char)(bm?(((p&img->blue_mask)>>bs)*255/bm):0);
      }
      fwrite(row,1,(size_t)img->width*3,stdout);
    }
    free(row); XDestroyImage(img); XCloseDisplay(d); return 0;
  }
  ```
  Capture on target (`DISPLAY=:0.0 /tmp/xgrab > /tmp/shot.ppm`), download
  `/tmp/shot.ppm`, convert P6 PPM → PNG locally with Python `zlib`/`struct`
  (or Pillow), open the PNG with your image-reading tool, and delete `/tmp/shot.ppm`
  when done.

### Primitive B — Focus / Switch Cards Programmatically

- **X11 (`ratpoison`):**
  - List windows: `DISPLAY=:0.0 ratpoison -c "windows %n %s %t"`
  - Focus Slot `N` (`0` = Launcher): `DISPLAY=:0.0 ratpoison -c "select N"`
  - Next / Prev card: `DISPLAY=:0.0 ratpoison -c "next"` / `"prev"`
  - Close active card: `DISPLAY=:0.0 ratpoison -c "delete"`
- **Wayland (`sway`):**
  - List slots: `carddeck-wm slots`
  - Focus Launcher: `carddeck-wm focus-launcher`
  - Focus card ID `N`: `carddeck-wm focus N`
  - Next / Prev / Close: `swaymsg focus next` / `swaymsg focus prev` / `swaymsg kill`

### Primitive C — Send Keys to an Active Card Terminal

- To test interactive TUI keys (`w`, `m`, `s`, `r`, `q`, `Enter`, `Esc`) in a
  running card without a human touching the keyboard:
  - Prefer `carddeck` CLI when testing card/Wi-Fi operations (`carddeck cards open`,
    `carddeck wifi ...`), OR
  - Run an isolated interactive PTY test via SSH (`ssh -tt ...`) for terminal
    rendering checks, OR
  - Use `xdotool` (X11) / `wtype` (Wayland) if installed, or `ratpoison -c "meta ..."`
    for WM bindings.

### Primitive D — Clean Teardown & Result Recording

At the end of every test case, record one structured row in your test report:

```markdown
| Case ID | Target | Kernel / Rev | Result | Evidence / Notes |
|---|---|---|---|---|
| WIFI-03 | YeeLoong 8089 | 6.18.66 / 231efb1 | PASS | bss_flush 0 -> 8s rtl8187 scan -> 8 APs on CTRL-EVENT-SCAN-RESULTS |
```

Valid statuses:
- `PASS` — All pass criteria observed directly (command output or screenshot).
- `FAIL` — Any assertion violated; include exact command output / screenshot defect.
- `BLOCKED` — Prerequisite missing (e.g., no Wi-Fi NIC on a wired-only box).
- `SKIP` — Explicitly excluded by user scope.
