# Source user ~/.bashrc on interactive bash login shells (safe override point)
case "$-" in
    *i*)
        if [ -n "${BASH_VERSION:-}" ] && [ -r "${HOME:-/root}/.bashrc" ]; then
            . "${HOME:-/root}/.bashrc"
        fi
        ;;
esac
