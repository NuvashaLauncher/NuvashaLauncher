# bash completion for nuvashalauncher
# The shell still quotes COMP_WORDS. Decode quoting without evaluating input.
_nuvashalauncher_dequote()
{
    local input=$1 quote= char i
    REPLY=
    for ((i=0; i<${#input}; i++)); do
        char=${input:i:1}
        if [[ $char == "$quote" ]]; then
            quote=
        elif [[ -z $quote && ( $char == "'" || $char == '"' ) ]]; then
            quote=$char
        elif [[ $char == \\ && $quote != "'" && $((i+1)) -lt ${#input} ]]; then
            if [[ -z $quote || ${input:i+1:1} == [\\'"'$\`] ]]; then
                REPLY+=${input:i+1:1}
                ((i+=1))
            else
                REPLY+=$char
            fi
        else
            REPLY+=$char
        fi
    done
}

_nuvashalauncher()
{
    local cur prev option prefix= candidate launch= loader= minecraft= index word value
    local -a words candidates=() files=()
    local command_name positional_only=false REPLY
    COMPREPLY=()
    words=("${COMP_WORDS[@]}")
    index=$COMP_CWORD
    cur=${words[index]}
    prev=${words[index-1]}
    command_name=${words[0]}

    # Use the reconstructed word when bash-completion is available. Bash
    # normally splits both --flag=value and server addresses at punctuation.
    if declare -F _comp_get_words >/dev/null; then
        _comp_get_words -n '=:' -c cur -p prev -w words -i index
    elif declare -F _get_comp_words_by_ref >/dev/null; then
        _get_comp_words_by_ref -n '=:' -c cur -p prev -w words -i index
    elif [[ $prev == : && $index -ge 2 ]]; then
        cur="${words[index-2]}:$cur"
        index=$((index - 2))
        prev=${words[index-1]}
    elif [[ $cur == : && $index -ge 1 ]]; then
        cur="$prev:"
        index=$((index - 1))
        prev=${words[index-1]}
    fi

    option=$prev
    if [[ $cur == --*=* ]]; then
        option=${cur%%=*}
        prefix="$option="
        cur=${cur#*=}
    elif [[ $prev == = && $index -ge 2 ]]; then
        option=${words[index-2]}
    elif [[ $cur == = && $prev == --* ]]; then
        cur=
    fi

    _nuvashalauncher_dequote "$cur"
    cur=$REPLY

    # World and server values use the selected instance. Loader version
    # candidates use the Minecraft version and loader chosen so far.
    local i end=$index
    [[ $prev == = ]] && end=$((index - 2))
    for ((i=1; i<end; i++)); do
        word=${words[i]}
        if [[ $word == -- ]]; then
            positional_only=true
            break
        fi
        case $word in
            -l|--launch|--create-shortcut|--loader|--mc-version)
                value=${words[i+1]-}
                if [[ $value == = ]]; then
                    value=${words[i+2]-}
                    ((i+=1))
                fi
                ((i+=1))
                ;;
            --launch=*|--create-shortcut=*|--loader=*|--mc-version=*)
                value=${word#*=}
                word=${word%%=*}
                ;;
            -l?*)
                value=${word:2}
                word=-l
                ;;
            *) continue ;;
        esac
        _nuvashalauncher_dequote "$value"
        case $word in
            -l|--launch|--create-shortcut) launch=$REPLY ;;
            --loader) loader=$REPLY ;;
            --mc-version) minecraft=$REPLY ;;
        esac
    done

    if $positional_only; then
        option=--import
        cur=$prefix$cur
        prefix=
    fi

    case $option in
        -l|--launch|--list-worlds|--list-servers|--remove-instance|--duplicate-instance|--create-shortcut|--export-instance|--mc-version|--loader-version)
            if [[ $option == --mc-version ]]; then
                mapfile -d '' -t candidates < <("$command_name" --completion-catalog=minecraft 2>/dev/null)
            elif [[ $option == --loader-version && -n $loader && -n $minecraft ]]; then
                mapfile -d '' -t candidates < <(
                    "$command_name" "--completion-catalog=loader:$loader:$minecraft" 2>/dev/null
                )
            fi
            local id name version instance_loader loader_version
            while IFS= read -r -d '' id && IFS= read -r -d '' name &&
                  IFS= read -r -d '' version && IFS= read -r -d '' instance_loader &&
                  IFS= read -r -d '' loader_version; do
                case $option in
                    --mc-version) candidates+=("$version") ;;
                    --loader-version)
                        if [[ ( -z $loader || $loader == "$instance_loader" ) &&
                              ( -z $minecraft || $minecraft == "$version" ) ]]; then
                            candidates+=("$loader_version")
                        fi
                        ;;
                    *) candidates+=("$name" "$id") ;;
                esac
            done < <("$command_name" --list-instances --completion-values 2>/dev/null)
            ;;
        -a|--account|--switch-account|--remove-account)
            mapfile -d '' -t candidates < <("$command_name" --list-accounts --completion-values 2>/dev/null)
            ;;
        --world|-s|--server)
            [[ -n $launch ]] || return 0
            local list=--list-servers
            [[ $option == --world ]] && list=--list-worlds
            mapfile -d '' -t candidates < <("$command_name" "$list=$launch" --completion-values 2>/dev/null)
            ;;
        --loader)
            candidates=(vanilla fabric forge neoforge quilt custom)
            ;;
        --format)
            candidates=(mrpack zip)
            ;;
        --download-java)
            mapfile -d '' -t candidates < <("$command_name" --completion-catalog=java 2>/dev/null)
            if ((${#candidates[@]} == 0)); then
                candidates=(8 11 17 21 25)
            fi
            ;;
        --ram|--min-ram|--jvm-args|--username|--name|--add-offline-account|--create-instance)
            return 0
            ;;
        -i|--import|-o|--output)
            ;;
        *)
            if [[ $cur == -* && $positional_only == false ]]; then
                mapfile -t candidates < <(compgen -W '
                    -h -? --help -v --version -i --import -l --launch -a --account --offline --username -s --server --world --ram --min-ram --jvm-args -q --quiet
                    --list-instances --list-accounts --list-worlds --list-servers --list-java
                    --download-java -j --json --sign-in --switch-account --remove-account
                    --add-offline-account --create-instance --duplicate-instance --create-shortcut
                    --name --mc-version --loader
                    --loader-version --remove-instance --keep-files --confirm-delete --export-instance
                    --format -o --output --clear-cache' -- "$cur")
            elif [[ -z $prefix ]]; then
                option=--import
            fi
            ;;
    esac

    case $option in
        -i|--import|-o|--output)
            compopt -o filenames 2>/dev/null || :
            # Expand paths as array entries so spaces and quoting survive.
            local restore_nullglob=false file_prefix=$cur
            if [[ $cur == '~/'* && -n ${HOME-} ]]; then
                file_prefix=$HOME/${cur:2}
            fi
            if ! shopt -q nullglob; then
                shopt -s nullglob
                restore_nullglob=true
            fi
            files=("$file_prefix"*)
            if $restore_nullglob; then
                shopt -u nullglob
            fi
            for candidate in "${files[@]}"; do
                if [[ -d $candidate || $option == -o || $option == --output || $candidate == *.mrpack || $candidate == *.zip ]]; then
                    if [[ $file_prefix != "$cur" ]]; then
                        candidate="~/${candidate#"$HOME/"}"
                    fi
                    candidates+=("$candidate")
                fi
            done
            ;;
    esac

    local -A seen=()
    for candidate in "${candidates[@]}"; do
        if [[ -n $candidate && $candidate == "$cur"* && ! ${seen["$candidate"]+set} ]]; then
            seen["$candidate"]=1
            COMPREPLY+=("$prefix$candidate")
        fi
    done

    if [[ -n $prefix && $COMP_WORDBREAKS == *=* && ${COMP_WORDS[COMP_CWORD]} != --*=* ]]; then
        COMPREPLY=("${COMPREPLY[@]#"$prefix"}")
    fi
    if [[ $COMP_WORDBREAKS == *:* && $cur == *:* ]]; then
        local colon_prefix=${cur%"${cur##*:}"}
        COMPREPLY=("${COMPREPLY[@]#"$colon_prefix"}")
    fi
}

if (( BASH_VERSINFO[0] > 5 || (BASH_VERSINFO[0] == 5 && BASH_VERSINFO[1] >= 3) )); then
    complete -o fullquote -F _nuvashalauncher nuvashalauncher io.github.nuvashalauncher.nuvashalauncher
else
    complete -F _nuvashalauncher nuvashalauncher io.github.nuvashalauncher.nuvashalauncher
fi
