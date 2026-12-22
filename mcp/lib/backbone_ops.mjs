/**
 * Backbone management helpers for:
 * 1. Cloaks (`~/src/cloaks-fracital` <-> `edge:/opt/cloaks-fracital`)
 * 2. Domain routing & frontend switching (`/etc/holywisp/sites-enabled/*.conf`)
 * 3. Fracital link-bot (`libhw_fracital_bot.so` + `libfracital_bot_features.so`) status & reset
 * 4. Loaded C/Rust/V8 `.so` library inspection & per-module health reporting (`hw_libs_health`)
 */
import fs from "node:fs";
import path from "node:path";
import { recordEdgeAudit } from "./audit.mjs";
import { formatFailureReport, tailLines } from "./diagnostics.mjs";
import { configApply, configRead, probeUrls, serviceAdd, serviceControl, serviceDelete } from "./edge.mjs";
import { runCommand } from "./exec.mjs";
import { createTheme, getTermWidth, renderResponsiveTable, shouldUseColor } from "./tui.mjs";
import {
  isRbacClientMode,
  rbacDomainAdd,
  rbacDomainList,
  rbacDomainRemove,
  rbacDomainSwitch,
  rbacDomainTransfer,
  rbacDomainVerify,
} from "./rbac.mjs";
import { EDGE_HOST } from "./registry.mjs";

const SSH_OPTS = ["-o", "BatchMode=yes", "-o", "ConnectTimeout=5"];
const RSYNC_OPTS = ["-a", "--delete", "--inplace", "--no-compress"];
const CLOAKS_REPO = "/home/dev/src/cloaks-fracital";
const CLOAKS_REMOTE_DIR = "/opt/cloaks-fracital";
const SAFE_DOMAIN_RE = /^(?:\*\.)?[a-zA-Z0-9][a-zA-Z0-9.-]*\.[a-zA-Z0-9-]{2,}$|^[a-zA-Z0-9._-]+\.internal$/;

export const FRONTEND_PRESETS = {
  fracital: { kind: "site", path: "/var/www/fracital", preset: "vite-spa" },
  vibeos: { kind: "site", path: "/var/cache/holywisp/vibeos/current", preset: "astro" },
  wispbaby: { kind: "site", path: "/var/www/wispbaby-dist", preset: "auto" },
  kewl: { kind: "site", path: "/var/www/kewl", preset: "auto" },
  fg: { kind: "site", path: "/srv/static/pages.eli.gift/fg", preset: "auto" },
  flyinggorilla: { kind: "site", path: "/srv/static/pages.eli.gift/fg", preset: "auto" },
  abstract: { kind: "site", path: "/opt/abulxt-main-site/dist/current", preset: "auto" },
};

function shQuote(s) {
  return `'${String(s).replace(/'/g, `'\\''`)}'`;
}

function sshRun(host, cmd, timeoutMs = 15_000, extra = {}) {
  return runCommand("ssh", [...SSH_OPTS, host, cmd], { timeoutMs, ...extra });
}

function resolveFrontendTarget({ frontend, root, proxyPass, preset }) {
  if (proxyPass) {
    const clean = String(proxyPass).trim();
    if (/[\r\n\0;{}\s'"]/.test(clean) || !/^https?:\/\/[a-zA-Z0-9._:[\]-]+(\/[a-zA-Z0-9._~:/?#[\]@!$&'()*+,;=%-]*)?$/.test(clean)) {
      throw new Error("Invalid proxyPass URL (must be a clean http(s):// URL without nginx directive characters).");
    }
    try {
      const parsed = new URL(clean);
      if (parsed.protocol !== "http:" && parsed.protocol !== "https:") {
        throw new Error("proxyPass protocol must be http: or https:.");
      }
      if (/[\r\n\0;{}\s]/.test(parsed.href)) throw new Error("Invalid proxyPass.");
    } catch (e) {
      throw new Error(`Invalid proxyPass URL: ${e.message}`);
    }
    return { kind: "proxy", proxyPass: clean };
  }
  if (root) {
    const cleanRoot = String(root).trim();
    if (!cleanRoot.startsWith("/") || cleanRoot.includes("..") || /[\r\n\0;{}\s'"]/.test(cleanRoot)) {
      throw new Error("Invalid root path (must be an absolute path without '..', whitespace, or nginx metacharacters).");
    }
    return { kind: "site", path: cleanRoot, preset: preset || "auto" };
  }
  if (frontend) {
    const key = String(frontend).trim();
    if (key.startsWith("cloak:")) {
      const dom = key.slice(6).trim();
      if (!SAFE_DOMAIN_RE.test(dom)) throw new Error(`Invalid cloak domain in frontend '${frontend}'.`);
      return { kind: "site", path: `${CLOAKS_REMOTE_DIR}/${dom}/dist`, preset: preset || "auto" };
    }
    const found = FRONTEND_PRESETS[key.toLowerCase()];
    if (!found) {
      throw new Error(
        `Unknown frontend preset '${frontend}'. Known: ${Object.keys(FRONTEND_PRESETS).join(", ")}, or cloak:<domain>.`,
      );
    }
    return found;
  }
  throw new Error("Provide `frontend` preset, `root`, or `proxyPass`.");
}

function sanitizeSiteFilename(domainOrSite) {
  return String(domainOrSite || "")
    .replace(/^\*\./, "wild.")
    .replace(/[^a-zA-Z0-9._-]/g, "_");
}

// ---- Cloaks -------------------------------------------------------------------------------------

export async function manageCloaks(opts = {}, devManager = null) {
  const action = opts.action || "list";
  const domain = opts.domain ? String(opts.domain).trim().toLowerCase() : null;

  if (action === "list") {
    const pkgPath = path.join(CLOAKS_REPO, "package.json");
    let workspaces = [];
    if (fs.existsSync(pkgPath)) {
      try {
        workspaces = JSON.parse(fs.readFileSync(pkgPath, "utf8")).workspaces || [];
      } catch {}
    }
    const localDirs = fs.existsSync(CLOAKS_REPO)
      ? fs
          .readdirSync(CLOAKS_REPO, { withFileTypes: true })
          .filter((d) => d.isDirectory() && d.name.includes(".") && !d.name.startsWith("."))
          .map((d) => d.name)
      : [];
    const allLocal = [...new Set([...workspaces, ...localDirs])].sort();

    const sshRes = await sshRun(
      EDGE_HOST,
      `ls -1 ${CLOAKS_REMOTE_DIR} 2>/dev/null || true; echo '===SITES==='; ls -1 /etc/holywisp/sites-enabled/ 2>/dev/null || true`,
      8000,
    );
    const [remotePart = "", sitesPart = ""] = (sshRes.stdout || "").split("===SITES===\n");
    const remoteSet = new Set(remotePart.split("\n").map((s) => s.trim()).filter(Boolean));
    const enabledSites = new Set(sitesPart.split("\n").map((s) => s.trim()).filter(Boolean));

    const names = [...new Set([...allLocal, ...remoteSet])].sort();
    const cloaks = names.map((dom) => {
      const localPath = path.join(CLOAKS_REPO, dom);
      const distPath = path.join(localPath, "dist");
      const siteFile = `cloak-${sanitizeSiteFilename(dom)}.conf`;
      return {
        domain: dom,
        localExists: fs.existsSync(localPath),
        distBuilt: fs.existsSync(path.join(distPath, "index.html")),
        deployedOnEdge: remoteSet.has(dom),
        siteEnabled: enabledSites.has(siteFile),
        siteConfig: siteFile,
      };
    });

    return {
      ok: true,
      cloaksRepo: CLOAKS_REPO,
      remoteDir: `${EDGE_HOST}:${CLOAKS_REMOTE_DIR}`,
      count: cloaks.length,
      cloaks,
    };
  }

  if (!domain || !SAFE_DOMAIN_RE.test(domain) || domain.includes("..")) {
    throw new Error(`Valid cloak domain is required (got '${domain || ""}').`);
  }

  const localDir = path.join(CLOAKS_REPO, domain);
  const distDir = path.join(localDir, "dist");

  if (action === "create") {
    if (fs.existsSync(localDir)) {
      return { ok: false, action, domain, error: `Cloak already exists at ${localDir}` };
    }
    fs.mkdirSync(distDir, { recursive: true });
    fs.mkdirSync(path.join(localDir, "src"), { recursive: true });
    fs.writeFileSync(
      path.join(localDir, "package.json"),
      `${JSON.stringify(
        {
          name: domain,
          version: "1.0.0",
          private: true,
          scripts: {
            dev: "astro dev",
            build: "astro build",
          },
        },
        null,
        2,
      )}\n`,
    );
    const title = opts.title || domain;
    fs.writeFileSync(
      path.join(distDir, "index.html"),
      `<!doctype html><html><head><meta charset="utf-8"><title>${title}</title></head><body><h1>${title}</h1></body></html>\n`,
    );

    const rootPkgPath = path.join(CLOAKS_REPO, "package.json");
    if (fs.existsSync(rootPkgPath)) {
      const rootPkg = JSON.parse(fs.readFileSync(rootPkgPath, "utf8"));
      rootPkg.workspaces = rootPkg.workspaces || [];
      if (!rootPkg.workspaces.includes(domain)) {
        rootPkg.workspaces.push(domain);
        fs.writeFileSync(rootPkgPath, `${JSON.stringify(rootPkg, null, 2)}\n`);
      }
    }
    return { ok: true, action, domain, localDir, distDir };
  }

  if (action === "build") {
    if (!fs.existsSync(localDir)) {
      return { ok: false, action, domain, error: `Cloak directory not found: ${localDir}` };
    }
    const res = await runCommand("npm", ["run", "build", `--workspace=${domain}`], {
      cwd: CLOAKS_REPO,
      timeoutMs: 300_000,
    });
    if (!res.ok) {
      return formatFailureReport({
        stage: "cloak-build",
        command: `npm run build --workspace=${domain}`,
        exitCode: res.exitCode,
        durationMs: res.durationMs,
        stdout: res.stdout,
        stderr: res.stderr,
      });
    }
    return { ok: true, action, domain, distDir, durationMs: res.durationMs, stdoutTail: tailLines(res.stdout, 15) };
  }

  if (action === "dev") {
    if (!devManager) throw new Error("DevServerManager is unavailable.");
    const mode = opts.mode || (fs.existsSync(path.join(localDir, "astro.config.mjs")) ? "dev" : "static");
    if (mode === "static") {
      if (!fs.existsSync(distDir)) {
        return { ok: false, action, domain, error: `Missing dist directory: ${distDir}` };
      }
      return devManager.start({
        id: `cloak-${sanitizeSiteFilename(domain)}`,
        project: "static",
        rootDir: distDir,
        port: opts.port,
        readyPath: "/",
      });
    }
    return devManager.start({
      id: `cloak-${sanitizeSiteFilename(domain)}`,
      project: "cloaks",
      worktreePath: CLOAKS_REPO,
      command: "npm",
      args: ["run", "dev", `--workspace=${domain}`, "--", "--port", "{port}", "--host", "127.0.0.1"],
      port: opts.port,
      readyPath: "/",
    });
  }

  if (action === "deploy") {
    if (opts.build ?? true) {
      const bRes = await manageCloaks({ action: "build", domain });
      if (!bRes.ok) return bRes;
    }
    if (!fs.existsSync(distDir)) {
      return { ok: false, action, domain, error: `Missing dist directory: ${distDir} (pass build=true or create it first)` };
    }
    const remoteTarget = `${CLOAKS_REMOTE_DIR}/${domain}/dist`;
    const mk = await sshRun(EDGE_HOST, `mkdir -p ${shQuote(remoteTarget)}`, 10_000);
    if (!mk.ok) {
      return formatFailureReport({ stage: "cloak-mkdir", command: `mkdir -p ${remoteTarget}`, exitCode: mk.exitCode, durationMs: mk.durationMs, stdout: mk.stdout, stderr: mk.stderr, category: "deploy" });
    }
    const syncRes = await runCommand("rsync", [...RSYNC_OPTS, `${distDir}/`, `${EDGE_HOST}:${remoteTarget}/`], {
      timeoutMs: 120_000,
    });
    if (!syncRes.ok) {
      return formatFailureReport({ stage: "cloak-rsync", command: `rsync ${distDir}`, exitCode: syncRes.exitCode, durationMs: syncRes.durationMs, stdout: syncRes.stdout, stderr: syncRes.stderr, category: "deploy" });
    }

    let siteResult = null;
    if (opts.enable ?? true) {
      siteResult = await serviceAdd({
        kind: "site",
        name: `cloak-${sanitizeSiteFilename(domain)}`,
        serverNames: [domain, `*.${domain}`],
        root: remoteTarget,
        preset: "auto",
        enable: true,
        reload: true,
      });
    }
    await recordEdgeAudit({
      action: "cloak_deploy",
      target: domain,
      ok: siteResult ? siteResult.ok : true,
      summary: `Deployed cloak ${domain} -> ${remoteTarget}`,
    });
    return { ok: siteResult ? siteResult.ok : true, action, domain, remoteDir: `${EDGE_HOST}:${remoteTarget}`, site: siteResult };
  }

  if (action === "delete") {
    const siteName = `cloak-${sanitizeSiteFilename(domain)}`;
    let siteDel = null;
    const checkSite = await sshRun(EDGE_HOST, `test -e ${shQuote(`/etc/holywisp/sites-available/${siteName}.conf`)}`, 5000);
    if (checkSite.ok) {
      siteDel = await serviceDelete({ kind: "site", name: siteName, purge: true, reload: true });
    }
    const rmRemote = await sshRun(EDGE_HOST, `rm -rf ${shQuote(`${CLOAKS_REMOTE_DIR}/${domain}`)}`, 10_000);
    let localRemoved = false;
    if (opts.deleteLocal && fs.existsSync(localDir)) {
      fs.rmSync(localDir, { recursive: true, force: true });
      const rootPkgPath = path.join(CLOAKS_REPO, "package.json");
      if (fs.existsSync(rootPkgPath)) {
        const rootPkg = JSON.parse(fs.readFileSync(rootPkgPath, "utf8"));
        if (Array.isArray(rootPkg.workspaces)) {
          rootPkg.workspaces = rootPkg.workspaces.filter((w) => w !== domain);
          fs.writeFileSync(rootPkgPath, `${JSON.stringify(rootPkg, null, 2)}\n`);
        }
      }
      localRemoved = true;
    }
    await recordEdgeAudit({
      action: "cloak_delete",
      target: domain,
      ok: rmRemote.ok && (!siteDel || siteDel.ok),
      summary: `Deleted cloak ${domain} (localRemoved=${localRemoved})`,
    });
    return { ok: rmRemote.ok && (!siteDel || siteDel.ok), action, domain, siteDeleted: siteDel, localRemoved };
  }

  throw new Error(`Invalid cloak action '${action}'. Use: list, create, build, dev, deploy, delete.`);
}

// ---- Domains & Frontend Routing -----------------------------------------------------------------

export async function manageDomains(opts = {}) {
  const action = opts.action || "list";

  if (isRbacClientMode()) {
    if (action === "list") return rbacDomainList();
    if (action === "add") {
      return rbacDomainAdd({
        domain: opts.domain,
        site: opts.site || opts.siteName || null,
        proxyPass: opts.proxyPass || null,
        root: opts.root || null,
        preset: opts.preset || "auto",
        byod: Boolean(opts.byod),
        reload: opts.reload ?? true,
        dryRun: Boolean(opts.dryRun),
      });
    }
    if (action === "switch_frontend" || action === "switch") {
      return rbacDomainSwitch({
        domain: opts.domain || null,
        site: opts.site || null,
        proxyPass: opts.proxyPass || null,
        root: opts.root || null,
        preset: opts.preset || "auto",
        reload: opts.reload ?? true,
        dryRun: Boolean(opts.dryRun),
      });
    }
    if (action === "delete" || action === "remove") {
      return rbacDomainRemove({
        domain: opts.domain,
        site: opts.site || null,
        reload: opts.reload ?? true,
      });
    }
    if (action === "verify") {
      return rbacDomainVerify({ domain: opts.domain });
    }
    if (action === "transfer") {
      return rbacDomainTransfer({ domain: opts.domain, toPrincipal: opts.toPrincipal });
    }
  }

  if (action === "verify") {
    return rbacDomainVerify({ domain: opts.domain });
  }
  if (action === "transfer") {
    return rbacDomainTransfer({ domain: opts.domain, toPrincipal: opts.toPrincipal });
  }

  if (action === "list") {
    const remotePy = `python3 - <<'PY'
import glob, json, os, re
out = []
for p in sorted(glob.glob("/etc/holywisp/sites-enabled/*.conf")):
    txt = open(p, "r", encoding="utf-8", errors="replace").read()
    blocks = re.findall(r"server\\s*\\{(.*?)\\n\\}", txt, flags=re.S)
    server_names = re.findall(r"^\\s*server_name\\s+([^;]+);", txt, flags=re.M)
    sites = re.findall(r"^\\s*(?:site|root)\\s+([^\\s;{]+)", txt, flags=re.M)
    proxies = re.findall(r"^\\s*proxy_pass\\s+([^;]+);", txt, flags=re.M)
    uses = re.findall(r"^\\s*use\\s+([^;]+);", txt, flags=re.M)
    out.append({
        "file": os.path.basename(p),
        "path": p,
        "serverNames": [s for ln in server_names for s in ln.split()],
        "roots": sites,
        "proxyPasses": proxies,
        "uses": uses,
    })
print(json.dumps(out))
PY`;
    const res = await sshRun(EDGE_HOST, remotePy, 10_000);
    if (!res.ok) {
      return formatFailureReport({ stage: "domains-list", command: "scan sites-enabled", exitCode: res.exitCode, durationMs: res.durationMs, stdout: res.stdout, stderr: res.stderr, category: "config" });
    }
    const routes = JSON.parse(res.stdout || "[]");
    return {
      ok: true,
      presets: FRONTEND_PRESETS,
      count: routes.length,
      routes,
    };
  }

  const domain = opts.domain ? String(opts.domain).trim() : null;

  if (action === "add") {
    if (!domain || !SAFE_DOMAIN_RE.test(domain)) {
      throw new Error(`Invalid domain '${opts.domain || ""}'.`);
    }
    if (opts.site) {
      const cleanSite = String(opts.site).replace(/\.conf$/, "");
      const rel = `sites-available/${cleanSite}.conf`;
      const cur = await configRead({ file: rel });
      if (!cur.ok) return cur;
      const snRe = /^(\s*server_name\s+)([^;]+)(;)/m;
      const m = snRe.exec(cur.content);
      if (!m) {
        return { ok: false, action, domain, error: `No server_name directive found in ${rel}` };
      }
      const existing = m[2].trim().split(/\s+/);
      if (existing.includes(domain)) {
        return { ok: true, alreadyPresent: true, site: cleanSite, domain, serverNames: existing };
      }
      const updated = cur.content.replace(snRe, `$1${existing.join(" ")} ${domain}$3`);
      const applied = await configApply({
        file: rel,
        content: updated,
        dryRun: Boolean(opts.dryRun),
        reload: opts.reload ?? true,
        _skipAudit: true,
      });
      if (!opts.dryRun) {
        await recordEdgeAudit({
          action: "domain_add",
          target: `${domain}->${cleanSite}`,
          ok: applied.ok,
          summary: applied.ok ? `Bound ${domain} to ${cleanSite}` : applied.summary || "domain_add failed",
        });
      }
      return { ...applied, action, domain, site: cleanSite };
    }

    const target = resolveFrontendTarget(opts);
    const siteName = opts.siteName || `dom-${sanitizeSiteFilename(domain)}`;
    const addRes = await serviceAdd({
      kind: "site",
      name: siteName,
      serverNames: [domain],
      root: target.kind === "site" ? target.path : null,
      proxyPass: target.kind === "proxy" ? target.proxyPass : null,
      preset: target.preset || "auto",
      coopCoep: Boolean(opts.coopCoep),
      dryRun: Boolean(opts.dryRun),
      enable: opts.enable ?? true,
      reload: opts.reload ?? true,
    });
    return { ...addRes, action, domain, target };
  }

  if (action === "switch_frontend") {
    const cleanSite = opts.site
      ? String(opts.site).replace(/\.conf$/, "")
      : domain
        ? `dom-${sanitizeSiteFilename(domain)}`
        : null;
    if (!cleanSite) throw new Error("Provide `site` or `domain` for switch_frontend.");
    const rel = `sites-available/${cleanSite}.conf`;
    const cur = await configRead({ file: rel });
    if (!cur.ok) return cur;
    const target = resolveFrontendTarget(opts);

    let next = cur.content;
    if (target.kind === "site") {
      if (/^\s*site\s+[^\s;{]+\s*\{[^}]*\}/m.test(next)) {
        next = next.replace(/^(\s*)site\s+[^\s;{]+\s*\{[^}]*\}/m, `$1site ${target.path} {\n$1    preset ${target.preset};\n$1}`);
      } else if (/^\s*root\s+[^;]+;/m.test(next)) {
        next = next.replace(/^(\s*)root\s+[^;]+;/m, `$1root ${target.path};`);
      } else {
        next = next.replace(/(\n\s*location\s+)/, `\n    site ${target.path} {\n        preset ${target.preset};\n    }\n$1`);
      }
    } else if (target.kind === "proxy") {
      if (/^\s*proxy_pass\s+[^;]+;/m.test(next)) {
        next = next.replace(/^(\s*)proxy_pass\s+[^;]+;/m, `$1proxy_pass ${target.proxyPass};`);
      } else {
        return { ok: false, action, site: cleanSite, error: `No proxy_pass directive found in ${rel} to switch; use hw_config_edit.` };
      }
    }

    const applied = await configApply({
      file: rel,
      content: next,
      dryRun: Boolean(opts.dryRun),
      reload: opts.reload ?? true,
      _skipAudit: true,
    });
    if (!opts.dryRun) {
      await recordEdgeAudit({
        action: "switch_frontend",
        target: cleanSite,
        ok: applied.ok,
        summary: applied.ok ? `Switched ${cleanSite} -> ${target.path || target.proxyPass}` : applied.summary || "switch_frontend failed",
      });
    }
    return { ...applied, action, site: cleanSite, target };
  }

  if (action === "delete") {
    if (!domain && !opts.site) throw new Error("Provide `domain` or `site` to delete.");
    if (opts.site) {
      const cleanSite = String(opts.site).replace(/\.conf$/, "");
      if (!domain) {
        return serviceDelete({ kind: "site", name: cleanSite, force: Boolean(opts.force), purge: Boolean(opts.purge), reload: opts.reload ?? true });
      }
      const rel = `sites-available/${cleanSite}.conf`;
      const cur = await configRead({ file: rel });
      if (!cur.ok) return cur;
      const snRe = /^(\s*server_name\s+)([^;]+)(;)/m;
      const m = snRe.exec(cur.content);
      if (!m) return { ok: false, error: `No server_name in ${rel}` };
      const names = m[2].trim().split(/\s+/).filter((n) => n !== domain);
      if (names.length === 0) {
        return serviceDelete({ kind: "site", name: cleanSite, force: Boolean(opts.force), purge: Boolean(opts.purge), reload: opts.reload ?? true });
      }
      const updated = cur.content.replace(snRe, `$1${names.join(" ")}$3`);
      const applied = await configApply({ file: rel, content: updated, reload: opts.reload ?? true, _skipAudit: true });
      await recordEdgeAudit({ action: "domain_delete", target: `${domain}@${cleanSite}`, ok: applied.ok, summary: `Removed ${domain} from ${cleanSite}` });
      return { ...applied, action, domain, site: cleanSite, remainingDomains: names };
    }
    return serviceDelete({
      kind: "site",
      name: `dom-${sanitizeSiteFilename(domain)}`,
      force: Boolean(opts.force),
      purge: Boolean(opts.purge),
      reload: opts.reload ?? true,
    });
  }

  throw new Error(`Invalid domain action '${action}'. Use: list, add, switch_frontend, delete.`);
}

// ---- Link Bot (fracital_bot) --------------------------------------------------------------------

export async function manageLinkBot({ action = "status", hard = false, lines = 30 } = {}) {
  const lineCap = Math.max(5, Math.min(200, Number(lines) || 30));
  if (action === "status") {
    const cmd = [
      "MPID=$(systemctl show -p MainPID --value abulxt-edge-wisp.service 2>/dev/null || echo 0)",
      "echo \"PID=$MPID\"",
      "if [ \"$MPID\" -gt 0 ] && [ -r \"/proc/$MPID/maps\" ]; then",
      "  grep -E 'libhw_fracital_bot\\.so|libfracital_bot_features\\.so' \"/proc/$MPID/maps\" || true",
      "fi",
      "echo '===LOGS==='",
      `journalctl -u abulxt-edge-wisp.service -n ${lineCap} --no-pager -o short-iso | grep -iE 'fracital_bot|linkbot|linkadmin|discord' || true`,
    ].join("\n");
    const res = await sshRun(EDGE_HOST, cmd, 10_000);
    if (!res.ok) {
      return formatFailureReport({ stage: "linkbot-status", command: "linkbot status", exitCode: res.exitCode, durationMs: res.durationMs, stdout: res.stdout, stderr: res.stderr, category: "systemd" });
    }
    const [headPart = "", logsPart = ""] = res.stdout.split("===LOGS===\n");
    const pidMatch = /^PID=(\d+)/m.exec(headPart);
    const botMapped = headPart.includes("libhw_fracital_bot.so");
    const featuresMapped = headPart.includes("libfracital_bot_features.so");
    return {
      ok: true,
      action,
      unit: "abulxt-edge-wisp.service",
      mainPid: pidMatch ? Number(pidMatch[1]) : null,
      botLibraryMapped: botMapped,
      featuresLibraryMapped: featuresMapped,
      recentLogs: logsPart.split("\n").filter(Boolean),
    };
  }

  if (action === "reset" || action === "reload") {
    const ctrl = await serviceControl({
      service: "abulxt-edge-wisp.service",
      action: hard ? "restart" : "reload",
      validateFirst: true,
    });
    if (!ctrl.ok) {
      await recordEdgeAudit({ action: "linkbot_reset", target: "fracital_bot", ok: false, summary: ctrl.summary || "reset failed" });
      return ctrl;
    }
    const status = await manageLinkBot({ action: "status", lines: 15 });
    await recordEdgeAudit({
      action: "linkbot_reset",
      target: "fracital_bot",
      ok: true,
      summary: `Link bot reset (${hard ? "hard restart" : "SIGHUP reload"}, botMapped=${status.botLibraryMapped})`,
    });
    return { ok: true, action, hard: Boolean(hard), control: ctrl, status };
  }

  throw new Error(`Invalid linkbot action '${action}'. Use: status, reset, reload.`);
}

// ---- Loaded App Library Health ------------------------------------------------------------------

const KNOWN_LIB_PROBES = {
  libstomp_edge: { url: "https://stomp.fracit.al/api/status", mount: "/stomp/sync-relay/" },
  libhw_holt: { url: "https://fracit.al/_holt/health", mount: "/_holt/", acceptStatuses: [200, 403] },
  libhw_flyinggorilla: { url: "https://pages.eli.gift/fg/", mount: "/_fg/" },
  libhw_kewl: { url: "https://k.eli.gift/_kewl/health", mount: "/_kewl/" },
  libhw_v8: { url: "https://k.eli.gift/_kewl/health", mount: "v8" },
  libhw_krunknative: { url: "https://coordinator.krunk.io/health", mount: "/knet/" },
};

export async function inspectLoadedLibsHealth({ checkEndpoints = true } = {}) {
  const remotePy = `python3 - <<'PY'
import glob, json, os, subprocess
mpid = ""
active_unit = None
for u in ("abulxt-edge-wisp.service", "abulxt-edge-wisp-green.service", "abulxt-edge-wisp-blue.service"):
    st_u = subprocess.run(["systemctl", "is-active", u], text=True, capture_output=True).stdout.strip()
    p_u = subprocess.run(["systemctl", "show", "-p", "MainPID", "--value", u], text=True, capture_output=True).stdout.strip()
    if st_u == "active" and p_u.isdigit() and int(p_u) > 0:
        mpid = p_u
        active_unit = u
        break
maps_txt = ""
if mpid.isdigit() and int(mpid) > 0:
    try:
        maps_txt = open(f"/proc/{mpid}/maps", "r", encoding="utf-8", errors="replace").read()
    except Exception:
        pass

libs = []
for p in sorted(glob.glob("/usr/lib/holywisp/apps/*.so")):
    name = os.path.basename(p)
    st = os.stat(p)
    nm_out = subprocess.run(["nm", "-D", "--defined-only", p], text=True, capture_output=True).stdout
    has_abi_v1 = "hw_app_module_v1" in nm_out
    has_health_v1 = "hw_app_health_v1" in nm_out
    loaded = False
    stale_deleted = False
    for line in maps_txt.splitlines():
        if p in line:
            loaded = True
            if "(deleted)" in line:
                stale_deleted = True
    libs.append({
        "file": name,
        "path": p,
        "sizeBytes": st.st_size,
        "mtime": int(st.st_mtime),
        "hasPrevBackup": os.path.exists(p + ".prev"),
        "hasAbiV1": has_abi_v1,
        "hasHealthV1": has_health_v1,
        "loadedInProcess": loaded,
        "staleDeletedMapping": stale_deleted,
    })

print(json.dumps({"mainPid": int(mpid) if mpid.isdigit() else None, "unit": active_unit, "libs": libs}))
PY`;

  const res = await sshRun(EDGE_HOST, remotePy, 15_000);
  if (!res.ok) {
    return formatFailureReport({ stage: "libs-health", command: "inspect edge /usr/lib/holywisp/apps", exitCode: res.exitCode, durationMs: res.durationMs, stdout: res.stdout, stderr: res.stderr, category: "deploy" });
  }
  const edgeInfo = JSON.parse(res.stdout || '{"libs":[]}');
  const libs = edgeInfo.libs || [];

  if (checkEndpoints) {
    const urlsToProbe = [...new Set(Object.values(KNOWN_LIB_PROBES).map((p) => p.url))];
    const probeResults = await probeUrls(urlsToProbe);
    const probeMap = new Map(probeResults.map((r) => [r.url, r]));
    for (const lib of libs) {
      const stem = lib.file.replace(/\.so$/, "");
      const probeCfg = KNOWN_LIB_PROBES[stem];
      if (probeCfg) {
        const pr = probeMap.get(probeCfg.url);
        const okSet = probeCfg.acceptStatuses ? new Set(probeCfg.acceptStatuses) : null;
        const epOk = okSet ? okSet.has(pr?.status) : (pr?.ok ?? false);
        lib.healthEndpoint = probeCfg.url;
        lib.mount = probeCfg.mount;
        lib.endpointOk = epOk;
        lib.httpStatus = pr?.status ?? 0;
        lib.latencyMs = pr?.latencyMs ?? null;
      }
      lib.status = lib.staleDeletedMapping
        ? "stale-reload-needed"
        : lib.endpointOk === false
          ? "unhealthy"
          : lib.loadedInProcess || lib.endpointOk
            ? "healthy"
            : "on-disk";
    }
  }

  const unhealthyCount = libs.filter((l) => l.status === "unhealthy" || l.status === "stale-reload-needed").length;
  return {
    ok: true,
    host: EDGE_HOST,
    mainPid: edgeInfo.mainPid,
    count: libs.length,
    unhealthyCount,
    libs,
    table: renderLibsHealthTable(libs),
  };
}

export function renderLibsHealthTable(libs = [], opts = {}) {
  const width = getTermWidth(opts.width ?? null);
  const theme = createTheme(shouldUseColor({ color: opts.color ?? null }));
  const columns = [
    { key: "file", title: "library", priority: 1, format: (v, _r, t) => t.cyan(v) },
    {
      key: "loaded",
      title: "mapped",
      priority: 1,
      format: (v, _r, t) => (v === "yes" ? t.green(v) : v === "STALE" ? t.yellow(v) : t.gray(v)),
    },
    { key: "abi", title: "abi", priority: 2 },
    {
      key: "status",
      title: "status",
      priority: 1,
      format: (v, _r, t) => (v === "healthy" || v === "ok" ? t.green(v) : v === "stale" ? t.yellow(v) : v === "-" ? t.gray(v) : t.red(v)),
    },
    {
      key: "http",
      title: "http",
      align: "right",
      priority: 2,
      format: (v, _r, t) => {
        const n = Number(v);
        if (!Number.isFinite(n) || n === 0) return t.gray(v);
        return n < 300 ? t.green(v) : n < 500 ? t.yellow(v) : t.red(v);
      },
    },
    { key: "size", title: "size", align: "right", priority: 2 },
    { key: "endpoint", title: "endpoint", priority: 3, maxWidth: 40 },
  ];
  const rows = libs.map((l) => ({
    file: l.file,
    loaded: l.loadedInProcess ? (l.staleDeletedMapping ? "STALE" : "yes") : "no",
    abi: l.hasHealthV1 ? "v1+health" : l.hasAbiV1 ? "v1" : "aux",
    status: l.status || "-",
    http: l.httpStatus ? String(l.httpStatus) : "-",
    size: `${(Number(l.sizeBytes || 0) / 1024).toFixed(0)} KB`,
    endpoint: l.healthEndpoint || "-",
  }));
  return renderResponsiveTable({ columns, rows, width, theme });
}
