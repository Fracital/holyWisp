# `holywisp cold` — Unprivileged USB LUKS Cold-Copy Backup CLI

`holywisp cold` tracks a removable 2TB USB LUKS cold-storage drive by partition UUID, pulls
backups from Google Drive (`rclone`) or SSH hosts (`divide`, `wisp.baby`), verifies SHA-256
checksums on the written destination files, and maintains a mirrored `COLD` ledger that
survives unplugging the drive.

Zero `sudo` is required: volume detection uses `/dev/disk/by-uuid/`, `/sys/block/`,
`/proc/mounts`, and `lsblk`, while unlock/mount/eject emit exact non-root `udisksctl` commands.

## Default Volume

| Field | Default |
|---|---|
| Partition UUID | `8b1c5a3b-ee5e-4786-9137-718592d59993` |
| Model | `CT2000P3PSSD8` (2TB USB NVMe/SSD, `crypto_LUKS`) |
| Slot | `usb-luks-2tb` |

Override defaults via `~/.config/holywisp/cold.json` or CLI flags (`--uuid`, `--slot`, `--mount`).

```json
{
  "uuid": "8b1c5a3b-ee5e-4786-9137-718592d59993",
  "slot": "usb-luks-2tb",
  "label": "cold-2tb",
  "model": "CT2000P3PSSD8",
  "default_source": "gdrive",
  "default_remote": "gdrive:divide-backups"
}
```

## Dual Atomic Ledgers

- **Offline host truth:** `~/.local/state/holywisp/cold-ledger.json` (available even while `DISCONNECTED`).
- **Drive mirror:** `<mount>/.holywisp-cold/ledger.json`.

Every write uses temp-file + `fsync(2)` + `rename(2)` + parent-dir `fsync(2)` so an unplanned
USB yank never truncates or corrupts ledger JSON. When the drive is mounted, both ledgers are
reconciled automatically.

## Subcommands

### `holywisp cold status`
Shows a colored dashboard with:
- Status pill: `CONNECTED`, `CONNECTED (LOCKED)`, or `DISCONNECTED`
- Volume UUID, model/slot, block/mapper device, mount point, and filesystem
- Capacity bar (when mounted)
- `COLD` snapshot/pack count, total size, and last pull age
- Exact next-step hint (including non-root `udisksctl unlock` / `udisksctl mount` when locked)

### `holywisp cold pull`
```sh
holywisp cold pull --source gdrive --remote gdrive:divide-backups
holywisp cold pull --source gdrive --remote gdrive:holywisp-roblox-archive --label roblox
holywisp cold pull --source divide --remote /var/backups/divide/
holywisp cold pull --source wisp.baby --remote /var/backups/wisp.baby/ --dry-run
```
Pulls via `rclone copy` (or `--sync` for `rclone sync`) or `rsync -e "ssh -o BatchMode=yes"`,
hashes every written file on the destination mount with in-tree SHA-256 (`hw_sha256_*`), and
marks all pulled items `COLD` in both ledgers.

### `holywisp cold list`
Prints an aligned table of all `COLD` snapshots/packs (state, size, 12-char SHA-256 prefix,
source, label, age, path). Works offline even when the drive is `DISCONNECTED`.

### `holywisp cold verify`
Re-hashes every `COLD` entry on the mounted drive against the ledger and reports `OK`,
`MISMATCH` (marks entry `CORRUPT`), or `MISSING`.

### `holywisp cold mark-cold <path> [--label TAG] [--source SRC]`
Computes SHA-256 for an existing file or directory and registers it as `COLD` in both ledgers.

### `holywisp cold eject`
Atomically syncs both ledgers, marks the volume `DISCONNECTED`, and prints safe non-root
`sync` + `udisksctl unmount` + `udisksctl lock` + `udisksctl power-off` commands.

## Colors & Pipes

ANSI colors auto-detect `isatty(STDOUT_FILENO)` and disable cleanly when piped, when
`NO_COLOR` is set, when `TERM=dumb`, or when `--no-color` is passed.
