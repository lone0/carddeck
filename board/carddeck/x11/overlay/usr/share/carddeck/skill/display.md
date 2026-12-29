# Display Stack, Fonts & Input Method (X11)

- **Display Server & WM:** Modular X.Org + `ratpoison` (`/etc/ratpoisonrc`
  default; started by `/etc/init.d/S42carddeck`). Restart session with
  `/etc/init.d/S42carddeck restart` (warns user first; managed cards are
  preserved and restored).
- **Terminal:** `xterm` (`/etc/X11/Xresources` default; user overrides in
  `~/.Xresources`, merged automatically by `S42carddeck` and `carddeck reload terminal`).
  New `xterm` cards pick up updated Xresources immediately.
- **Fonts:** 16 px native bitmap **Terminus** (`XTerm*faceName: Terminus:pixelsize=16`),
  **GNU Unifont** (`faceNameDoublesize: Unifont:pixelsize=16`, `scaleHeight: 1.15`
  so 14 px-ascent CJK glyphs never clip, plus scalable `unifont.otf` for Fcitx 5
  Pango popups), and **Noto Sans Mono** for `ratpoison` OSD. Run
  `carddeck reload fonts` after adding fonts.
- **Clipboard:** Upstream `xclip` (`Ctrl+Shift+C`/`V` in `xterm`; `tmux` hooks
  in `/etc/tmux-backend.conf`).
- **Chinese Input (Fcitx 5 + Rime):** Started by `S42carddeck` alongside session
  `dbus-daemon` (`DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/0/bus`) with XIM
  (`XMODIFIERS=@im=fcitx`). Toggle with `Ctrl+Space` or `carddeck im toggle`.
  User Rime data lives in `~/.local/share/fcitx5/rime/`.
- **Agent Browser:** `edbrowse` + `quickjs-ng` (CLI JS/DOM browser, `/root/.ebrc`).
