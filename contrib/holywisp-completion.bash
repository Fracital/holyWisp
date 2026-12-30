# holywisp bash completion (native C11)
_holywisp_complete() {
  local cur prev cmds
  cur="${COMP_WORDS[COMP_CWORD]}"
  prev="${COMP_WORDS[COMP_CWORD-1]}"
  cmds="top live list stats pm cold version urls links whoami enable disable build dev preview bake completion vendor-update vault-invite env ci mcp audit edge-audit edge-update anomalies libs test cf domain filter graph rbac site update self-update add remove auth backup backups deploy-static install pack pkg pm-build pm-deploy pm-verify publish run doctor setup mdn node-docs roblox roblox-fetch roblox-seed -c -T -t -s --help --version"
  if [[ ${COMP_CWORD} -eq 1 ]]; then
    COMPREPLY=( $(compgen -W "${cmds}" -- "${cur}") )
    return 0
  fi
  case "${COMP_WORDS[1]}" in
    top|live)
      COMPREPLY=( $(compgen -W "--once --json --interval --limit --sort --all-nics --ascii --help" -- "${cur}") ) ;;
    ci)
      COMPREPLY=( $(compgen -W "serve status repos targets runs latest watch logs trigger hooks" -- "${cur}") ) ;;
    cf)
      COMPREPLY=( $(compgen -W "status dns pages deploy cutover sync-creds" -- "${cur}") ) ;;
    pm)
      COMPREPLY=( $(compgen -W "install add remove audit test build deploy verify publish run pack ls list info search browse sync whoami login logout" -- "${cur}") ) ;;
    backup|backups|cold)
      COMPREPLY=( $(compgen -W "status list ls snapshots pull verify restore --json" -- "${cur}") ) ;;
    env)
      if [[ ${COMP_CWORD} -eq 2 ]]; then
        COMPREPLY=( $(compgen -W "profiles up enter create list exec ssh url destroy snapshot export import capacity" -- "${cur}") )
      else
        COMPREPLY=( $(compgen -f -- "${cur}") )
      fi ;;
    list)
      COMPREPLY=( $(compgen -W "--json --local-only --remote-only --watch --width --color --no-color" -- "${cur}") ) ;;
    stats)
      COMPREPLY=( $(compgen -W "--json --url --local --watch --width --color --no-color" -- "${cur}") ) ;;
    test)
      COMPREPLY=( $(compgen -W "quick core edge apps web mcp all --accelerate --json" -- "${cur}") ) ;;
    filter)
      COMPREPLY=( $(compgen -W "check bulkcheck vendors --json" -- "${cur}") ) ;;
    domain|site|rbac)
      COMPREPLY=( $(compgen -W "list add remove status enable disable reload --json" -- "${cur}") ) ;;
    completion)
      COMPREPLY=( $(compgen -W "bash zsh fish install" -- "${cur}") ) ;;
    audit|edge-audit|anomalies|libs|urls|links|whoami|version|graph)
      COMPREPLY=( $(compgen -W "--json --color --no-color --help" -- "${cur}") ) ;;
    *)
      COMPREPLY=( $(compgen -f -- "${cur}") ) ;;
  esac
}
complete -F _holywisp_complete holywisp
