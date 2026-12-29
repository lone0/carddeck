# CardDeck per-card persistent environment context (bash)
# Captures all user-exported environment changes relative to card startup
# baseline and stores them encrypted via card-run (--save-env / --load-env).

if [ -n "${_CARDDECK_ENV_HOOK_LOADED:-}" ]; then
    return 0
fi
_CARDDECK_ENV_HOOK_LOADED=1

_carddeck_env_is_volatile() {
    case "$1" in
        PWD|OLDPWD|SHLVL|PPID|_|RANDOM|LINENO|SECONDS|BASHPID|EPOCHSECONDS|EPOCHREALTIME|SRANDOM|\
        DISPLAY|WAYLAND_DISPLAY|DBUS_SESSION_BUS_ADDRESS|XDG_RUNTIME_DIR|XAUTHORITY|\
        TMUX|TMUX_PANE|TMUX_PLUGIN_MANAGER_PATH|\
        CARDDECK_CARD_ID|CARDDECK_CARD_DIR|CARDDECK_STATE_DIR|CARDDECK_SOCKET|CARDDECK_CARD_RUN|CARDDECK_ENV_HOOK|\
        SSH_CONNECTION|SSH_CLIENT|SSH_TTY|SSH_AUTH_SOCK|\
        PS1|PROMPT_COMMAND|_CARDDECK_*)
            return 0
            ;;
        *)
            return 1
            ;;
    esac
}

declare -gA _CARDDECK_BASE_ENV=()
_CARDDECK_LAST_ENV_SNAP=""

_carddeck_snapshot_baseline() {
    local k
    _CARDDECK_BASE_ENV=()
    while IFS= read -r k; do
        _carddeck_env_is_volatile "$k" && continue
        _CARDDECK_BASE_ENV["$k"]="${!k}"
    done < <(compgen -e)
}

_carddeck_build_env_delta() {
    local k v out=""
    local -A cur=()
    while IFS= read -r k; do
        _carddeck_env_is_volatile "$k" && continue
        cur["$k"]=1
        v="${!k}"
        if [ -z "${_CARDDECK_BASE_ENV[$k]+x}" ] || [ "${_CARDDECK_BASE_ENV[$k]}" != "$v" ]; then
            printf -v out '%sexport %s=%q\n' "$out" "$k" "$v"
        fi
    done < <(LC_ALL=C compgen -e | LC_ALL=C sort)
    if [ "${#_CARDDECK_BASE_ENV[@]}" -gt 0 ]; then
        while IFS= read -r k; do
            [ -n "$k" ] || continue
            if [ -z "${cur[$k]+x}" ]; then
                printf -v out '%sunset %s\n' "$out" "$k"
            fi
        done < <(printf '%s\n' "${!_CARDDECK_BASE_ENV[@]}" | LC_ALL=C sort)
    fi
    printf '%s' "$out"
}

_carddeck_restore_env() {
    local helper="${CARDDECK_CARD_RUN:-card-run}"
    local restored
    if [ -r "$CARDDECK_CARD_DIR/env.enc" ]; then
        if restored=$("$helper" --load-env "$CARDDECK_CARD_ID" 2>/dev/null); then
            if [ -n "$restored" ]; then
                eval "$restored"
            fi
        fi
    fi
    _CARDDECK_LAST_ENV_SNAP="$(_carddeck_build_env_delta)"
}

_carddeck_save_env() {
    local rc=$?
    local helper="${CARDDECK_CARD_RUN:-card-run}"
    local snap
    snap="$(_carddeck_build_env_delta)"
    if [ "$snap" != "$_CARDDECK_LAST_ENV_SNAP" ]; then
        if printf '%s' "$snap" | "$helper" --save-env "$CARDDECK_CARD_ID" 2>/dev/null; then
            _CARDDECK_LAST_ENV_SNAP="$snap"
        fi
    fi
    return "$rc"
}

_carddeck_snapshot_baseline
_carddeck_restore_env

case ";${PROMPT_COMMAND:-};" in
    *";_carddeck_save_env;"*) ;;
    ";;") PROMPT_COMMAND="_carddeck_save_env" ;;
    *) PROMPT_COMMAND="_carddeck_save_env;${PROMPT_COMMAND}" ;;
esac
