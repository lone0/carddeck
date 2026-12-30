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
        DISPLAY|WAYLAND_DISPLAY|DBUS_SESSION_BUS_ADDRESS|XDG_RUNTIME_DIR|XAUTHORITY|WINDOWID|\
        TMUX|TMUX_PANE|TMUX_PLUGIN_MANAGER_PATH|\
        CARDDECK_*|\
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

_CARDDECK_RESUME_DONE=0
_CARDDECK_CMD_RUNNING=1
_CARDDECK_LAST_SIG_SEC=-1

_carddeck_notify_runner() {
    if [ -n "${CARDDECK_RUNNER_PID:-}" ] && [ "${BASH_SUBSHELL:-0}" -eq 0 ]; then
        kill -s "$1" "$CARDDECK_RUNNER_PID" 2>/dev/null || true
    fi
}

_carddeck_preexec() {
    [ "${BASH_SUBSHELL:-0}" -eq 0 ] || return 0
    case "${BASH_COMMAND:-}" in
        _carddeck_*|"$PROMPT_COMMAND") return 0 ;;
    esac
    if [ "${_CARDDECK_CMD_RUNNING:-0}" -eq 0 ] || [ "${SECONDS:-0}" -ne "${_CARDDECK_LAST_SIG_SEC:--1}" ]; then
        _CARDDECK_CMD_RUNNING=1
        _CARDDECK_LAST_SIG_SEC="${SECONDS:-0}"
        _carddeck_notify_runner USR2
    fi
}

_carddeck_handle_resume() {
    [ "$_CARDDECK_RESUME_DONE" -eq 1 ] && return 0
    _CARDDECK_RESUME_DONE=1

    local mode_file="$CARDDECK_CARD_DIR/resume-mode"
    local argv_file="$CARDDECK_CARD_DIR/resume-argv"
    local env_file="$CARDDECK_CARD_DIR/resume-env.enc"
    [ -r "$mode_file" ] && [ -r "$argv_file" ] || return 0

    local mode
    IFS= read -r mode < "$mode_file" || mode=""
    local -a resume_argv=()
    mapfile -d '' -t resume_argv < "$argv_file" || resume_argv=()
    if [ "${#resume_argv[@]}" -eq 0 ]; then
        rm -f "$mode_file" "$argv_file" "$env_file"
        return 0
    fi

    local -a resume_env=()
    local helper="${CARDDECK_CARD_RUN:-card-run}"
    if [ "$mode" = "auto" ] && [ -r "$env_file" ]; then
        mapfile -d '' -t resume_env < <("$helper" --load-resume-env "$CARDDECK_CARD_ID" 2>/dev/null) || resume_env=()
    fi
    rm -f "$mode_file" "$argv_file" "$env_file"

    local cmd_str=""
    printf -v cmd_str '%q ' "${resume_argv[@]}"
    cmd_str="${cmd_str% }"

    if [ "$mode" = "auto" ]; then
        printf '\033[36m[CardDeck: restoring %s]\033[0m\n' "$cmd_str"
        _carddeck_notify_runner USR2
        if [ "${#resume_env[@]}" -gt 0 ]; then
            env "${resume_env[@]}" "${resume_argv[@]}"
        else
            "${resume_argv[@]}"
        fi
    elif [ "$mode" = "hint" ]; then
        history -s -- "$cmd_str"
        printf '\033[33m[CardDeck: before reboot this card ran: %s]\033[0m\n' "$cmd_str"
        printf '\033[90m[CardDeck: press Up + Enter to rerun]\033[0m\n'
    fi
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
    _carddeck_handle_resume
    _carddeck_notify_runner USR1
    _CARDDECK_CMD_RUNNING=0
    return "$rc"
}

_carddeck_snapshot_baseline
_carddeck_restore_env

case ";${PROMPT_COMMAND:-};" in
    *";_carddeck_save_env;"*) ;;
    ";;") PROMPT_COMMAND="_carddeck_save_env" ;;
    *) PROMPT_COMMAND="_carddeck_save_env;${PROMPT_COMMAND}" ;;
esac

trap '_carddeck_preexec' DEBUG
