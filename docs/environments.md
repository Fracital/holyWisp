# Development environments (`holywisp env`)

This document specifies the holyWisp development environment runtime declared in `include/holywisp/env.h`. It covers Linux shared-kernel sandboxes, Windows and macOS session routing through vibeOS, private IP and port allocation on `divide` and `devbox` (CT 218), capacity routing to `host-bench`, `.int.eli.gift` ingress, per-device trust, adversarial threat boundaries, and cross-host limits.

## 1. Architecture and shared-kernel environments

Each Linux environment runs processes directly on the host Linux kernel inside a hardened `bubblewrap` (`bwrap` 0.12.0) sandbox backed by a per-environment `fuse-overlayfs` mount over a single shared read-only Debian 13 (`trixie`) rootfs.

### Storage layout and overlayfs

State lives under `HOLYWISP_ENV_STATE_DIR` (default `~/.local/share/holywisp/envs`, resolved by `hw_env_state_dir`). The shared base image lives under `HOLYWISP_ENV_ROOTFS_DIR` (default `<state>/rootfs/debian13-trixie`, resolved by `hw_env_default_rootfs_dir`) and includes both `apt` and `dnf` so Debian and Fedora toolchains can be inspected or installed into the per-environment upper layer without mutating the base image.

On `devbox` (CT 218), the environment state tree sits on an ext4 filesystem backed by `/dev/loop2` so `fuse-overlayfs` has full `d_type`, xattr, and whiteout support. Each `hw_env_record` tracks four per-environment paths (up to `HW_ENV_PATH_MAX` = 512 bytes each):

| Field | Role |
| --- | --- |
| `rootfs_dir` | Shared read-only Debian 13 (`trixie`) lower layer (`lowerdir`) |
| `upper_dir` | Per-environment writable delta layer (`upperdir`) |
| `work_dir` | Per-environment overlay scratch directory (`workdir`, same filesystem as `upper_dir`) |
| `merged_dir` | Per-environment `fuse-overlayfs` mountpoint |
| `snapshots_dir` | Differential `.tar.zst` archives of `upper_dir` only |

`hw_env_overlay_build_mount_argv` constructs the `fuse-overlayfs` mount invocation with `-o lowerdir=<rootfs_dir>,upperdir=<upper_dir>,workdir=<work_dir>` targeting `<merged_dir>`. `hw_env_overlay_mount` is idempotent and returns a no-op if `merged_dir` is already mounted or `rootfs_dir` is absent.

### Differential upper-layer snapshots

Snapshots archive `upper_dir` only, never `rootfs_dir`. `hw_env_overlay_snapshot_create` invokes `tar --zstd` to write `<snapshots_dir>/<snap_name>.tar.zst` (capped at `HW_ENV_MAX_SNAPSHOT` = 128 snapshots per environment) and returns the archive path and byte size. `hw_env_overlay_snapshot_restore` unpacks a named `.tar.zst` archive back into `upper_dir`. Because the read-only Debian 13 lower layer is shared across up to `HW_ENV_MAX_RECORDS` = 128 environments, snapshots stay small (megabytes of delta rather than gigabytes of OS image).

### Bubblewrap sandbox flags and in-sandbox tooling

`hw_env_sandbox_build_argv` builds the `bwrap` command line (up to `HW_ENV_MAX_ARGV` = 128 arguments) with these mandatory flags on every Linux execution:

```text
bwrap \
  --unshare-user \
  --unshare-pid \
  --unshare-ipc \
  --unshare-uts \
  --die-with-parent \
  --new-session \
  --disable-userns \
  --cap-drop ALL
```

When `rec->isolated_net == 1`, `hw_env_sandbox_build_argv` also adds `--unshare-net`. `hw_env_sandbox_exec` launches `bwrap` with a scrubbed `envp`, enforces `timeout_ms`, captures stdout and stderr into `hw_buf`, and populates `hw_env_exec_result`.

Both `/home/dev/.local/bin/holywisp` and `/home/dev/.local/bin/holywisp-mcp` are bind-mounted read-only inside the sandbox so shells and agents inside an environment can invoke the holyWisp CLI and C11 MCP server without copying binaries into `upper_dir`.

### Designated user and device labels

Every `hw_env_record` carries `owner` (`HW_ENV_USER_MAX` = 64, default `vida`) and `device` (`HW_ENV_DEVICE_MAX` = 64, default `devbox`). Audit entries format principals as `<owner>:<device>` (for example `vida:devbox`, `vida:desktop`, `vida:phone`, `vida:laptop`, `snoot:mac`), matching `hw_hnpm_format_audit_table` in `src/npm/commands.c:212`.

## 2. Multi-OS and architecture control

`os` and `arch` are first-class fields on both `hw_env_create_req` and `hw_env_record`, matching how `holywisp ci` treats target OS and architecture as explicit scheduling keys. `hw_env_parse_os` maps the `os` string to `hw_env_os`:

| `hw_env_os` | String | Default `arch` | Backend |
| --- | --- | --- | --- |
| `HW_ENV_OS_LINUX` | `linux` | `x86_64` (`arm64` supported via cross/QEMU) | Local `bwrap` + `fuse-overlayfs` on Debian 13 rootfs |
| `HW_ENV_OS_WINDOWS` | `windows` | `x86_64` or `x86` | vibeOS HTTP session service (`/home/dev/src/vibeos`, upstream `172.16.5.217:8797`) |
| `HW_ENV_OS_MACOS` | `macos` | `arm64` or `x86_64` | vibeOS HTTP session service + macOS XNU-WASM studio on `127.0.0.1:8792` |

For `windows` and `macos` environments:

- `preset` (64 bytes) names the guest image or runtime preset (for example `winxp`, `win10`, `macos-studio`).
- `remote_session_id` (128 bytes) stores the opaque session handle returned by the vibeOS HTTP session service at `172.16.5.217:8797` (proxied externally under `/v1/` on `env.int.eli.gift`).
- macOS XNU-WASM studio assets and block streams are served from `127.0.0.1:8792` per `deploy/etc/holywisp/sites-available/macos-studio.conf` (`use roblox_blkstream`, `/macos-studio/os-bundle/`, `/macos-studio/studio-bundle/`, `/macos-studio/web/`, `/macos-studio/host/`).
- `hw_env_valid_ident` rejects any `id`, `owner`, `device`, `os`, or `arch` token outside the safe ASCII subset or containing path traversal sequences before any filesystem path or upstream request is constructed.

## 3. Private IP and address plan

### Empirical findings on `divide`

Direct allocation of extra `172.16.5.0/24` addresses inside `devbox` (CT 218) is blocked by two independent enforcement layers on the Proxmox host `divide`:

1. `table bridge divide_guests`, `chain antispoof` in `/etc/nftables.conf:161-162` drops any IPv4 or ARP frame leaving `veth218i0` whose source IP is not `172.16.5.217`.
2. Proxmox `pve-firewall` in `/etc/pve/firewall/218.fw` sets `ipfilter: 1` and `policy_in: DROP`, enforcing the same single-IP source filter on CT 218's virtual NIC.

Because both filters drop non-`172.16.5.217` packets at the bridge layer, binding secondary `172.16.5.x` aliases inside `devbox` cannot reach `edge` (172.16.5.10), `snootbox` (CT 222), or any other guest on `vmbr1` without changing host firewall policy on `divide`.

### Working loopback and port-slot plan

`hw_env_net_assign_slot` assigns each environment a deterministic integer `slot` in `[HW_ENV_SLOT_MIN..HW_ENV_SLOT_MAX]` (`2..254`):

| Resource | Formula | Range |
| --- | --- | --- |
| Private IP | `127.0.10.<slot>` | `127.0.10.2` to `127.0.10.254` |
| Per-env SSH port | `HW_ENV_SSH_PORT_0 + slot` | `22102` to `22354` |
| Per-env dev HTTP port | `HW_ENV_DEV_PORT_0 + slot` | `23102` to `23354` |

`hw_env_net_is_fleet_guest_ip` also checks any candidate IP against the reserved Proxmox guest addresses on `vmbr1` (`172.16.5.0/24`) so no future fleet-routed slot can collide with an existing container.

### SSH access (`holywisp env ssh <id>`)

`hw_env_ssh_write_config` generates a non-root per-environment `sshd_config` listening exclusively on `<private_ip>:<ssh_port>` (for example `127.0.10.12:22112`) and records its PID in `rec->ssh_pid`.

`hw_env_ssh_format_cmd` produces two forms controlled by `via_jump`:

- On `devbox` (`via_jump = 0`): direct loopback connection, `ssh -p <ssh_port> dev@127.0.10.<slot>` (plus optional `remote_cmd`).
- From `edge`, `snootbox`, or a trusted workstation (`via_jump = 1`): single-hop ProxyJump through CT 218's permitted IP, `ssh -J dev@172.16.5.217 -p <ssh_port> dev@127.0.10.<slot>`.

### Edge HTTP routing without secondary container IPs

Rather than exposing 253 ports or extra IPs on `veth218i0`, `devbox` runs a single multiplexer (`devbox_env_router`) on `172.16.5.217:8796` (or over a loopback reverse SSH tunnel to `edge`). `edge` forwards `*.env.int.eli.gift` and `env.int.eli.gift` to `172.16.5.217:8796`, which looks up `<id>` in the environment registry and proxies to `127.0.10.<slot>:<dev_port>`. Windows and macOS session API calls under `/v1/` route to `devbox_vibeos_sessions` on `172.16.5.217:8797`.

### Optional future upgrade path on `divide`

If native L2/L3 addresses on `vmbr1` are later required (for example, direct non-HTTP TCP/UDP testing between containers), `divide` can allocate `172.16.5.230` to `172.16.5.250` as a dedicated environment pool by:

1. Adding `172.16.5.230-172.16.5.250` to the `veth218i0` allowed source set in `table bridge divide_guests` `chain antispoof` (`/etc/nftables.conf:161-162`).
2. Adding an explicit `IPSET` or relaxing `ipfilter: 1` for that subnet in `/etc/pve/firewall/218.fw` while keeping `policy_in: DROP` and explicit ingress rules.
3. Passing every allocated IP through `hw_env_net_is_fleet_guest_ip` to guarantee zero overlap with live Proxmox guests.

## 4. Capacity routing

`src/env/env_capacity.c` splits workloads by `hw_env_work_kind`:

- `HW_ENV_WORK_INTERACTIVE` (shells, editors, quick probes) always runs on the local host (`devbox`) to avoid SSH round-trip latency and keep interactive TTY state local.
- `HW_ENV_WORK_COMPILE` and `HW_ENV_WORK_TEST` prefer `host-bench` first and fall back to `devbox` when `host-bench` is unavailable or congested.

### Reused CI bench probe and classifier

The capacity router reuses the exact three-way scheduler pattern from `src/mcp/hw_ci.c:3209-3240` and the probe primitives in `src/mcp/hw_ci_bench.c` (`include/holywisp/ci_bench.h`):

- `hw_ci_bench_probe(force_refresh)`: runs a cached (30 s TTL, `HW_CI_BENCH_PROBE_TTL_S`) outbound SSH probe to `host-bench` with a 5000 ms timeout (`HW_CI_BENCH_PROBE_TIMEOUT_MS`).
- `hw_ci_bench_classify`: classifies `host-bench` into `HW_BENCH_OK`, `HW_BENCH_BUSY`, or `HW_BENCH_DOWN`.
- `hw_ci_bench_should_defer(bench_state, devbox_saturated)`: returns `1` when `host-bench` is `HW_BENCH_BUSY` and `devbox` is also saturated, telling the caller to defer instead of thrashing either machine.

`hw_env_capacity_route_eval` is a pure function taking `(kind, bench, devbox_saturated)` so unit tests can exercise every branch without SSH; `hw_env_capacity_route` calls `hw_ci_bench_probe` and checks local `devbox` load before calling `hw_env_capacity_route_eval`.

### Host limits and probe thresholds

`host-bench` is the Fedora 44 desktop (`Ryzen 9 7950X`, 28 threads `1-7,9-15,17-23,25-31`, `MemoryHigh` 36 GiB, `MemoryMax` 44 GiB, no swap, `TasksMax` 8192). The CI bench user slice imposes tighter per-job gates in `include/holywisp/ci_bench.h`:

| Gate | Constant | Value |
| --- | --- | --- |
| Load1 ceiling | `HW_CI_BENCH_LOAD1_MAX` | `60.0` |
| CPU PSI avg10 ceiling | `HW_CI_BENCH_PSI_CPU_MAX` | `25.0` |
| Memory PSI avg10 ceiling | `HW_CI_BENCH_PSI_MEM_MAX` | `15.0` |
| Slice MemoryHigh | `HW_CI_BENCH_MEM_HIGH_GIB` | `12.0` GiB |
| Minimum memory headroom | `HW_CI_BENCH_MEM_MIN_HEADROOM_GIB` | `5.0` GiB |
| Minimum `/home` free disk | `HW_CI_BENCH_DISK_MIN_GIB` | `20.0` GiB |
| Max concurrent bench jobs | `HW_CI_BENCH_MAX_CONCURRENT` | `1` |
| Per-job MemoryHigh / MemoryMax | `HW_CI_BENCH_MEM_HIGH_MB` / `MAX_MB` | `4096` / `5120` MiB |

### Reported metrics

Every execution populates `hw_env_exec_result.runner_host` (`devbox`, `host-bench`, `snootbox`, or `vibeos`) and `route_reason`. Every capacity check populates `hw_env_capacity_decision` with `target_host`, `bench_state`, `bench_load1`, `bench_mem_avail_gib`, `bench_disk_free_gib`, `devbox_saturated`, `deferred`, and `reason`.

## 5. Dev servers, URLs and egress

`hw_env_net_format_urls` assigns two URLs to every environment `<id>`:

1. `int_url`: `https://<id>.env.int.eli.gift/`
   - Served by `edge` via `deploy/etc/holywisp/sites-available/env.int.eli.gift.conf`, following the private `.int.eli.gift` ACL model (`int.eli.gift.conf.j2`).
   - Restricted to private fleet CIDRs (`172.16.5.0/24`, `172.16.8.0/24`, `127.0.0.1`) with `deny all;` for public Internet clients and blocked from Wisp relay clients.
   - Proxies to `devbox_env_router` (`172.16.5.217:8796`), which dispatches `<id>` to `127.0.10.<slot>:<dev_port>`.
2. `vibeos_url`: `https://vibeos.fracit.al/env/<id>`
   - Provides the browser viewport for Windows and macOS sessions (backed by `vibeos.fracit.al` with `COOP: same-origin` and `COEP: credentialless` for WASM/SharedArrayBuffer) and links to the environment's session ID on `devbox_vibeos_sessions` (`172.16.5.217:8797`).

### Egress policy

Outbound Internet traffic from environments follows the fleet egress configuration on `divide` and `edge`: general outbound flows route through Mullvad VPN and Cloudflare WARP per the fleet routing tables, while Wisp relay egress remains `public_only` (RFC 1918 and loopback blocked) so untrusted Wisp clients can never pivot into `172.16.5.0/24`, `127.0.10.0/24`, or `*.env.int.eli.gift`.

## 6. Device trust

Authentication and authorization reuse two existing holyWisp mechanisms:

### Per-device SHA-256 Bearer tokens (`acl.conf`)

Modeled on `src/apps/npm_registry.c` and tested in `tests/test_npm_registry.c:106-116` and `390-415`, each authorized client device holds a unique Bearer token whose SHA-256 hex digest is stored in `acl.conf` (never plaintext):

```text
<sha256_hex> <user> <device> <key_id> <scope> <revoked>
```

Example entries matching the registry format:

```text
<hash> vida devbox  k1 * 0
<hash> vida desktop k2 * 0
<hash> vida phone   k3 * 0
<hash> vida laptop  k4 * 0
<hash> snoot mac    k5 fracital,@fracital/* 0
```

Setting `<revoked>` to `1` immediately rejects that device token without rotating any other device's key.

### Edge RBAC (`hw_rbac`)

Administrative edge operations (site toggles, route updates, log inspection, reloads) go through `hw_rbac` in `src/mcp/hw_ops_ops.c:921`, which executes `/usr/local/sbin/holywisp-rbac-exec` over `ssh -o BatchMode=yes -o ConnectTimeout=3` (or `HOLYWISP_RBAC_BIN` in local tests) and validates actions against a fixed allowlist.

### Principal-bound JSONL audit logs

Every environment lifecycle action (`create`, `exec`, `ssh`, `snapshot`, `restore`, `destroy`) and HTTP proxy request logs a JSONL record containing `ts`, `user` (`vida` or `snoot`), `device`, `user_device` (`<user>:<device>`), `key_id`, `env_id`, `action`, `runner_host`, and `status`. This matches the `audit.jsonl` schema verified in `tests/test_npm_registry.c:412-422` and displayed by `hw_hnpm_format_audit_table`.

## 7. Adversarial security analysis

The threat model assumes an untrusted or compromised build script, dependency post-install hook, or remote web payload executing inside a Linux environment, plus an external attacker probing `edge`.

### Threat matrix

| Threat | Mitigation | Enforcement layer |
| --- | --- | --- |
| Nested user namespace or privileged kernel attack (`CVE`s in unprivileged userns) | `bwrap --disable-userns --cap-drop ALL --unshare-user` blocks nested `CLONE_NEWUSER` and drops all Linux capabilities | Sandbox config (`src/env/env_sandbox.c`) |
| Terminal injection (`TIOCSTI` / `TIOCLINUX` keystroke stuffing into parent TTY) | `bwrap --new-session` detaches the controlling terminal into a new session (`setsid`) | Sandbox config (`src/env/env_sandbox.c`) |
| Shared Debian 13 rootfs tampering across environments | `rootfs_dir` is mounted read-only as `fuse-overlayfs` `lowerdir`; writes land exclusively in per-env `upper_dir` | Sandbox config (`src/env/env_overlay.c`) |
| Cross-environment PID inspection or IPC snooping | `--unshare-pid --unshare-ipc --unshare-uts --die-with-parent` isolates PID 1, SysV/POSIX IPC, hostname, and kills orphans on parent exit | Sandbox config (`src/env/env_sandbox.c`) |
| Network pivot from untrusted build step | Optional `isolated_net = 1` adds `--unshare-net`; scrubbed `envp` prevents leaking host tokens | Sandbox config (`src/env/env_sandbox.c`) |
| Path traversal in env ID, owner, device, OS, arch, or snapshot name | `hw_env_valid_ident` restricts tokens to safe ASCII with no `/`, `..`, or control bytes | Sandbox config (`src/env/env_registry.c`) |
| SSH key or port hijacking on loopback | Per-env non-root `sshd_config` binds only `127.0.10.<slot>:<ssh_port>`, disables root login and password auth; remote access requires `ProxyJump` authentication to `dev@172.16.5.217` | Sandbox config (`src/env/env_ssh.c`) + host SSH |
| Bearer token or secret leakage in logs or HTTP caches | `acl.conf` stores SHA-256 hashes only; `hw_ci_bench_redact_buf` / `hw_ci_bench_redact_in_place` scrub tokens to `[REDACTED]` before any log sink; edge sets `Cache-Control: no-store` | Sandbox/bench runner + edge config |
| Edge route SSRF or `Host` header spoofing | `env.int.eli.gift.conf` restricts `server_name` to `*.env.int.eli.gift env.int.eli.gift`, restricts source IPs to `172.16.5.0/24`, `172.16.8.0/24`, `127.0.0.1`, overwrites `X-HW-Env-Principal`, and proxies only to fixed upstreams `172.16.5.217:8796` and `172.16.5.217:8797` | Edge config (`env.int.eli.gift.conf`) |
| Container IP/ARP spoofing on `vmbr1` | `table bridge divide_guests` `chain antispoof` (`/etc/nftables.conf:161-162`) and `/etc/pve/firewall/218.fw` (`ipfilter: 1`, `policy_in: DROP`) drop non-`172.16.5.217` frames from `veth218i0` | `divide` host firewall |

### Control boundary summary

- **Fixed in sandbox config (local to `devbox` / `snootbox`):** `bwrap` namespace and capability flags, `--disable-userns`, `--new-session`, `--unshare-net` (when requested), read-only `rootfs_dir` + per-env `fuse-overlayfs` `upper_dir`, scrubbed `envp`, `hw_env_valid_ident`, per-env non-root `sshd_config`, and in-process secret redaction.
- **Requires edge or `divide` firewall policy:** private CIDR `allow`/`deny all` ACLs on `env.int.eli.gift.conf`, `X-HW-Env-Principal` header injection/stripping at `edge`, Wisp `public_only` egress enforcement, `divide_guests` bridge antispoof rules, Proxmox `218.fw` `ipfilter: 1`, and fleet Mullvad/WARP egress routing.

## 8. Honest limits

Antigravity runs on `devbox` (CT 218) and `snoot` runs on `snootbox` (CT 222). Although both containers run on Proxmox, the Linux kernel sharing and `fuse-overlayfs` rootfs sharing are **per container host**, not across separate Proxmox containers:

- A `bwrap` sandbox created on `devbox` (CT 218) shares CT 218's namespaces, `/dev/loop2` ext4 filesystem, `127.0.10.<slot>` loopback table, and `rootfs_dir`. It is not visible in `snootbox` (CT 222)'s process table or loopback namespace.
- A `bwrap` sandbox created on `snootbox` (CT 222) lives exclusively on CT 222.
- Cross-host pooling across `devbox`, `snootbox`, and `host-bench` is achieved through the environment HTTP API (`env.int.eli.gift`), the capacity router (`hw_env_capacity_route`), SSH `ProxyJump`, and shared offload to `host-bench` over outbound SSH, not through a cross-host shared kernel or distributed overlay filesystem.
