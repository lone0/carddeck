# CardDeck per-card persistent environment hook (POSIX sh safe loader)
case "$-" in
    *i*)
        if [ -n "${BASH_VERSION:-}" ] && [ -n "${CARDDECK_CARD_ID:-}" ] && [ -n "${CARDDECK_CARD_DIR:-}" ]; then
            _carddeck_env_hook="${CARDDECK_ENV_HOOK:-/usr/share/carddeck/card-env.bash}"
            if [ -r "$_carddeck_env_hook" ]; then
                . "$_carddeck_env_hook"
            fi
            unset _carddeck_env_hook
        fi
        ;;
esac
