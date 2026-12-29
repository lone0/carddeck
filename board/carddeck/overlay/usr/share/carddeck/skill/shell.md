# Shell, Prompt & Per-Card Environment

## Shells & Startup Order

Check `carddeck info` for the default shell (`/bin/bash` on X11 targets;
`/bin/sh` BusyBox ash on minimal Wayland images). Interactive login shells
source `/etc/profile`, which runs `/etc/profile.d/*.sh` in order:

1. `00-locale.sh` — `en_US.UTF-8`
2. `10-prompt.sh` — default vivid prompt (`user@host cwd [exit] #`)
3. `20-card-env.sh` — loads `/usr/share/carddeck/card-env.bash` inside managed
   `bash` cards (restores encrypted per-card env and hooks `PROMPT_COMMAND`)
4. `90-user-bashrc.sh` — sources `~/.bashrc` (safe user customization file)

## Customizing the Prompt (`PS1`)

Put `PS1=...` in `~/.bashrc`. Because `10-prompt.sh` sets `PS1` once at login
and never rewrites it in `PROMPT_COMMAND`, setting `PS1` in `~/.bashrc`
overrides it cleanly and survives upgrades.

**Important:** If you add a custom `PROMPT_COMMAND` in `~/.bashrc`, **append**
to it rather than replacing it so `_carddeck_save_env` keeps saving per-card
environment variables:

```bash
PROMPT_COMMAND="${PROMPT_COMMAND:+${PROMPT_COMMAND};}my_prompt_hook"
```

## Per-Card Persistent Environment

Inside any managed `bash` card (`CARDDECK_CARD_ID` and `CARDDECK_CARD_DIR` are
set by `card-run`), every exported variable you add or modify is encrypted with
ChaCha20 + HMAC-SHA256 (`card-run --save-env`) into `cards/<id>/env.enc`
(`0600`) and restored automatically after reboot (`card-run --load-env`).
Volatile session variables (`PWD`, `DISPLAY`, `WAYLAND_DISPLAY`,
`DBUS_SESSION_BUS_ADDRESS`, `XDG_RUNTIME_DIR`, `SHLVL`, `CARDDECK_*`) stay
fresh across reboots. Put machine-wide exports/aliases in `~/.bashrc`.
