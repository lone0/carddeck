if [ -z "$WAYLAND_DISPLAY" ] && [ "$(tty 2>/dev/null)" = "/dev/tty1" ]; then
    export XDG_SESSION_TYPE=wayland
    export XDG_RUNTIME_DIR=/run/user/0
    export WLR_RENDERER_ALLOW_SOFTWARE=1
    mkdir -p "$XDG_RUNTIME_DIR"
    chmod 0700 "$XDG_RUNTIME_DIR"
    exec sway --unsupported-gpu 2>&1 | tee /tmp/sway.log >/dev/ttyS0
fi
