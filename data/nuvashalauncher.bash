# bash completion for nuvashalauncher
_nuvashalauncher()
{
    local cur prev cmd
    COMPREPLY=()
    cur="${COMP_WORDS[COMP_CWORD]}"
    prev="${COMP_WORDS[COMP_CWORD-1]}"
    cmd="${COMP_WORDS[0]}"

    case "$prev" in
        -l|--launch|--list-worlds|--list-servers|--remove-instance|--export-instance)
            local instances
            instances="$("$cmd" --list-instances 2>/dev/null | awk 'NR > 1 { print $1 }')"
            COMPREPLY=( $(compgen -W "$instances" -- "$cur") )
            return 0
            ;;
        --account|--switch-account|--remove-account)
            local accounts
            accounts="$("$cmd" --list-accounts 2>/dev/null | awk 'NR > 1 { print $2 }')"
            COMPREPLY=( $(compgen -W "$accounts" -- "$cur") )
            return 0
            ;;
        --loader)
            COMPREPLY=( $(compgen -W "vanilla fabric forge neoforge quilt" -- "$cur") )
            return 0
            ;;
        --download-java)
            COMPREPLY=( $(compgen -W "8 11 17 21 25" -- "$cur") )
            return 0
            ;;
        -i|--import)
            compopt -o filenames 2>/dev/null
            COMPREPLY=( $(compgen -f -X '!*.mrpack' -- "$cur") $(compgen -d -- "$cur") )
            return 0
            ;;
        -o|--output)
            compopt -o filenames 2>/dev/null
            COMPREPLY=( $(compgen -f -- "$cur") )
            return 0
            ;;
        -s|--server|--world|--add-offline-account|--create-instance|--mc-version|--loader-version)
            return 0
            ;;
    esac

    if [[ "$cur" == -* ]]; then
        COMPREPLY=( $(compgen -W \
            "-h --help -v --version -i --import -l --launch -a --account -s --server --world --ram --jvm-args -q --quiet \
             --list-instances --list-accounts --list-worlds --list-servers --list-java \
             --download-java -j --json --sign-in --switch-account --remove-account \
             --add-offline-account --create-instance --mc-version --loader \
             --loader-version --remove-instance --keep-files --export-instance \
             --output --clear-cache" \
            -- "$cur") )
        return 0
    fi

    compopt -o filenames 2>/dev/null
    COMPREPLY=( $(compgen -f -X '!*.mrpack' -- "$cur") $(compgen -d -- "$cur") )
}
complete -F _nuvashalauncher nuvashalauncher
complete -F _nuvashalauncher com.github.NuvashaLauncher.NuvashaLauncher
