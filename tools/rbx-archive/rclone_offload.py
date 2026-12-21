#!/usr/bin/env python3
"""
rclone_offload.py - Google Drive + optional rclone crypt offload manager for HWPK packs.

Subcommands:
  setup-gdrive  Write a 0600 rclone config template (Google Drive + optional crypt overlay)
                and print interactive setup instructions. Never writes credentials into git.
  push          Upload .hwpk packs and manifests to an rclone remote with verification.
  serve         Run a private loopback-only `rclone serve http` with --read-only and auth guard.
  status        Report remote connectivity, .hwpk pack count, and total size.
"""

from __future__ import annotations

import argparse
import base64
import hashlib
import json
import os
import secrets
import shutil
import subprocess
import sys
from pathlib import Path
from typing import Any


DEFAULT_CONFIG_PATH = Path.home() / ".config" / "rclone" / "rclone.conf"
DEFAULT_TEMPLATE_PATH = Path.home() / ".config" / "rclone" / "rclone-hwpk.conf"
DEFAULT_REMOTE = "gdrive:holywisp-roblox-archive/packs"
DEFAULT_CRYPT_REMOTE = "gdrive_hwpk_crypt:"
DEFAULT_PORT = 18089


def find_rclone(explicit: str | None = None) -> str:
    if explicit:
        p = Path(explicit).expanduser()
        if p.is_file() and os.access(p, os.X_OK):
            return str(p)
        raise SystemExit(f"error: rclone binary not executable at {p}")

    local_bin = Path.home() / ".local" / "bin" / "rclone"
    if local_bin.is_file() and os.access(local_bin, os.X_OK):
        return str(local_bin)

    found = shutil.which("rclone")
    if found:
        return found

    raise SystemExit(
        "error: rclone not found in ~/.local/bin/rclone or PATH. "
        "Install the official static Linux amd64 release into ~/.local/bin/rclone."
    )


def is_inside_git_repo(path: Path) -> bool:
    cur = path.resolve().parent
    while True:
        if (cur / ".git").exists():
            return True
        if cur.parent == cur:
            return False
        cur = cur.parent


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            chunk = f.read(1024 * 1024)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def cmd_setup_gdrive(args: argparse.Namespace) -> int:
    cfg_path = Path(args.config).expanduser()
    if is_inside_git_repo(cfg_path):
        print(
            f"error: refusing to write rclone config template inside a git repository: {cfg_path}",
            file=sys.stderr,
        )
        return 2

    if cfg_path.exists() and not args.force:
        print(
            f"error: {cfg_path} already exists (pass --force to overwrite)",
            file=sys.stderr,
        )
        return 1

    cfg_path.parent.mkdir(parents=True, exist_ok=True)
    try:
        os.chmod(cfg_path.parent, 0o700)
    except OSError:
        pass

    remote_name = args.remote_name
    crypt_name = f"{remote_name}_crypt"
    folder = args.folder.strip("/")

    lines = [
        "# holyWisp HWPK Google Drive rclone configuration template (chmod 0600)",
        "# NEVER commit this file or store OAuth tokens / crypt passwords in git.",
        "",
        f"[{remote_name}]",
        "type = drive",
        "scope = drive",
        "# Optional: create your own Google Cloud OAuth Desktop app for higher Drive API quotas.",
        "# client_id = YOUR_GOOGLE_OAUTH_CLIENT_ID",
        "# client_secret = YOUR_GOOGLE_OAUTH_CLIENT_SECRET",
        "# root_folder_id = OPTIONAL_TARGET_FOLDER_ID",
        "# token = {\"access_token\":\"...\",\"token_type\":\"Bearer\",\"refresh_token\":\"...\"}",
        "",
    ]

    if args.with_crypt:
        lines.extend(
            [
                f"[{crypt_name}]",
                "type = crypt",
                f"remote = {remote_name}:{folder}",
                "filename_encryption = standard",
                "directory_name_encryption = true",
                "# Generate obscured passwords with: rclone obscure 'your-strong-passphrase'",
                "# password = OBSCURED_PASSWORD",
                "# password2 = OBSCURED_SALT_PASSWORD",
                "",
            ]
        )

    content = "\n".join(lines)
    flags = os.O_WRONLY | os.O_CREAT | os.O_TRUNC
    fd = os.open(str(cfg_path), flags, 0o600)
    try:
        os.fchmod(fd, 0o600)
        os.write(fd, content.encode("utf-8"))
    finally:
        os.close(fd)

    print(f"Wrote 0600 rclone template to: {cfg_path}")
    print("")
    print("Next steps:")
    print(f"  1. Authenticate Google Drive OAuth (opens browser or prints headless auth command):")
    print(f"       rclone --config {cfg_path} config reconnect {remote_name}:")
    if args.with_crypt:
        print(f"  2. (Optional crypt overlay) Obscure strong passphrases and paste into [{crypt_name}]:")
        print(f"       rclone obscure \"$(openssl rand -base64 32)\"")
        print(f"       rclone obscure \"$(openssl rand -base64 32)\"")
        print(f"  3. Verify connectivity:")
        print(f"       python3 tools/rbx-archive/rclone_offload.py status --config {cfg_path} --remote {crypt_name}:")
    else:
        print(f"  2. Verify connectivity:")
        print(
            f"       python3 tools/rbx-archive/rclone_offload.py status "
            f"--config {cfg_path} --remote {remote_name}:{folder}"
        )
    return 0


def build_rclone_base(rclone_bin: str, config: str | None) -> list[str]:
    cmd = [rclone_bin]
    if config:
        cmd.extend(["--config", str(Path(config).expanduser())])
    return cmd


def cmd_push(args: argparse.Namespace) -> int:
    rclone_bin = find_rclone(args.rclone)
    src_dir = Path(args.src).expanduser().resolve()
    if not src_dir.is_dir():
        print(f"error: source directory does not exist: {src_dir}", file=sys.stderr)
        return 1

    packs = sorted(src_dir.glob("*.hwpk"))
    if not packs and not args.allow_empty:
        print(f"error: no .hwpk files found in {src_dir}", file=sys.stderr)
        return 1

    # Write/refresh local SHA-256 manifest for verifiable offload
    manifest_entries: list[dict[str, Any]] = []
    sha_lines: list[str] = []
    total_bytes = 0
    for pack in packs:
        digest = sha256_file(pack)
        size = pack.stat().st_size
        total_bytes += size
        sha_lines.append(f"{digest}  {pack.name}\n")
        manifest_entries.append(
            {
                "name": pack.name,
                "size": size,
                "sha256": digest,
            }
        )

    sha_file = src_dir / "packs.sha256"
    manifest_file = src_dir / "packs_manifest.json"
    if not args.dry_run:
        sha_file.write_text("".join(sha_lines), encoding="utf-8")
        manifest_file.write_text(
            json.dumps(
                {
                    "version": 1,
                    "pack_count": len(manifest_entries),
                    "total_bytes": total_bytes,
                    "packs": manifest_entries,
                },
                indent=2,
            )
            + "\n",
            encoding="utf-8",
        )

    remote = args.remote
    base = build_rclone_base(rclone_bin, args.config)

    copy_cmd = [
        *base,
        "copy",
        str(src_dir),
        remote,
        "--include",
        "*.hwpk",
        "--include",
        "*.sha256",
        "--include",
        "*manifest*.json*",
        "--transfers",
        str(args.transfers),
        "--checkers",
        str(args.checkers),
        "--retries",
        str(args.retries),
        "--stats-one-line",
    ]
    if not args.crypt:
        copy_cmd.append("--checksum")
    if args.bwlimit:
        copy_cmd.extend(["--bwlimit", args.bwlimit])
    if args.dry_run:
        copy_cmd.append("--dry-run")

    print(f"Uploading {len(packs)} .hwpk pack(s) ({total_bytes} bytes) -> {remote}")
    res = subprocess.run(copy_cmd, check=False)
    if res.returncode != 0:
        print(f"error: rclone copy failed with exit code {res.returncode}", file=sys.stderr)
        return res.returncode

    if args.dry_run or args.skip_verify:
        return 0

    check_cmd = [
        *base,
        "check",
        str(src_dir),
        remote,
        "--one-way",
        "--include",
        "*.hwpk",
        "--include",
        "*.sha256",
        "--include",
        "*manifest*.json*",
        "--checkers",
        str(args.checkers),
    ]
    if args.crypt:
        check_cmd.append("--size-only")
    else:
        check_cmd.append("--checksum")

    print(f"Verifying uploaded packs on {remote}...")
    chk = subprocess.run(check_cmd, check=False)
    if chk.returncode != 0:
        print(f"error: rclone check failed with exit code {chk.returncode}", file=sys.stderr)
        return chk.returncode

    print(f"Verified {len(packs)} .hwpk pack(s) on {remote}.")
    return 0


def is_loopback_host(host: str) -> bool:
    h = host.strip().strip("[]").lower()
    return h in ("127.0.0.1", "::1", "localhost")


def cmd_serve(args: argparse.Namespace) -> int:
    rclone_bin = find_rclone(args.rclone)
    if not is_loopback_host(args.host):
        print(
            f"error: refusing to bind rclone serve http to non-loopback host '{args.host}'. "
            "Use 127.0.0.1 or [::1].",
            file=sys.stderr,
        )
        return 2

    if args.port < 1 or args.port > 65535:
        print(f"error: invalid port {args.port}", file=sys.stderr)
        return 2

    addr = f"[{args.host.strip('[]')}]:{args.port}" if ":" in args.host else f"{args.host}:{args.port}"
    base = build_rclone_base(rclone_bin, args.config)

    env = os.environ.copy()
    user = args.user
    password = args.password
    if args.pass_env:
        password = os.environ.get(args.pass_env, "")
        if not password:
            print(f"error: environment variable {args.pass_env} is empty or unset", file=sys.stderr)
            return 2

    if not args.no_auth:
        if not user:
            user = "hwpk"
        if not password:
            password = secrets.token_hex(24)
            if args.auth_file:
                auth_p = Path(args.auth_file).expanduser()
                if is_inside_git_repo(auth_p):
                    print(f"error: refusing to write auth file inside git repo: {auth_p}", file=sys.stderr)
                    return 2
                auth_p.parent.mkdir(parents=True, exist_ok=True)
                fd = os.open(str(auth_p), os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
                try:
                    os.fchmod(fd, 0o600)
                    token = base64.b64encode(f"{user}:{password}".encode("utf-8")).decode("ascii")
                    os.write(fd, f"user={user}\npass={password}\nbasic={token}\n".encode("utf-8"))
                finally:
                    os.close(fd)
                print(f"Generated 0600 loopback auth credentials at {auth_p}", file=sys.stderr)
            else:
                print(
                    f"Generated ephemeral loopback basic-auth token for user '{user}' "
                    "(pass --auth-file to save to 0600 file)",
                    file=sys.stderr,
                )
        # Pass via environment variables so credentials are never exposed in /proc/<pid>/cmdline.
        env["RCLONE_USER"] = user
        env["RCLONE_PASS"] = password

    serve_cmd = [
        *base,
        "serve",
        "http",
        args.remote,
        "--addr",
        addr,
        "--read-only",
        "--dir-cache-time",
        args.dir_cache_time,
    ]
    if args.vfs_cache_mode:
        serve_cmd.extend(["--vfs-cache-mode", args.vfs_cache_mode])
    if args.vfs_cache_max_size:
        serve_cmd.extend(["--vfs-cache-max-size", args.vfs_cache_max_size])

    print(f"Starting private loopback rclone HTTP server on http://{addr}/ -> {args.remote}", flush=True)
    if args.exec_replace:
        os.execvpe(rclone_bin, serve_cmd, env)
    proc = subprocess.run(serve_cmd, env=env, check=False)
    return proc.returncode


def cmd_status(args: argparse.Namespace) -> int:
    rclone_bin = find_rclone(args.rclone)
    base = build_rclone_base(rclone_bin, args.config)
    cmd = [*base, "lsjson", "--recursive", "--files-only", args.remote]

    proc = subprocess.run(cmd, capture_output=True, text=True, check=False)
    if proc.returncode != 0:
        err_msg = proc.stderr.strip() or f"rclone exited with code {proc.returncode}"
        if args.json:
            print(json.dumps({"ok": False, "remote": args.remote, "error": err_msg}))
        else:
            print(f"status: unreachable ({args.remote}): {err_msg}", file=sys.stderr)
        return proc.returncode

    try:
        items = json.loads(proc.stdout or "[]")
    except json.JSONDecodeError as exc:
        print(f"error: invalid JSON from rclone lsjson: {exc}", file=sys.stderr)
        return 1

    hwpk_items = [it for it in items if str(it.get("Path", "")).endswith(".hwpk")]
    total_files = len(items)
    total_bytes = sum(int(it.get("Size", 0)) for it in items if int(it.get("Size", 0)) > 0)
    hwpk_bytes = sum(int(it.get("Size", 0)) for it in hwpk_items if int(it.get("Size", 0)) > 0)

    report = {
        "ok": True,
        "remote": args.remote,
        "pack_count": len(hwpk_items),
        "pack_bytes": hwpk_bytes,
        "total_files": total_files,
        "total_bytes": total_bytes,
        "packs": [
            {
                "path": it.get("Path", ""),
                "size": int(it.get("Size", 0)),
                "mod_time": it.get("ModTime", ""),
            }
            for it in hwpk_items
        ],
    }

    if args.json:
        print(json.dumps(report, indent=2))
    else:
        print(f"Remote:      {args.remote}")
        print(f"Status:      reachable")
        print(f"HWPK packs:  {len(hwpk_items)} ({hwpk_bytes / (1024 * 1024):.2f} MiB)")
        print(f"Total files: {total_files} ({total_bytes / (1024 * 1024):.2f} MiB)")
        for it in hwpk_items[:20]:
            print(f"  - {it.get('Path')} ({int(it.get('Size', 0))} bytes)")
        if len(hwpk_items) > 20:
            print(f"  ... and {len(hwpk_items) - 20} more")
    return 0


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        prog="rclone_offload.py",
        description="Google Drive + optional rclone crypt offload manager for HWPK packs.",
    )
    p.add_argument("--rclone", help="Explicit path to rclone binary (default: ~/.local/bin/rclone or PATH)")
    p.add_argument("--config", help=f"Path to rclone config file (default: {DEFAULT_CONFIG_PATH})")

    sub = p.add_subparsers(dest="command", required=True)

    sp_setup = sub.add_parser("setup-gdrive", help="Write 0600 Google Drive (+ optional crypt) rclone template")
    sp_setup.add_argument("--config", default=str(DEFAULT_TEMPLATE_PATH), help="Output config path (must be outside git)")
    sp_setup.add_argument("--remote-name", default="gdrive_hwpk", help="Base Google Drive remote name")
    sp_setup.add_argument("--folder", default="hwpk-archive", help="Target folder on Google Drive")
    sp_setup.add_argument("--with-crypt", action="store_true", default=True, help="Include rclone crypt overlay")
    sp_setup.add_argument("--no-crypt", dest="with_crypt", action="store_false", help="Omit rclone crypt overlay")
    sp_setup.add_argument("--force", action="store_true", help="Overwrite existing config template")
    sp_setup.set_defaults(func=cmd_setup_gdrive)

    sp_push = sub.add_parser("push", help="Upload .hwpk packs and manifest to remote with checksum verification")
    sp_push.add_argument("--src", required=True, help="Local directory containing .hwpk packs")
    sp_push.add_argument("--remote", default=DEFAULT_REMOTE, help="Destination rclone remote:path")
    sp_push.add_argument("--crypt", action="store_true", help="Remote is an rclone crypt overlay")
    sp_push.add_argument("--transfers", type=int, default=4, help="Parallel rclone transfers")
    sp_push.add_argument("--checkers", type=int, default=8, help="Parallel rclone checkers")
    sp_push.add_argument("--retries", type=int, default=5, help="Retry count")
    sp_push.add_argument("--bwlimit", help="Optional rclone bandwidth limit (e.g. 25M)")
    sp_push.add_argument("--dry-run", action="store_true", help="Show what would be uploaded")
    sp_push.add_argument("--skip-verify", action="store_true", help="Skip post-upload rclone check")
    sp_push.add_argument("--allow-empty", action="store_true", help="Allow pushing when no .hwpk files exist")
    sp_push.set_defaults(func=cmd_push)

    sp_serve = sub.add_parser("serve", help="Run private loopback rclone serve http with read-only + auth guard")
    sp_serve.add_argument("--remote", required=True, help="rclone remote:path or local directory to serve")
    sp_serve.add_argument("--host", default="127.0.0.1", help="Loopback bind host (127.0.0.1 or ::1 only)")
    sp_serve.add_argument("--port", type=int, default=DEFAULT_PORT, help="Loopback TCP port")
    sp_serve.add_argument("--user", help="Basic-auth username (default: hwpk when auth enabled)")
    sp_serve.add_argument("--password", help="Basic-auth password (prefer --pass-env or --auth-file)")
    sp_serve.add_argument("--pass-env", help="Read basic-auth password from this environment variable")
    sp_serve.add_argument("--auth-file", help="Write generated 0600 credentials file outside git")
    sp_serve.add_argument("--no-auth", action="store_true", help="Disable basic auth (loopback-only testing)")
    sp_serve.add_argument("--dir-cache-time", default="5m", help="rclone directory cache TTL")
    sp_serve.add_argument("--vfs-cache-mode", default="off", help="rclone VFS cache mode (off/minimal/writes/full)")
    sp_serve.add_argument("--vfs-cache-max-size", default="256M", help="Max VFS cache size when enabled")
    sp_serve.add_argument("--exec", dest="exec_replace", action="store_true", help="exec() into rclone directly")
    sp_serve.set_defaults(func=cmd_serve)

    sp_status = sub.add_parser("status", help="Report remote connectivity, pack counts, and sizes")
    sp_status.add_argument("--remote", required=True, help="rclone remote:path or local directory")
    sp_status.add_argument("--json", action="store_true", help="Emit JSON output")
    sp_status.set_defaults(func=cmd_status)

    return p


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    return int(args.func(args))


if __name__ == "__main__":
    raise SystemExit(main())
