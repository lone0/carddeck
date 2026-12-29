# Display Stack, Fonts & Input Method (Wayland)

- **Compositor / WM:** Sway (`/etc/sway/config` default; user overrides in
  `~/.config/sway/local.conf`, included automatically at the end of
  `/etc/sway/config`). Reload with `swaymsg reload`.
- **Terminal:** Foot (`/etc/xdg/foot/foot.ini` default; user override in
  `~/.config/foot/foot.ini`, applied to newly opened cards).
- **Fonts:** 16 px bitmap **Terminus** primary, **Noto Sans Mono** fallback and
  `swaybar` OSD, **GNU Unifont** (`unifont.pcf.gz` + scalable `unifont.otf`) for
  CJK/BMP. Shared Fontconfig rules live in `/etc/fonts/conf.d/75-carddeck-bitmaps.conf`
  and `76-carddeck-fallback.conf`. Run `carddeck reload fonts` after adding fonts.
- **Chinese Input (Fcitx 5 + Rime):** Started by Sway under `dbus-run-session`,
  configured via `/etc/xdg/fcitx5/profile` (`keyboard-us` + `rime`
  `pinyin_simp`). Press `Ctrl+Space` to toggle, `Shift` for Chinese/ASCII mode.
  User dictionary & customizations live in `~/.local/share/fcitx5/rime/`.
- **Agent Browser:** `Cog` + `WPE WebKit` (launches as an unmanaged window).
