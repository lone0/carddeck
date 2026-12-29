# CardDeck vivid interactive shell prompt (works in both bash and BusyBox sh)
case "$-" in
    *i*)
        if [ -n "${BASH_VERSION:-}" ]; then
            PS1='\[\033[1;36m\]\u@\h\[\033[0m\] \[\033[1;33m\]\w\[\033[0m\]\[\033[1;31m\]$(_r=$?; [ $_r -ne 0 ] && printf " [%d]" "$_r")\[\033[0m\] \[\033[1;32m\]\$\[\033[0m\] '
        else
            PS1='\033[1;36m\u@\h\033[0m \033[1;33m\w\033[0m \033[1;32m\$ \033[0m'
        fi
        export PS1
        ;;
esac
