# bash completion for holywisp CLI and server binary

_holywisp_sites_in_dir() {
  local dir="$1"
  local f base
  [ -d "$dir" ] || return 0
  for f in "$dir"/*.conf; do
    [ -e "$f" ] || continue
    base="${f##*/}"
    printf '%s\n' "${base%.conf}"
  done
}

_holywisp_complete_files() {
  local cur="$1"
  if type compopt >/dev/null 2>&1; then
    compopt -o filenames 2>/dev/null || true
  fi
  COMPREPLY=($(compgen -f -- "$cur"))
}

_holywisp_complete_dirs() {
  local cur="$1"
  if type compopt >/dev/null 2>&1; then
    compopt -o filenames 2>/dev/null || true
  fi
  COMPREPLY=($(compgen -d -- "$cur"))
}

_holywisp_complete() {
  local cur prev cword
  COMPREPLY=()
  if declare -F _init_completion >/dev/null 2>&1; then
    _init_completion -n = || return 0
    cword=$COMP_CWORD
  else
    cword=$COMP_CWORD
    cur="${COMP_WORDS[cword]:-}"
    if [ "$cword" -gt 0 ]; then
      prev="${COMP_WORDS[cword - 1]:-}"
    else
      prev=""
    fi
  fi

  local top_cmds="list stats graph links urls filter audit anomalies libs test auth whoami site domain deploy-static rbac backup backups pm pm-build pm-verify pm-deploy cf pkg install ci add remove run pack publish self-update update version mcp completion help build dev preview bake enable disable vendor-update vault-invite"
  local int_services="holywisp wispbaby fracital stomp powermouse vibeos holyunb abstract vault kewl krunk kru pages fg flyinggorilla pop poppytroppy snooty snootyrecords systemya achroma splash blockshooter mcpanel mc mcnode mail2 coordinator matchmaker play dl krunker-party divide dev"
  local filter_vendors="all goguardian lightspeed securly contentkeeper linewize cisco iboss fortiguard lanschool palo blocksi blocksiai aristotlek12 senso gaggle dnsfilter symantec smoothwall sophos deledao drewcotech-horizon zscaler"
  local server_flags="-c --config -t --check-config -T -s -V --version -h --help --host --port --workers --nginx-config --site-config --site-dir --allow-tcp --allow-udp --allow-direct-ip --allow-private --allow-loopback --allow-host --block-host --allow-port --block-port --enable-v2 --enable-twisp --policy-file --flood-protection --reputation --proxy --proxy-udp --webtransport-cert-dir --webtransport-path --vlan --transparent-domain --transparent-backend"
  local test_suites="default fast so full quick core edge apps web mcp all config-edge config-infra edge-smoke libs-health anomalies"
  local test_targets="quick core edge apps web mcp all config-edge config-infra edge-smoke libs-health anomalies holywisp powermouse vibeos fracital cloaks-fracital kewl holt fg wispbaby abstractv2"

  if [ "$cword" -eq 1 ]; then
    if [[ "$cur" == -* ]]; then
      COMPREPLY=($(compgen -W "$server_flags" -- "$cur"))
    else
      COMPREPLY=($(compgen -W "$top_cmds" -- "$cur"))
    fi
    return 0
  fi

  # Common value flags across server mode and CLI subcommands.
  case "$prev" in
    -s)
      COMPREPLY=($(compgen -W "reload stop" -- "$cur"))
      return 0
      ;;
    -c|--config|-T|--nginx-config|--site-config|--policy-file)
      _holywisp_complete_files "$cur"
      return 0
      ;;
    --site-dir|--worktree|--out|--source|--home|--bin-dir|--dir|--webtransport-cert-dir)
      _holywisp_complete_dirs "$cur"
      return 0
      ;;
    --suite)
      COMPREPLY=($(compgen -W "$test_suites" -- "$cur"))
      return 0
      ;;
    --proxy-udp)
      COMPREPLY=($(compgen -W "direct refuse" -- "$cur"))
      return 0
      ;;
    --list)
      if [ "${COMP_WORDS[1]:-}" = "test" ]; then
        COMPREPLY=($(compgen -W "holywisp powermouse vibeos fracital cloaks-fracital kewl holt fg wispbaby abstractv2" -- "$cur"))
        return 0
      fi
      ;;
    --vendor)
      COMPREPLY=($(compgen -W "$filter_vendors" -- "$cur"))
      return 0
      ;;
    --format)
      COMPREPLY=($(compgen -W "json discord" -- "$cur"))
      return 0
      ;;
    --visibility)
      COMPREPLY=($(compgen -W "private public" -- "$cur"))
      return 0
      ;;
    -i|--identity|--file|--content|--bind)
      _holywisp_complete_files "$cur"
      return 0
      ;;
    --action|--user|--since|--url|--urls|--local|--watch|--window|--width|--height|--lines|--days|--filter|--repo|--branch|--parallel|--concurrency|--port|-p|--name|--email|--origin|--uses|--ttl-hours|--host|--workers|--allow-host|--block-host|--allow-port|--block-port|--proxy|--webtransport-path|--transparent-domain|--transparent-backend|--page|--page-size|--api-base|--domains|--domain|--root|--preset|--find|--replace)
      return 0
      ;;
  esac

  local sub="${COMP_WORDS[1]:-}"
  case "$sub" in
    list)
      COMPREPLY=($(compgen -W "--json --local-only --remote-only --watch --width --color --no-color" -- "$cur"))
      return 0
      ;;
    stats)
      COMPREPLY=($(compgen -W "--json --url --local --watch --width --color --no-color" -- "$cur"))
      return 0
      ;;
    graph)
      COMPREPLY=($(compgen -W "all traffic domains system --window --url --watch --width --height --color --no-color --json" -- "$cur"))
      return 0
      ;;
    links|urls)
      if [[ "$cur" == -* ]]; then
        COMPREPLY=($(compgen -W "--private --public --width --color --no-color --json" -- "$cur"))
      else
        COMPREPLY=($(compgen -W "$int_services" -- "$cur"))
      fi
      return 0
      ;;
    filter)
      if [ "$cword" -eq 2 ] && [[ "$cur" != -* ]]; then
        COMPREPLY=($(compgen -W "check bulkcheck vendors extensions" -- "$cur"))
      else
        COMPREPLY=($(compgen -W "--vendor --url --urls --page --page-size --nocache --expanded --no-ms --format --api-base --width --color --no-color --json" -- "$cur"))
      fi
      return 0
      ;;
    audit)
      COMPREPLY=($(compgen -W "--lines --action --user --days --width --color --no-color --json" -- "$cur"))
      return 0
      ;;
    anomalies)
      COMPREPLY=($(compgen -W "--since --persist --width --color --no-color --json" -- "$cur"))
      return 0
      ;;
    libs)
      COMPREPLY=($(compgen -W "--no-probe --width --color --no-color --json" -- "$cur"))
      return 0
      ;;
    test)
      if [[ "$cur" == -* ]]; then
        COMPREPLY=($(compgen -W "--list --suite --filter --worktree --accelerate --parallel --concurrency --fail-fast --json" -- "$cur"))
      else
        COMPREPLY=($(compgen -W "$test_targets" -- "$cur"))
      fi
      return 0
      ;;
    auth)
      COMPREPLY=($(compgen -W "--reset --host -i --identity --json" -- "$cur"))
      return 0
      ;;
    whoami)
      COMPREPLY=($(compgen -W "--host -i --identity --json" -- "$cur"))
      return 0
      ;;
    site)
      if [ "$cword" -eq 2 ] && [[ "$cur" != -* ]]; then
        COMPREPLY=($(compgen -W "list read create update edit rollback delete enable disable logs reload restart" -- "$cur"))
      else
        COMPREPLY=($(compgen -W "--file --content --find --replace --domains --domain --proxy --root --preset --visibility --dry-run --disable --no-reload --purge --lines --host -i --identity --json" -- "$cur"))
      fi
      return 0
      ;;
    domain)
      if [ "$cword" -eq 2 ] && [[ "$cur" != -* ]]; then
        COMPREPLY=($(compgen -W "list add remove switch verify transfer" -- "$cur"))
      else
        COMPREPLY=($(compgen -W "--host -i --identity --json" -- "$cur"))
      fi
      return 0
      ;;
    deploy-static)
      if [[ "$cur" == -* ]]; then
        COMPREPLY=($(compgen -W "--host -i --identity --json" -- "$cur"))
      elif [ "$cword" -ge 3 ]; then
        _holywisp_complete_dirs "$cur"
      fi
      return 0
      ;;
    rbac)
      if [ "$cword" -eq 2 ] && [[ "$cur" != -* ]]; then
        COMPREPLY=($(compgen -W "list grant revoke add-key remove-key" -- "$cur"))
      else
        COMPREPLY=($(compgen -W "--host -i --identity --json" -- "$cur"))
      fi
      return 0
      ;;
    backup|backups)
      if [ "$cword" -eq 2 ] && [[ "$cur" != -* ]]; then
        COMPREPLY=($(compgen -W "explore status snapshots ls find cat pull check" -- "$cur"))
      else
        COMPREPLY=($(compgen -W "--host -i --identity --port --bind --local --json" -- "$cur"))
      fi
      return 0
      ;;
    pm)
      if [ "$cword" -eq 2 ] && [[ "$cur" != -* ]]; then
        COMPREPLY=($(compgen -W "list ls info search browse build verify deploy publish prune" -- "$cur"))
      elif [[ "$cur" == -* ]]; then
        COMPREPLY=($(compgen -W "--json --dry-run --access=public --public --private --tag" -- "$cur"))
      elif [ "${COMP_WORDS[2]:-}" = "build" ] || [ "${COMP_WORDS[2]:-}" = "verify" ] || [ "${COMP_WORDS[2]:-}" = "deploy" ] || [ "${COMP_WORDS[2]:-}" = "publish" ]; then
        _holywisp_complete_dirs "$cur"
      fi
      return 0
      ;;
    pm-build|pm-verify|pm-deploy)
      if [[ "$cur" == -* ]]; then
        COMPREPLY=($(compgen -W "--dry-run" -- "$cur"))
      else
        _holywisp_complete_dirs "$cur"
      fi
      return 0
      ;;
    pkg)
      if [ "$cword" -eq 2 ] && [[ "$cur" != -* ]]; then
        COMPREPLY=($(compgen -W "browse list info search prune" -- "$cur"))
      fi
      return 0
      ;;
    cf)
      if [ "$cword" -eq 2 ] && [[ "$cur" != -* ]]; then
        COMPREPLY=($(compgen -W "status pages deploy dns cutover sync-creds" -- "$cur"))
      elif [ "${COMP_WORDS[2]:-}" = "dns" ] && [ "$cword" -eq 3 ] && [[ "$cur" != -* ]]; then
        COMPREPLY=($(compgen -W "zones list tunnels upsert" -- "$cur"))
      elif [[ "$cur" == -* ]]; then
        COMPREPLY=($(compgen -W "--project --domain --account --branch --dry-run --json --name --content --type --no-proxy --ttl --zone --edge-ip --host --config --dir" -- "$cur"))
      elif [ "${COMP_WORDS[2]:-}" = "pages" ]; then
        _holywisp_complete_dirs "$cur"
      fi
      return 0
      ;;
    publish)
      if [[ "$cur" == -* ]]; then
        COMPREPLY=($(compgen -W "--access=public --public --private --tag --dry-run" -- "$cur"))
      else
        _holywisp_complete_dirs "$cur"
      fi
      return 0
      ;;
    pack)
      if [[ "$cur" == -* ]]; then
        COMPREPLY=($(compgen -W "--out" -- "$cur"))
      else
        _holywisp_complete_dirs "$cur"
      fi
      return 0
      ;;
    install|ci|add|remove|run|self-update)
      if [[ "$cur" == -* ]]; then
        COMPREPLY=($(compgen -W "--dry-run --json --allow-scripts" -- "$cur"))
      fi
      return 0
      ;;
    update)
      COMPREPLY=($(compgen -W "--check --force --quiet --json --source --repo --branch --home --bin-dir" -- "$cur"))
      return 0
      ;;
    version)
      COMPREPLY=($(compgen -W "--json --home --bin-dir" -- "$cur"))
      return 0
      ;;
    completion)
      if [ "$cword" -eq 2 ] && [[ "$cur" != -* ]]; then
        COMPREPLY=($(compgen -W "bash install" -- "$cur"))
      elif [ "${COMP_WORDS[2]:-}" = "install" ]; then
        COMPREPLY=($(compgen -W "--dir --json" -- "$cur"))
      fi
      return 0
      ;;
    build)
      if [[ "$cur" == -* ]]; then
        COMPREPLY=($(compgen -W "--out --no-minify --no-hash" -- "$cur"))
      else
        _holywisp_complete_dirs "$cur"
      fi
      return 0
      ;;
    dev|preview)
      if [[ "$cur" == -* ]]; then
        COMPREPLY=($(compgen -W "--port -p" -- "$cur"))
      else
        _holywisp_complete_dirs "$cur"
      fi
      return 0
      ;;
    bake)
      _holywisp_complete_files "$cur"
      return 0
      ;;
    enable)
      COMPREPLY=($(compgen -W "$(_holywisp_sites_in_dir /etc/holywisp/sites-available)" -- "$cur"))
      return 0
      ;;
    disable)
      COMPREPLY=($(compgen -W "$(_holywisp_sites_in_dir /etc/holywisp/sites-enabled)" -- "$cur"))
      return 0
      ;;
    vault-invite)
      if [[ "$cur" == -* ]]; then
        COMPREPLY=($(compgen -W "--name --email --origin --uses --ttl-hours" -- "$cur"))
      else
        _holywisp_complete_dirs "$cur"
      fi
      return 0
      ;;
    vendor-update)
      if [ "$cword" -ge 3 ]; then
        _holywisp_complete_dirs "$cur"
      fi
      return 0
      ;;
    help|mcp)
      return 0
      ;;
    -*)
      COMPREPLY=($(compgen -W "$server_flags" -- "$cur"))
      return 0
      ;;
  esac

  return 0
}

complete -F _holywisp_complete holywisp
