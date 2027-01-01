---
name: carddeck
description: >
  End-user customization and runtime operation of a CardDeck Linux system.
  Use when customizing the shell prompt, shell aliases/exports, persistent
  cards, Card Definitions, WiFi profiles or RF monitoring, terminal
  appearance/fonts, window manager hotkeys, or Fcitx 5 + Rime Chinese input on
  a running CardDeck machine.
---

# CardDeck System Skill

CardDeck is a text-first Linux interface made of fullscreen terminal cards.
Start by running `carddeck info` (or `carddeck info --json`) to inspect this
machine's display stack (`wayland` or `x11`), default shell, active cards,
input method, and editable user config paths.

## Core Definitions

- **Card:** A TUI application inside a fullscreen terminal launched and
  lifecycle-managed by `card-launcher` (persisted in order with live `cwd` and
  encrypted environment variables across reboots).
- **Window:** Any window started directly from CLI or by an agent/third-party
  app. It looks the same in the WM, but its lifecycle is not managed by
  `card-launcher`.

## Safe Editing Rules

- **Read-only system defaults:** Treat `/usr/share/carddeck/` and `/etc/` as
  system defaults (reading is safe; avoid editing them directly unless the user
  explicitly asks for a system-wide change).
- **Safe user override locations:**
  - User/agent Card Definitions: `~/.config/carddeck/cards.d/*.card` (or
    `carddeck defs define ...`). Auto-learned (and pre-learned) shortcuts live
    in `/var/lib/carddeck/shortcuts/` and fade out after 30 idle days.
  - Shell prompt, aliases, functions, global exports: `~/.bashrc` (sourced
    automatically on login shells via `/etc/profile.d/90-user-bashrc.sh`).
  - Terminal & WM overrides: see [`display.md`](display.md) and `carddeck info`.
  - WiFi profiles: manage via `carddeck wifi ...` or `[w] WiFi` on
    `CardDeck-Launcher` (stored in `/var/lib/carddeck/wpa_supplicant.conf`,
    mode `0600`; see [`wifi.md`](wifi.md)).
  - Rime user dictionary & overrides: `~/.local/share/fcitx5/rime/`.
- Back up a config file before editing it, and verify the live result after
  applying changes.

## Topic Guides

Read the relevant guide next to this file before making changes:

- [`cards.md`](cards.md) — persistent cards, `card-launcher`, `card-run`, state layout, per-card encrypted env
- [`wifi.md`](wifi.md) — inline WiFi profile widget, `carddeck-wifi` RF monitor card, `carddeck wifi` CLI
- [`shell.md`](shell.md) — default shell, customizing `PS1` without breaking persistent env, aliases & exports
- [`display.md`](display.md) — this machine's display stack, terminal config, WM hotkeys, fonts, and Fcitx 5 + Rime

## Quick Command Reference

| Request | Action |
|---|---|
| Inspect this machine | `carddeck info` or `carddeck info --json` |
| List open persisted cards | `carddeck cards list` |
| Open a new managed card | `carddeck cards open --title MyCard -- <cmd>` |
| List / define launcher cards | `carddeck defs list --json` / `carddeck defs define <id> --name <n> -- <cmd>` |
| Inspect / promote learned TUIs | `carddeck shortcuts list --json` / `carddeck shortcuts promote <id>` |
| Inspect / configure WiFi | `carddeck wifi status --json` / `carddeck wifi connect <ssid> [psk]` / `carddeck wifi monitor` |
| Customize shell prompt | Set `PS1` in `~/.bashrc` (see [`shell.md`](shell.md)) |
| Check / toggle Chinese IME | `carddeck im status` / `carddeck im toggle` |
| Reload terminal or fonts | `carddeck reload terminal` / `carddeck reload fonts` |
