if [ -z "$WAYLAND_DISPLAY" ] && [ "$(tty 2>/dev/null)" = "/dev/tty1" ]; then
    export XDG_SESSION_TYPE=wayland
    export XDG_RUNTIME_DIR=/run/user/0
    export WLR_RENDERER_ALLOW_SOFTWARE=1
    export XMODIFIERS=@im=fcitx
    if [ -z "${XCOMPOSEFILE:-}" ] && [ -r /usr/share/X11/locale/en_US.UTF-8/Compose ]; then
        export XCOMPOSEFILE=/usr/share/X11/locale/en_US.UTF-8/Compose
    fi
    mkdir -p "$XDG_RUNTIME_DIR"
    chmod 0700 "$XDG_RUNTIME_DIR"
    exec dbus-run-session -- sway --unsupported-gpu 2>&1 | tee /tmp/sway.log >/dev/ttyS0
fi
