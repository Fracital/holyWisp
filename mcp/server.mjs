#!/usr/bin/env node
/**
 * holywisp-mcp: comprehensive JSON-RPC 2.0 stdio MCP server for holyWisp builds, tests,
 * edge deployments with live progress/callbacks, local dev servers, git worktrees,
 * live backbone service control, config inspection/validation/apply, and service logs.
 */
import fs from "node:fs";
import path from "node:path";
import readline from "node:readline";
import { fileURLToPath } from "node:url";
import { scanBackboneAnomalies } from "./lib/anomalies.mjs";
import { readEdgeAudit } from "./lib/audit.mjs";
import {
  inspectLoadedLibsHealth,
  manageCloaks,
  manageDomains,
  manageLinkBot,
} from "./lib/backbone_ops.mjs";
import {
  cutoverTunnelToDirectEdge,
  DEFAULT_EDGE_IP,
  deployPages,
  deployWorker,
  findZoneForHostname,
  getCloudflareStatus,
  listDnsRecords,
  listTunnelDnsRecords,
  listZones,
  syncCredsToEdge,
  upsertDnsRecord,
} from "./lib/cloudflare.mjs";
import { DevServerManager } from "./lib/dev_manager.mjs";
import { parseDiagnostics } from "./lib/diagnostics.mjs";
import { runCommand } from "./lib/exec.mjs";
import { notifyLilXan } from "./lib/notify.mjs";
import {
  configApply,
  configDelete,
  configEdit,
  configRead,
  configTest,
  deploySingleCall,
  edgeReload,
  edgeStatus,
  fetchWispStats,
  listBackboneServices,
  pullServiceLogs,
  queryRuntimeApi,
  rollbackTarget,
  runProjectBuild,
  serviceAdd,
  serviceControl,
  serviceDelete,
  siteToggle,
} from "./lib/edge.mjs";
import {
  bulkCheckFilterUrls,
  checkFilterUrl,
  fetchFilterVendors,
  renderFilterBulkCheck,
  renderFilterCheck,
  renderFilterVendors,
} from "./lib/filter.mjs";
import { fetchGraphData, renderGraphDashboard } from "./lib/graph.mjs";
import { JobManager } from "./lib/jobs.mjs";
import {
  DEFAULT_NPM_REGISTRY,
  fetchPackageInfo,
  fetchRegistryCatalog,
  NPMJS_REGISTRY,
  npmLogin,
  npmLogout,
  npmWhoami,
  publishPackage,
  renderRegistryBrowseTable,
  searchRegistry,
  syncConsumers,
} from "./lib/npm_registry.mjs";
import {
  rbacDomainAdd,
  rbacDomainList,
  rbacDomainRemove,
  rbacDomainSwitch,
  rbacDomainTransfer,
  rbacDomainVerify,
  rbacKeyAdd,
  rbacKeyRemove,
  rbacLogs,
  rbacReload,
  rbacSiteDelete,
  rbacSiteList,
  rbacSiteRead,
  rbacSiteToggle,
  rbacSiteUpsert,
  rbacStats,
  rbacUserGrant,
  rbacUserList,
  rbacUserRevoke,
  rbacWhoami,
} from "./lib/rbac.mjs";
import { listAllServicesSummary } from "./lib/registry.mjs";
import { discoverSuites, runSingleTest, runTestSuite } from "./lib/test_runner.mjs";
import { runShip, runVerify } from "./lib/workflow.mjs";
import {
  cleanupWorktree,
  createWorktree,
  inspectWorktreeState,
  listWorktrees,
  syncWorktree,
} from "./lib/worktrees.mjs";

const SERVER_INFO = {
  name: "holywisp-mcp",
  version: "1.0.0",
};

const PROTOCOL_VERSION = "2024-11-05";

function findNativeHolywispBin() {
  const candidates = [
    "/home/dev/src/holyWisp/build/release/holywisp",
    "/home/dev/.local/bin/holywisp",
  ];
  for (const c of candidates) {
    if (fs.existsSync(c)) return c;
  }
  return null;
}

function parseTrailingJson(stdout) {
  const text = String(stdout || "").trim();
  const idx = text.lastIndexOf("\n{");
  const slice = idx !== -1 ? text.slice(idx + 1) : text.startsWith("{") ? text : "";
  if (!slice) return null;
  try {
    return JSON.parse(slice);
  } catch {
    return null;
  }
}

export const HOLYWISP_TOOLS = [
  {
    name: "hw_list",
    description:
      "List all local dev/forked holyWisp processes and remote edge systemd services in a pm2-style table with PID, uptime, restarts, status, CPU%, and RAM MB.",
    inputSchema: {
      type: "object",
      properties: {
        includeLocal: { type: "boolean", description: "Include local processes/dev servers (default true)." },
        includeRemote: { type: "boolean", description: "Include remote edge systemd units (default true)." },
      },
    },
  },
  {
    name: "hw_stats",
    description:
      "Fetch live wisp.baby telemetry (throughput down/up, active sessions/streams, 24h peak, 5h/7d/30d/all totals, speedtest bytes, site breakdown, domain breakdown).",
    inputSchema: {
      type: "object",
      properties: {
        url: { type: "string", description: "Stats endpoint URL (default https://wisp.baby/live)." },
        localPort: { type: "integer", description: "Query local http://127.0.0.1:<port>/stats instead of remote URL." },
      },
    },
  },
  {
    name: "hw_graph",
    description:
      "Render Unicode/Braille throughput graphs (10m/24h/7d), domain traffic bars + sparklines, and edge/divide system, disk IO, PSI bottleneck, and ping RTT telemetry.",
    inputSchema: {
      type: "object",
      properties: {
        mode: { type: "string", description: "Graph mode: all, traffic, domains, or system (default all)." },
        window: { type: "string", description: "History window: 10m, 24h, or 7d (default 10m)." },
        url: { type: "string", description: "Stats endpoint URL (default https://wisp.baby/live)." },
        width: { type: "integer", description: "Optional chart width in columns (default 120)." },
        height: { type: "integer", description: "Optional chart height in rows (default 32)." },
      },
    },
  },
  {
    name: "hw_filter_check",
    description:
      "Check a URL against one or all 43 web filter vendors via Holt's public REST API (https://fracit.al/_holt/api/filter/check). For full Discord API v10 and Holt admin/extension control, use holt-mcp.",
    inputSchema: {
      type: "object",
      properties: {
        url: { type: "string", description: "Domain or URL to check (e.g. example.org)." },
        vendor: { type: "string", description: "Vendor slug or 'all' (default 'all')." },
        nocache: { type: "boolean", description: "Bypass L1/L2 caches (default false)." },
        showms: { type: "boolean", description: "Include elapsedMs per vendor (default true)." },
        expanded: { type: "boolean", description: "Include source and roleWeight per vendor (default false)." },
        format: { type: "string", description: "Output format: 'json' or 'discord' (default 'json')." },
      },
      required: ["url"],
    },
  },
  {
    name: "hw_filter_bulkcheck",
    description:
      "Check multiple comma/newline-separated URLs against Holt's 43 web filter vendors with pagination (https://fracit.al/_holt/api/filter/bulkcheck). For full Discord API v10 and Holt admin control, use holt-mcp.",
    inputSchema: {
      type: "object",
      properties: {
        urls: { type: "string", description: "Comma, space, or newline-separated URLs." },
        page: { type: "integer", description: "1-based page number (default 1)." },
        pageSize: { type: "integer", description: "URLs per page (default 5)." },
        nocache: { type: "boolean", description: "Bypass L1/L2 caches (default false)." },
        showms: { type: "boolean", description: "Include elapsedMs per vendor (default true)." },
        expanded: { type: "boolean", description: "Include source and roleWeight per vendor (default false)." },
        format: { type: "string", description: "Output format: 'json' or 'discord' (default 'json')." },
      },
      required: ["urls"],
    },
  },
  {
    name: "hw_filter_vendors",
    description:
      "List all 43 web filter vendors supported by Holt's public filter API (https://fracit.al/_holt/api/filter/vendors). For full Discord API v10 and Holt admin/extension control, use holt-mcp.",
    inputSchema: { type: "object", properties: {} },
  },
  {
    name: "hw_services_list",
    description:
      "Return the full catalog of managed repos, build/test/dev/deploy modes, edge systemd units, and hosted services.",
    inputSchema: { type: "object", properties: {} },
  },
  {
    name: "hw_edge_status",
    description:
      "Check edge SSH latency, holyWisp version, core systemd unit states, enabled sites, and live HTTPS health checks.",
    inputSchema: {
      type: "object",
      properties: {
        includeSites: { type: "boolean", description: "Include enabled sites in /etc/holywisp/sites-enabled (default true)." },
        checkUrls: { type: "boolean", description: "Probe live HTTPS endpoints (default true)." },
      },
    },
  },
  {
    name: "hw_service_control",
    description:
      "Start, stop, restart, SIGHUP-reload, or inspect any live edge systemd service (e.g. holywisp, edge-router, cloudflared, edge-mail, kewl-tunnel, kn-coord, kn-finder, kn-rentd, or *.service). Validates edge config before holyWisp restart/reload.",
    inputSchema: {
      type: "object",
      properties: {
        service: { type: "string", description: "Friendly service name or systemd unit name (*.service)." },
        action: { type: "string", enum: ["status", "start", "stop", "restart", "reload"], description: "Lifecycle action." },
        validateFirst: { type: "boolean", description: "Validate /etc/holywisp/holywisp.conf before restarting/reloading holyWisp (default true)." },
      },
      required: ["service", "action"],
    },
  },
  {
    name: "hw_service_add",
    description:
      "Create and enable a new service: kind='site' writes /etc/holywisp/sites-available/<name>.conf, validates with holywisp -t (rolling back on error), enables symlink, and reloads. When serverNames is omitted, defaults to <name>.int.eli.gift (wildcard A record -> 91.199.82.174, private by default to wgop/divide and blocked from Wisp clients); pass visibility='public' to expose publicly. Responses include liveUrl and `live at:` summary. kind='systemd' installs and starts a /etc/systemd/system/<name>.service unit on edge; kind='registry' registers a custom deployable project in ~/.config/holywisp-mcp/services.json.",
    inputSchema: {
      type: "object",
      properties: {
        kind: { type: "string", enum: ["site", "systemd", "registry"], description: "Type of service to add (default site)." },
        name: { type: "string", description: "Site name (without .conf), systemd unit name, or custom project key." },
        serverNames: { type: "array", items: { type: "string" }, description: "For site: server_name hostnames (defaults to ['<name>.int.eli.gift'])." },
        visibility: { type: "string", enum: ["private", "public"], description: "For site: defaults to 'private' (wgop/divide IP ACL, blocked from Wisp clients) for *.int.eli.gift, or 'public' for other domains. Set 'public' to expose a *.int.eli.gift site publicly." },
        root: { type: "string", description: "For site: static root or site directory on edge." },
        proxyPass: { type: "string", description: "For site: upstream proxy_pass URL (e.g. http://127.0.0.1:8080)." },
        preset: { type: "string", description: "For site with root: holyWisp site preset (default auto)." },
        coopCoep: { type: "boolean", description: "For site: add COOP same-origin + COEP require-corp headers (default false)." },
        listenPort: { type: "integer", description: "For site: listen port (default 443)." },
        rawConfig: { type: "string", description: "For site: full raw nginx/site config instead of generated template." },
        mkdirRoot: { type: "boolean", description: "For site: create remote root directory if missing (default false)." },
        execStart: { type: "string", description: "For systemd: ExecStart command line." },
        description: { type: "string", description: "For systemd or registry: service description." },
        workingDirectory: { type: "string", description: "For systemd: WorkingDirectory path." },
        user: { type: "string", description: "For systemd: UNIX user to run under." },
        environment: { type: "object", additionalProperties: { type: "string" }, description: "For systemd: Environment key-value pairs." },
        restart: { type: "string", description: "For systemd: Restart policy (default always)." },
        unitContent: { type: "string", description: "For systemd: full raw systemd unit content." },
        overwrite: { type: "boolean", description: "For systemd: allow overwriting existing unit file (default false)." },
        start: { type: "boolean", description: "For systemd: start service immediately (default true)." },
        enable: { type: "boolean", description: "For site/systemd: enable on edge (default true)." },
        reload: { type: "boolean", description: "For site: SIGHUP reload holyWisp after validating (default true)." },
        dryRun: { type: "boolean", description: "Preview/validate without applying live changes (default false)." },
        repo: { type: "string", description: "For registry: local repo path." },
        site: { type: "string", description: "For registry: associated site config filename." },
        unit: { type: "string", description: "For registry: associated systemd unit name." },
        builds: { type: "object", description: "For registry: build mode map." },
        tests: { type: "object", description: "For registry: test suite map." },
        dev: { type: "object", description: "For registry: dev mode map." },
        deploy: { type: "object", description: "For registry: deploy spec." },
        healthUrls: { type: "array", items: { type: "string" }, description: "For registry: health check URLs." },
      },
      required: ["kind", "name"],
    },
  },
  {
    name: "hw_service_delete",
    description:
      "Delete a service: kind='site' unlinks sites-enabled and removes sites-available/<name>.conf (with holywisp -t check + reload), kind='systemd' stops/disables/removes a custom unit on edge, and kind='registry' removes a custom project from services.json. Refuses core sites/units unless force=true.",
    inputSchema: {
      type: "object",
      properties: {
        kind: { type: "string", enum: ["site", "systemd", "registry"], description: "Type of service to delete (default site)." },
        name: { type: "string", description: "Site name, systemd unit name, or custom registry name." },
        purge: { type: "boolean", description: "For site: delete .prev backup instead of keeping it (default false)." },
        reload: { type: "boolean", description: "For site: SIGHUP reload holyWisp after deletion (default true)." },
        force: { type: "boolean", description: "Allow deleting protected core sites or core edge systemd units (default false)." },
      },
      required: ["kind", "name"],
    },
  },
  {
    name: "hw_edge_reload",
    description: "Validate /etc/holywisp/holywisp.conf on edge and reload (SIGHUP) or restart abulxt-edge-wisp.service.",
    inputSchema: {
      type: "object",
      properties: {
        action: { type: "string", enum: ["reload", "restart"], description: "reload (SIGHUP) or restart (default reload)." },
        validateFirst: { type: "boolean", description: "Run holywisp -t before reloading (default true)." },
      },
    },
  },
  {
    name: "hw_site_toggle",
    description: "Enable or disable a site in /etc/holywisp/sites-enabled/, validate with holywisp -t (rolling back on error), and reload live.",
    inputSchema: {
      type: "object",
      properties: {
        site: { type: "string", description: "Site config name without .conf (e.g. vibeos, fracital, krunk.io)." },
        enabled: { type: "boolean", description: "true to enable symlink, false to disable." },
      },
      required: ["site", "enabled"],
    },
  },
  {
    name: "hw_config_test",
    description: "Validate holyWisp nginx/site configs locally, on edge, or across ~/src/infra templates and return structured errors.",
    inputSchema: {
      type: "object",
      properties: {
        target: { type: "string", enum: ["edge", "local", "infra"], description: "Where to validate (default edge)." },
        configPath: { type: "string", description: "Optional explicit config path for local or edge target." },
      },
    },
  },
  {
    name: "hw_config_read",
    description:
      "List all files under edge /etc/holywisp/ or read a specific config file (.conf, .toml, or .env, plus /etc/abulxt/holywisp.conf). Secret values in .env files are redacted while keeping key names visible.",
    inputSchema: {
      type: "object",
      properties: {
        file: {
          type: "string",
          description: "Relative path under /etc/holywisp/ (.conf, .toml, or .env) or /etc/abulxt/holywisp.conf. Omit to list files.",
        },
      },
    },
  },
  {
    name: "hw_config_apply",
    description:
      "Validate and atomically apply a config file (.conf, .toml, or .env) update under edge /etc/holywisp/ with .prev backup, automatic rollback if holywisp -t fails, and optional live SIGHUP reload.",
    inputSchema: {
      type: "object",
      properties: {
        file: { type: "string", description: "Relative path under /etc/holywisp/ (e.g. sites-available/vibeos.conf, cloudflare.toml, fracital.env)." },
        content: { type: "string", description: "Full updated config file contents." },
        dryRun: { type: "boolean", description: "Stage and validate in a temporary copy without modifying live config (default false)." },
        enable: { type: "boolean", description: "If updating sites-available/*.conf, also ensure sites-enabled symlink state." },
        reload: { type: "boolean", description: "Send SIGHUP to abulxt-edge-wisp.service after validation passes (default true)." },
      },
      required: ["file", "content"],
    },
  },
  {
    name: "hw_build",
    description:
      "Build a project (holywisp, powermouse/so, vibeos, fracital, holt, fg, kewl, abstractv2) or worktree and parse compile/tsc/cargo/cmake/vite errors.",
    inputSchema: {
      type: "object",
      properties: {
        project: { type: "string", description: "Project name (holywisp, powermouse, vibeos, fracital, holt, fg, kewl, abstractv2)." },
        worktreePath: { type: "string", description: "Optional git worktree path to build instead of the primary checkout." },
        mode: { type: "string", description: "Build mode (e.g. release, debug, so, default, lite, web, wasm, cli, snapshots, quick, precompress)." },
        offloadHost: { type: "string", description: "Optional SSH host (e.g. host-bench) to run heavy builds off devbox under capped concurrency/RAM." },
      },
      required: ["project"],
    },
  },
  {
    name: "hw_test",
    description:
      "Drive any project's test suite (ctest, cargo, node --test, vitest/jest/tsx, or backbone suite) with structured pass/fail counts, failure names, and optional powerMouse accelerated native-holywisp mode.",
    inputSchema: {
      type: "object",
      properties: {
        project: { type: "string", description: "Project name (or omit for backbone suites config-edge/edge-smoke/libs-health/anomalies)." },
        worktreePath: { type: "string", description: "Optional git worktree path." },
        suite: { type: "string", description: "Suite name (e.g. default, so, fast, mcp, check, config-edge, edge-smoke, libs-health)." },
        filter: { type: "string", description: "Optional test regex/filter or space-separated suite names." },
        accelerated: { type: "boolean", description: "For powermouse: spawn dedicated multi-worker native holywisp relay + shared browser + tuned PARALLEL." },
        parallel: { type: "integer", description: "Override parallel workers for accelerated runs." },
      },
    },
  },
  {
    name: "hw_test_list",
    description:
      "Discover all available CTest, Cargo, Node --test, npm/pnpm script, browser suite, named composite suite, and backbone suites across managed projects.",
    inputSchema: {
      type: "object",
      properties: {
        project: { type: "string", description: "Optional project name to filter discovery." },
        repoPath: { type: "string", description: "Optional explicit repo directory." },
      },
    },
  },
  {
    name: "hw_test_suite",
    description:
      "Run a composite multi-project or custom list of test suites in parallel (quick, core, edge, apps, web, mcp, all, or custom targets[]) with live progress, callbacks, and a summary table.",
    inputSchema: {
      type: "object",
      properties: {
        suite: { type: "string", description: "Named suite (quick, core, edge, apps, web, mcp, all) or project name (default quick)." },
        targets: {
          type: "array",
          description: "Optional explicit array of project/suite strings or { project, suite, filter, worktreePath } objects.",
        },
        concurrency: { type: "integer", description: "Concurrent suites (1-3, default 2)." },
        failFast: { type: "boolean", description: "Stop queueing new suites after first failure (default false)." },
        async: { type: "boolean", description: "Run asynchronously and return jobId immediately (default false)." },
        callbackAgent: { type: "string", description: "Optional agy-agents conversation ID to notify on completion." },
        callbackUrl: { type: "string", description: "Optional webhook URL for completion JSON." },
      },
    },
  },
  {
    name: "hw_deploy",
    description:
      "Single-call build, test, config-validate, atomic edge deploy/rsync, and HTTP health verification with auto-rollback on binary/.so failures, MCP progress notifications, and optional agy-agents or HTTP webhook callbacks.",
    inputSchema: {
      type: "object",
      properties: {
        target: {
          type: "string",
          description: "Deploy target: holywisp, powermouse, vibeos, fracital, cloaks-fracital, kewl, holt, fg, wispbaby, abstractv2.",
        },
        mode: { type: "string", description: "Deploy mode (e.g. binary, so, web, quick, wasm, cli, snapshots, bundles, all, lite, spa, singlefile, canvas)." },
        domain: { type: "string", description: "Domain name when target is cloaks-fracital." },
        worktreePath: { type: "string", description: "Optional worktree path to build and deploy from." },
        build: { type: "boolean", description: "Run build step before deploying (default true; false on dryRun unless explicitly set)." },
        offloadHost: { type: "string", description: "Optional SSH build host (e.g. host-bench) when build=true." },
        test: { type: "boolean", description: "Run test suite before deploying (default false)." },
        testTier: { type: "string", description: "Test suite tier when test=true: default or fast (skips slow e2e/flow/dns/abuse suites on holywisp)." },
        checkConfig: { type: "boolean", description: "Run edge config validation before deploying (default true for holywisp)." },
        dryRun: { type: "boolean", description: "Preview transfer and stages without modifying edge (default false)." },
        autoRollback: { type: "boolean", description: "Automatically restore .prev on failed health checks for binary/.so deploys (default true)." },
        async: { type: "boolean", description: "Return jobId immediately while running in background (default false)." },
        waitMs: { type: "integer", description: "Max ms to wait synchronously before auto-detaching with jobId (default 90000 when build/test is true; 0 disables)." },
        callbackAgent: { type: "string", description: "Optional agy-agents conversation ID or title to notify with completion or error details." },
        callbackUrl: { type: "string", description: "Optional http(s) webhook URL for live JSON callbacks." },
        callbackOnStage: { type: "boolean", description: "Send callback notifications on every deploy stage as well as the final result (default false)." },
      },
      required: ["target"],
    },
  },
  {
    name: "hw_verify",
    description:
      "Single-call local repo verification gate running format, lint, prose/changelog check, typecheck, build, and tests in order. Automatically uses @sysce/estrogen (fmt/lint/tidy/check) when available and falls back to repo npm/make scripts.",
    inputSchema: {
      type: "object",
      properties: {
        target: {
          type: "string",
          description: "Project name or alias (e.g. powermouse, holywisp, vibeos, fracital).",
        },
        worktreePath: { type: "string", description: "Optional worktree path to verify instead of the default repo path." },
        steps: {
          type: "array",
          items: { type: "string" },
          description: "Optional subset/order of steps: format, lint, prose, typecheck, build, test.",
        },
        fix: { type: "boolean", description: "Pass auto-fix flags where supported (e.g. fmt, lint --fix, make format)." },
        failFast: { type: "boolean", description: "Stop on first failing step (default true)." },
        useEstrogen: { type: "boolean", description: "Prefer @sysce/estrogen CLI when installed (default true)." },
        dryRun: { type: "boolean", description: "Return the resolved command plan without executing (default false)." },
        timeoutMs: { type: "integer", description: "Per-step timeout in ms (default 300000)." },
      },
      required: ["target"],
    },
  },
  {
    name: "hw_ship",
    description:
      "Single-call ship workflow: runs hw_verify as a hard local gate, deploys via hw_deploy, syncs and restarts stomp-remote-worker.service on edge for powermouse, reloads edge via hw_edge_reload, and probes live health endpoints.",
    inputSchema: {
      type: "object",
      properties: {
        target: {
          type: "string",
          description: "Deployable target: powermouse, holywisp, vibeos, fracital, cloaks-fracital, kewl, holt, fg, wispbaby, abstractv2.",
        },
        mode: { type: "string", description: "Deploy mode (e.g. binary, so, web, all)." },
        domain: { type: "string", description: "Domain name when target is cloaks-fracital." },
        worktreePath: { type: "string", description: "Optional worktree path to verify and ship from." },
        steps: {
          type: "array",
          items: { type: "string" },
          description: "Optional hw_verify step subset/order.",
        },
        fix: { type: "boolean", description: "Pass auto-fix flags to hw_verify steps (default false)." },
        skipVerify: { type: "boolean", description: "Skip hw_verify gate and let hw_deploy run build (default false)." },
        syncRemoteWorker: { type: "boolean", description: "Sync and restart stomp-remote-worker.service on edge (default true for powermouse)." },
        reloadEdge: { type: "boolean", description: "Run hw_edge_reload (validateFirst=true) after deploy (default true)." },
        verifyHealth: { type: "boolean", description: "Probe live health endpoints after deploy (default true)." },
        autoRollback: { type: "boolean", description: "Restore .prev on failed binary/.so health checks (default true)." },
        useEstrogen: { type: "boolean", description: "Prefer @sysce/estrogen CLI during hw_verify (default true)." },
        offloadHost: { type: "string", description: "Optional SSH build host when skipVerify=true." },
        dryRun: { type: "boolean", description: "Preview all verify, deploy, remote-worker, reload, and health steps without mutating edge." },
        async: { type: "boolean", description: "Detach hw_deploy asynchronously and return jobId." },
        waitMs: { type: "integer", description: "Max ms to wait for hw_deploy before detaching." },
        callbackAgent: { type: "string", description: "Optional agy-agents conversation ID for deploy completion notifications." },
        callbackUrl: { type: "string", description: "Optional webhook URL for deploy callbacks." },
      },
      required: ["target"],
    },
  },
  {
    name: "hw_deploy_status",
    description: "Inspect a deploy job by jobId, including current stage, duration, diagnostics, and recent log lines.",
    inputSchema: {
      type: "object",
      properties: {
        jobId: { type: "string", description: "Job ID returned by hw_deploy." },
        logLines: { type: "integer", description: "Number of recent log lines to include (default 50)." },
      },
      required: ["jobId"],
    },
  },
  {
    name: "hw_deploy_list",
    description: "List recent deploy jobs and their status/duration/errors.",
    inputSchema: {
      type: "object",
      properties: {
        limit: { type: "integer", description: "Max jobs to return (default 20)." },
      },
    },
  },
  {
    name: "hw_deploy_rollback",
    description: "Restore the .prev backup binary or .so module on edge, restart abulxt-edge-wisp.service, and probe health URLs.",
    inputSchema: {
      type: "object",
      properties: {
        target: { type: "string", description: "Binary/.so target (holywisp, powermouse, holt, fg)." },
        mode: { type: "string", description: "Deploy mode (e.g. binary, so)." },
      },
      required: ["target"],
    },
  },
  {
    name: "hw_dev_start",
    description:
      "Start an isolated local dev server or holyWisp static/config server on an ephemeral loopback port for any project or git worktree.",
    inputSchema: {
      type: "object",
      properties: {
        id: { type: "string", description: "Optional server ID (auto-generated if omitted)." },
        project: { type: "string", description: "Project name (holywisp, powermouse, vibeos, fracital, wispbaby, static)." },
        mode: { type: "string", description: "Dev mode (default, static, wisp, backend, demo, config)." },
        worktreePath: { type: "string", description: "Run inside this git worktree instead of main checkout." },
        rootDir: { type: "string", description: "Static document root (when project='static' or mode='static')." },
        configPath: { type: "string", description: "Explicit nginx/site config file to serve with local holywisp." },
        port: { type: "integer", description: "Explicit loopback port (allocates free ephemeral port if omitted)." },
        command: { type: "string", description: "Custom executable if running an arbitrary command." },
        args: { type: "array", items: { type: "string" }, description: "Custom args ({port} is substituted)." },
        readyPath: { type: "string", description: "HTTP readiness path on 127.0.0.1:<port> (e.g. / or /health)." },
        readyTimeoutMs: { type: "integer", description: "Wait timeout in ms (default 15000)." },
        keepAlive: { type: "boolean", description: "Keep running after this MCP stdio session closes (default false)." },
      },
    },
  },
  {
    name: "hw_dev_stop",
    description: "Stop a managed local dev server and its entire process group cleanly.",
    inputSchema: {
      type: "object",
      properties: {
        id: { type: "string", description: "Dev server ID." },
      },
      required: ["id"],
    },
  },
  {
    name: "hw_dev_restart",
    description: "Stop and restart a managed local dev server on the same port and worktree.",
    inputSchema: {
      type: "object",
      properties: {
        id: { type: "string", description: "Dev server ID." },
        port: { type: "integer", description: "Optional replacement port." },
      },
      required: ["id"],
    },
  },
  {
    name: "hw_dev_list",
    description: "List managed local dev servers with running status, PID, port, URL, and bound worktree.",
    inputSchema: {
      type: "object",
      properties: {
        includeStopped: { type: "boolean", description: "Include exited dev servers (default false)." },
      },
    },
  },
  {
    name: "hw_dev_logs",
    description: "Read recent stdout/stderr logs for a managed local dev server, with optional error parsing.",
    inputSchema: {
      type: "object",
      properties: {
        id: { type: "string", description: "Dev server ID." },
        lines: { type: "integer", description: "Tail line count (default 80)." },
        parseErrors: { type: "boolean", description: "Parse compiler/runtime diagnostics (default true)." },
      },
      required: ["id"],
    },
  },
  {
    name: "hw_worktree_list",
    description:
      "List git worktrees for a repo/project with dirty counts, ahead/behind, heavy build dir MB usage, active dev servers, and devbox free disk.",
    inputSchema: {
      type: "object",
      properties: {
        project: { type: "string", description: "Project name." },
        repoPath: { type: "string", description: "Explicit repository path." },
      },
    },
  },
  {
    name: "hw_worktree_create",
    description:
      "Safely create a new git worktree (verifying e9x origin, rejecting github2, warning when >3 worktrees or low disk).",
    inputSchema: {
      type: "object",
      properties: {
        project: { type: "string", description: "Project name." },
        repoPath: { type: "string", description: "Explicit repository path." },
        name: { type: "string", description: "Short worktree name (created under <repo>/.worktrees/<name>)." },
        branch: { type: "string", description: "Branch name to create or check out (defaults to `name`)." },
        baseRef: { type: "string", description: "Base ref to branch from (default HEAD)." },
        worktreePath: { type: "string", description: "Optional explicit worktree directory path." },
        detach: { type: "boolean", description: "Create detached HEAD worktree (default false)." },
      },
    },
  },
  {
    name: "hw_worktree_status",
    description: "Inspect a worktree's branch, dirty/untracked files, merge/rebase state, conflicts, origin URL, and build dir disk usage.",
    inputSchema: {
      type: "object",
      properties: {
        path: { type: "string", description: "Worktree directory path." },
      },
      required: ["path"],
    },
  },
  {
    name: "hw_worktree_sync",
    description: "Fetch, fast-forward, or rebase a worktree safely with structured conflict reporting.",
    inputSchema: {
      type: "object",
      properties: {
        path: { type: "string", description: "Worktree directory path." },
        mode: { type: "string", enum: ["fetch", "ff", "rebase"], description: "Sync mode (default fetch)." },
        remote: { type: "string", description: "Git remote (default origin)." },
        branch: { type: "string", description: "Remote branch name (defaults to upstream)." },
        abortOnConflict: { type: "boolean", description: "Automatically run `git rebase --abort` if rebase conflicts (default false)." },
      },
      required: ["path"],
    },
  },
  {
    name: "hw_worktree_cleanup",
    description:
      "Cleanly stop any dev servers in a worktree, delete heavy build dirs (target/, build/, dist/), remove the git worktree, prune git metadata, and report freed MB for lil xan.",
    inputSchema: {
      type: "object",
      properties: {
        path: { type: "string", description: "Worktree directory path." },
        force: { type: "boolean", description: "Force removal even with uncommitted/untracked files (default false)." },
        removeBranch: { type: "boolean", description: "Also delete the worktree's local branch (default false)." },
      },
      required: ["path"],
    },
  },
  {
    name: "hw_logs",
    description:
      "Pull systemd journalctl logs (or local dev server logs) for any hosted service: holywisp, powermouse, vibeos, fracital, vault, wispbaby, kewl, holt, fg, snootyrecords, krunk, kn-coord, kn-finder, kn-rentd, edge-router, cloudflared, edge-mail, pages, holyunblocker, splash, or a managed dev server ID.",
    inputSchema: {
      type: "object",
      properties: {
        service: { type: "string", description: "Service name, systemd unit, or local dev server ID (default holywisp)." },
        lines: { type: "integer", description: "Number of journal lines to fetch (1-2000, default 80)." },
        since: { type: "string", description: "Optional journalctl --since expression (e.g. '10 min ago')." },
        until: { type: "string", description: "Optional journalctl --until expression." },
        priority: { type: "string", description: "Optional journalctl priority filter (0-7 or err/warning/info)." },
        grep: { type: "string", description: "Optional case-insensitive regex filter on returned lines." },
        parseErrors: { type: "boolean", description: "Extract structured warnings/errors (default true)." },
      },
    },
  },
  {
    name: "hw_runtime_api",
    description: "Query a local loopback holyWisp `/_hw/*` control API endpoint (restricted to 127.0.0.1/localhost).",
    inputSchema: {
      type: "object",
      properties: {
        url: { type: "string", description: "Loopback URL (default http://127.0.0.1:6001/_hw/status)." },
        method: { type: "string", enum: ["GET", "POST", "PUT", "DELETE"], description: "HTTP method (default GET)." },
        token: { type: "string", description: "Optional Bearer auth_token." },
        body: { type: "string", description: "Optional JSON string request body." },
      },
    },
  },
  {
    name: "hw_diagnose_error",
    description: "Parse arbitrary compiler, tsc, Cargo, CMake, Vite/Astro, or holyWisp error output into structured file/line/severity diagnostics.",
    inputSchema: {
      type: "object",
      properties: {
        output: { type: "string", description: "Raw stdout/stderr output to diagnose." },
        category: { type: "string", description: "Optional category hint." },
      },
      required: ["output"],
    },
  },
  {
    name: "hw_config_edit",
    description:
      "Perform targeted search-and-replace edits (or full content update) on an edge config (/etc/holywisp/*.conf, *.toml, *.env, or /etc/abulxt/holywisp.conf) with .prev backup, holywisp -t validation, auto-rollback on error, live SIGHUP reload, and SSH audit logging.",
    inputSchema: {
      type: "object",
      properties: {
        file: {
          type: "string",
          description: "Relative path under /etc/holywisp/ (e.g. sites-available/vibeos.conf, fracital.env) or /etc/abulxt/holywisp.conf.",
        },
        edits: {
          type: "array",
          description: "Exact { target, replacement } pairs to apply sequentially.",
          items: {
            type: "object",
            properties: {
              target: { type: "string" },
              replacement: { type: "string" },
            },
            required: ["target", "replacement"],
          },
        },
        content: { type: "string", description: "Optional full replacement content (if edits omitted)." },
        dryRun: { type: "boolean", description: "Validate in a staged temp copy without changing edge (default false)." },
        enable: { type: "boolean", description: "Ensure sites-enabled symlink state for sites-available/*.conf." },
        reload: { type: "boolean", description: "Reload edge holyWisp on success (default true)." },
      },
      required: ["file"],
    },
  },
  {
    name: "hw_config_delete",
    description:
      "Safely delete a config file (.conf, .toml, or .env) under edge /etc/holywisp/ (unlinking sites-enabled symlink if applicable), validating with holywisp -t (rolling back on error), reloading live, and logging to audit. Protected core configs require force=true.",
    inputSchema: {
      type: "object",
      properties: {
        file: { type: "string", description: "Relative path under /etc/holywisp/ (e.g. sites-available/custom.conf, custom.env)." },
        purge: { type: "boolean", description: "Remove .prev backup instead of keeping it (default false)." },
        reload: { type: "boolean", description: "Send SIGHUP after deletion (default true)." },
        force: { type: "boolean", description: "Allow deleting protected core config files (default false)." },
      },
      required: ["file"],
    },
  },
  {
    name: "hw_audit",
    description:
      "Read the SSH-secured edge action audit log (/var/log/holywisp/audit.jsonl, 7-day retention), showing server-captured request IP, operator user@hostname, desktop/OS, action, target, and status.",
    inputSchema: {
      type: "object",
      properties: {
        lines: { type: "integer", description: "Max trailing audit entries to return (1-1000, default 50)." },
        action: { type: "string", description: "Case-insensitive substring filter on action name." },
        user: { type: "string", description: "Case-insensitive substring filter on operator username." },
        sinceDays: { type: "integer", description: "Include entries from last N days (default 7)." },
      },
    },
  },
  {
    name: "hw_anomalies",
    description:
      "Scan edge attack/error logs, analyze live wisp.baby telemetry for sudden traffic/session influxes or data inconsistencies, and check host PSI I/O, CPU, memory bogs, disk usage, and SSH/HTTP latency.",
    inputSchema: {
      type: "object",
      properties: {
        since: { type: "string", description: "Journal lookback window (default '15 min ago')." },
        persistAudit: { type: "boolean", description: "Record anomaly report into /var/log/holywisp/audit.jsonl if findings exist (default false)." },
      },
    },
  },
  {
    name: "hw_cloak",
    description:
      "Manage Fracital cloaks (~/src/cloaks-fracital <-> edge:/opt/cloaks-fracital): list workspaces, create a new cloak, build, start local dev server, deploy & enable vhost on edge, or delete.",
    inputSchema: {
      type: "object",
      properties: {
        action: { type: "string", enum: ["list", "create", "build", "dev", "deploy", "delete"], description: "Cloak lifecycle action (default list)." },
        domain: { type: "string", description: "Cloak domain (e.g. catamounthealth.org)." },
        title: { type: "string", description: "For create: page title." },
        build: { type: "boolean", description: "For deploy: build workspace before syncing (default true)." },
        enable: { type: "boolean", description: "For deploy: create/enable cloak-<domain>.conf on edge (default true)." },
        mode: { type: "string", description: "For dev: 'static' (default if astro absent) or 'dev' (astro dev)." },
        port: { type: "integer", description: "For dev: optional local port." },
        deleteLocal: { type: "boolean", description: "For delete: also remove local workspace under ~/src/cloaks-fracital (default false)." },
      },
    },
  },
  {
    name: "hw_domain",
    description:
      "Manage edge domain routing and switch frontends (fracital, vibeos, wispbaby, kewl, fg, abstract, cloak:<domain>, explicit root/proxyPass) across /etc/holywisp/sites-enabled/*.conf.",
    inputSchema: {
      type: "object",
      properties: {
        action: { type: "string", enum: ["list", "add", "switch_frontend", "delete", "verify", "transfer"], description: "Domain routing action (default list)." },
        domain: { type: "string", description: "Hostname to bind, switch, verify, transfer, or remove (e.g. play.example.com)." },
        byod: { type: "boolean", description: "For add: register as dynamic linkroute:v1 BYOD domain instead of editing server_name." },
        toPrincipal: { type: "string", description: "For transfer: target principal name." },
        site: { type: "string", description: "Target existing site config name (without .conf, e.g. fracital, vibeos)." },
        siteName: { type: "string", description: "Optional explicit new config name when adding a standalone domain." },
        frontend: { type: "string", description: "Frontend preset (fracital, vibeos, wispbaby, kewl, fg, abstract, or cloak:<domain>)." },
        root: { type: "string", description: "Explicit static root directory on edge." },
        proxyPass: { type: "string", description: "Explicit upstream proxy_pass URL." },
        preset: { type: "string", description: "Site preset (auto, vite-spa, astro)." },
        coopCoep: { type: "boolean", description: "Add COOP/COEP headers on standalone domain site." },
        dryRun: { type: "boolean", description: "Validate in staging without modifying edge." },
        reload: { type: "boolean", description: "SIGHUP reload holyWisp after validating (default true)." },
        force: { type: "boolean", description: "For delete: force deletion of protected site if sole domain." },
        purge: { type: "boolean", description: "For delete: remove .prev backup." },
      },
    },
  },
  {
    name: "hw_linkbot",
    description:
      "Inspect or reset the Fracital link bot (libhw_fracital_bot.so + libfracital_bot_features.so inside abulxt-edge-wisp.service): status checks mapped .so modules and journal logs; reset triggers SIGHUP module reload or hard service restart.",
    inputSchema: {
      type: "object",
      properties: {
        action: { type: "string", enum: ["status", "reset", "reload"], description: "Link bot action (default status)." },
        hard: { type: "boolean", description: "Use full systemctl restart instead of SIGHUP reload (default false)." },
        lines: { type: "integer", description: "Recent fracital_bot journal lines to return (default 30)." },
      },
    },
  },
  {
    name: "hw_libs_health",
    description:
      "Inspect every .so module in edge /usr/lib/holywisp/apps/, check ABI symbols (hw_app_module_v1 / hw_app_health_v1), verify live /proc/<pid>/maps loaded/stale state, and probe per-library HTTP health endpoints.",
    inputSchema: {
      type: "object",
      properties: {
        checkEndpoints: { type: "boolean", description: "Probe live HTTP health endpoints for mapped libraries (default true)." },
      },
    },
  },
  {
    name: "hw_rbac",
    description:
      "Tiered edge RBAC control plane client (/usr/local/sbin/holywisp-rbac-exec): inspect caller permissions (whoami), manage scoped tenant sites, view filtered logs/stats, reload edge, or grant/revoke delegated tenant users and SSH keys.",
    inputSchema: {
      type: "object",
      properties: {
        action: {
          type: "string",
          enum: [
            "whoami",
            "user_list",
            "user_grant",
            "user_revoke",
            "key_add",
            "key_remove",
            "site_list",
            "site_read",
            "site_upsert",
            "site_delete",
            "site_toggle",
            "domain_list",
            "domain_add",
            "domain_remove",
            "domain_switch",
            "domain_verify",
            "domain_transfer",
            "logs",
            "stats",
            "reload",
          ],
          description: "RBAC operation (default whoami).",
        },
        host: { type: "string", description: "Optional SSH target (e.g. edge or deploy-rhw@172.16.5.10)." },
        identityFile: { type: "string", description: "Optional SSH private key path." },
        domain: { type: "string", description: "Domain name for domain_* actions." },
        byod: { type: "boolean", description: "Register as BYOD domain in linkroute:v1 for domain_add." },
        toPrincipal: { type: "string", description: "Target principal for domain_transfer." },
        principal: { type: "string", description: "Target principal name for user_grant/user_revoke/key_add/key_remove." },
        role: { type: "string", enum: ["admin", "tenant_admin", "tenant", "ci_deploy"], description: "Principal role." },
        sites: { type: "array", items: { type: "string" }, description: "Explicit site names owned by principal." },
        sitePrefixes: { type: "array", items: { type: "string" }, description: "Allowed new site name prefixes." },
        maxSites: { type: "integer", description: "Maximum number of sites principal may create." },
        allowedUpstreams: { type: "array", items: { type: "string" }, description: "Allowed upstream IPs/hosts for proxy_pass." },
        allowedStaticRoots: { type: "array", items: { type: "string" }, description: "Allowed filesystem root prefixes for static sites." },
        allowedDomains: { type: "array", items: { type: "string" }, description: "Allowed server_name patterns." },
        allowCustomDomains: { type: "boolean", description: "Allow unclaimed custom domains (tenant_admin)." },
        permissions: { type: "array", items: { type: "string" }, description: "Explicit permission list." },
        pubkey: { type: "string", description: "SSH public key line for user_grant or key_add." },
        keyId: { type: "string", description: "Key ID for key_add or key_remove." },
        site: { type: "string", description: "Site name (without .conf)." },
        content: { type: "string", description: "Full server{} site config for site_upsert." },
        serverNames: { type: "array", items: { type: "string" }, description: "Domain names for structured site_upsert." },
        proxyPass: { type: "string", description: "Upstream URL for structured site_upsert." },
        root: { type: "string", description: "Static root for structured site_upsert." },
        preset: { type: "string", description: "Static preset (auto, vite-spa, astro)." },
        enabled: { type: "boolean", description: "Enable/disable flag for site_toggle." },
        enable: { type: "boolean", description: "Enable after site_upsert (default true)." },
        reload: { type: "boolean", description: "SIGHUP reload holyWisp after change (default true)." },
        dryRun: { type: "boolean", description: "Validate without saving." },
        purge: { type: "boolean", description: "Remove .prev backup on delete." },
        lines: { type: "integer", description: "Journal lines to return for logs (default 80)." },
      },
    },
  },
  {
    name: "hw_npm_browse",
    description:
      "Browse the holyWisp npm registry catalog (default https://pm.eli.gift) as a table showing package, latest, nightly, [VERIFIED] badge, size, and updated date.",
    inputSchema: {
      type: "object",
      properties: {
        registry: { type: "string", description: `Registry URL (default ${DEFAULT_NPM_REGISTRY}).` },
        width: { type: "integer", description: "Table width in columns (default 100)." },
      },
    },
  },
  {
    name: "hw_npm_info",
    description: "Fetch metadata, dist-tags, and versions for a package in the holyWisp npm registry.",
    inputSchema: {
      type: "object",
      required: ["name"],
      properties: {
        name: { type: "string", description: "Package name (e.g. @holywisp/core, holywisp, or js2wasm@0.1.0)." },
        version: { type: "string", description: "Optional version or dist-tag (e.g. 0.1.0 or latest)." },
        registry: { type: "string", description: `Registry URL (default ${DEFAULT_NPM_REGISTRY}).` },
      },
    },
  },
  {
    name: "hw_npm_search",
    description: "Search packages in the holyWisp npm registry.",
    inputSchema: {
      type: "object",
      required: ["query"],
      properties: {
        query: { type: "string", description: "Search query text." },
        size: { type: "integer", description: "Maximum number of results (default 20)." },
        registry: { type: "string", description: `Registry URL (default ${DEFAULT_NPM_REGISTRY}).` },
      },
    },
  },
  {
    name: "hw_npm_publish",
    description:
      "Publish a package directory to pm.eli.gift and optionally https://registry.npmjs.org (dual-publish via registries/alsoNpmjs/registry='both') using ~/.npmrc scoped auth and optional npm-otp 2FA.",
    inputSchema: {
      type: "object",
      properties: {
        dir: { type: "string", description: "Package directory containing package.json (default cwd)." },
        registry: {
          type: "string",
          description: `Registry URL or alias ('pm', 'npmjs', 'both'; default ${DEFAULT_NPM_REGISTRY}).`,
        },
        registries: {
          type: "array",
          items: { type: "string" },
          description: "Explicit list of target registries (e.g. ['https://pm.eli.gift', 'https://registry.npmjs.org']).",
        },
        alsoNpmjs: {
          type: "boolean",
          description: `Also publish to ${NPMJS_REGISTRY} alongside the primary registry (default false).`,
        },
        otp: { type: "string", description: "Optional 6-digit 2FA OTP sent in the npm-otp header." },
        access: { type: "string", enum: ["public", "restricted"], description: "Package access level." },
        tag: { type: "string", description: "Dist-tag to assign (default nightly)." },
        nightly: { type: "boolean", description: "Compute nightly version string (default true)." },
        dryRun: { type: "boolean", description: "Compute version and target URL without publishing (default false)." },
      },
    },
  },
  {
    name: "hw_npm_whoami",
    description: "Check authenticated npm username and ~/.npmrc credential resolution for pm.eli.gift or registry.npmjs.org.",
    inputSchema: {
      type: "object",
      properties: {
        registry: { type: "string", description: `Registry URL or alias ('pm', 'npmjs'; default ${NPMJS_REGISTRY}).` },
      },
    },
  },
  {
    name: "hw_npm_login",
    description: "Sign in to registry.npmjs.org or pm.eli.gift (token verify, CouchDB user/pass+OTP, or /-/v1/login web flow) and persist credentials to ~/.npmrc (0600).",
    inputSchema: {
      type: "object",
      properties: {
        registry: { type: "string", description: `Registry URL or alias ('pm', 'npmjs'; default ${NPMJS_REGISTRY}).` },
        token: { type: "string", description: "Existing automation/granular token to verify and save to ~/.npmrc." },
        username: { type: "string", description: "Registry username for CouchDB login." },
        password: { type: "string", description: "Registry password for CouchDB login." },
        otp: { type: "string", description: "Optional 2FA OTP sent via npm-otp header." },
        persist: { type: "boolean", description: "Write verified token to ~/.npmrc (default true)." },
      },
    },
  },
  {
    name: "hw_npm_logout",
    description: "Revoke the stored bearer token (DELETE /-/user/token/<tok>) and remove scoped auth lines for the target registry from ~/.npmrc (0600).",
    inputSchema: {
      type: "object",
      properties: {
        registry: { type: "string", description: `Registry URL or alias ('pm', 'npmjs'; default ${NPMJS_REGISTRY}).` },
      },
    },
  },
  {
    name: "hw_npm_sync",
    description:
      "Scan consumer repos for dependencies published in the holyWisp npm registry and report or apply updates.",
    inputSchema: {
      type: "object",
      properties: {
        registry: { type: "string", description: `Registry URL (default ${DEFAULT_NPM_REGISTRY}).` },
        channel: { type: "string", enum: ["latest", "nightly"], description: "Target dist-tag channel (default latest)." },
        roots: { type: "array", items: { type: "string" }, description: "Optional override list of consumer repo paths." },
        dryRun: { type: "boolean", description: "Preview updates without modifying package.json (default true)." },
        apply: { type: "boolean", description: "Write updates when dryRun is false (default false)." },
      },
    },
  },
  {
    name: "hw_cf_status",
    description:
      "Check Cloudflare credential source, OAuth refresh state, and API zone connectivity (uses native C11 `holywisp cf status` when available).",
    inputSchema: {
      type: "object",
      properties: {},
    },
  },
  {
    name: "hw_cf_pages",
    description:
      "Deploy any static directory directly to Cloudflare Pages via native C11 `holywisp cf pages` (BLAKE3 dedup + multipart upload, bypassing wrangler and Node.js).",
    inputSchema: {
      type: "object",
      required: ["dir", "project"],
      properties: {
        dir: { type: "string", description: "Directory of static files to deploy." },
        project: { type: "string", description: "Cloudflare Pages project name (e.g. pm-eli-gift)." },
        domain: { type: "string", description: "Optional custom domain to attach (e.g. pm.eli.gift)." },
        accountId: { type: "string", description: "Optional Cloudflare account ID override." },
        branch: { type: "string", description: "Production branch name (default main)." },
        dryRun: { type: "boolean", description: "Hash and build manifest without uploading (default false)." },
      },
    },
  },
  {
    name: "hw_pm_list",
    description:
      "List packages on https://pm.eli.gift/ with version, tarball size, visibility, site deployedAt, and per-package last-deployed timestamp/age (prefers native C11 `holywisp pm list`).",
    inputSchema: {
      type: "object",
      properties: {
        registry: { type: "string", description: `Registry URL (default ${DEFAULT_NPM_REGISTRY}).` },
      },
    },
  },
  {
    name: "hw_pm_deploy",
    description:
      "Build, verify, and deploy https://pm.eli.gift/ end-to-end in pure C11 via `holywisp pm-deploy` (pm-build -> pm-verify -> Cloudflare Pages deploy -> cleanup).",
    inputSchema: {
      type: "object",
      properties: {
        outDir: { type: "string", description: "Optional scratch build directory (default /tmp/pm-pages-dist)." },
        dryRun: { type: "boolean", description: "Build and verify without uploading to Cloudflare Pages (default false)." },
      },
    },
  },
  {
    name: "hw_cf_deploy",
    description:
      "Deploy a Cloudflare Worker directly via Cloudflare REST APIs (bypasses wrangler): strips TS, ensures R2 buckets, uploads ESM multipart bundle, and binds custom domains/routes.",
    inputSchema: {
      type: "object",
      properties: {
        configPath: { type: "string", description: "Path to wrangler.toml (default edge/pm-cdn/wrangler.toml)." },
        dir: { type: "string", description: "Directory containing wrangler.toml." },
        accountId: { type: "string", description: "Optional Cloudflare account ID override." },
        dryRun: { type: "boolean", description: "Preview metadata, bindings, and routes without uploading (default false)." },
      },
    },
  },
  {
    name: "hw_cf_dns",
    description:
      "Inspect Cloudflare zones/DNS records, list .cfargotunnel.com tunnel CNAMEs, or upsert a DNS record via the Cloudflare REST API.",
    inputSchema: {
      type: "object",
      properties: {
        action: { type: "string", enum: ["zones", "list", "tunnels", "upsert"], description: "DNS action (default list)." },
        zoneId: { type: "string", description: "Cloudflare zone ID (resolved from name if omitted)." },
        type: { type: "string", description: "DNS record type (A, AAAA, CNAME, TXT, etc.)." },
        name: { type: "string", description: "DNS record hostname." },
        content: { type: "string", description: "DNS record content (IP or target hostname) for upsert." },
        proxied: { type: "boolean", description: "Whether Cloudflare proxies the record (default true)." },
        ttl: { type: "integer", description: "TTL in seconds (1 = auto)." },
      },
    },
  },
  {
    name: "hw_cf_sync_creds",
    description:
      "Resolve/refresh local Cloudflare credentials and copy them to edge:/etc/holywisp/cloudflare.toml (0640 root:abulxt-wisp).",
    inputSchema: {
      type: "object",
      properties: {
        dryRun: { type: "boolean", description: "Preview sync without writing to edge (default false)." },
        host: { type: "string", description: "Target SSH host (default edge)." },
      },
    },
  },
  {
    name: "hw_cf_cutover",
    description:
      "Cut over a .cfargotunnel.com CNAME hostname to a direct A record pointing to edge (91.199.82.174), deleting the old tunnel CNAME only after the A record upsert succeeds.",
    inputSchema: {
      type: "object",
      required: ["hostname"],
      properties: {
        hostname: { type: "string", description: "Hostname to cut over from tunnel CNAME to direct A record." },
        edgeIp: { type: "string", description: `Target edge IPv4 address (default ${DEFAULT_EDGE_IP}).` },
        proxied: { type: "boolean", description: "Whether Cloudflare proxies the A record (default true)." },
        dryRun: { type: "boolean", description: "Preview cutover without modifying DNS (default false)." },
      },
    },
  },
];

export async function executeTool(name, args = {}, ctx = {}) {
  const { devManager, jobManager, progressToken = null } = ctx;

  switch (name) {
    case "hw_list": {
      const res = await listBackboneServices({
        includeLocal: args.includeLocal ?? true,
        includeRemote: args.includeRemote ?? true,
        devManager,
      });
      return {
        data: res,
        content: [
          {
            type: "text",
            text: `${res.table}\n\n${JSON.stringify({ ok: res.ok, count: res.count, remoteError: res.remoteError, serverUptime: res.serverUptime, rows: res.rows }, null, 2)}`,
          },
        ],
      };
    }
    case "hw_stats": {
      const res = await fetchWispStats({
        url: args.url || "https://wisp.baby/live",
        localPort: args.localPort ?? null,
      });
      return {
        data: res,
        content: [{ type: "text", text: res.ok ? `${res.formatted}\n\n${JSON.stringify(res.data, null, 2)}` : JSON.stringify(res, null, 2) }],
      };
    }
    case "hw_graph": {
      const mode = args.mode || "all";
      const win = args.window || "10m";
      const res = await fetchGraphData({
        mode,
        window: win,
        url: args.url || "https://wisp.baby/live",
      });
      const rendered = res.ok
        ? renderGraphDashboard(res, {
            mode,
            window: win,
            width: args.width ?? 120,
            height: args.height ?? 32,
            color: false,
          })
        : "";
      return {
        data: { ...res, formatted: rendered },
        content: [{ type: "text", text: res.ok ? `${rendered}\n\n${JSON.stringify({ ...res, traffic: { ...res.traffic, seriesMbps: undefined } }, null, 2)}` : JSON.stringify(res, null, 2) }],
      };
    }
    case "hw_filter_check": {
      const res = await checkFilterUrl({
        url: args.url,
        vendor: args.vendor || "all",
        nocache: Boolean(args.nocache),
        showms: args.showms ?? true,
        expanded: Boolean(args.expanded),
        format: args.format || "json",
      });
      const text =
        res.ok && (args.format || "json") === "json"
          ? `${renderFilterCheck(res.data, { color: false, width: 110 })}\n\n${JSON.stringify(res.data, null, 2)}`
          : JSON.stringify(res.ok ? res.data : res, null, 2);
      return { data: res, content: [{ type: "text", text }] };
    }
    case "hw_filter_bulkcheck": {
      const res = await bulkCheckFilterUrls({
        urls: args.urls,
        page: args.page ?? 1,
        pageSize: args.pageSize ?? 5,
        nocache: Boolean(args.nocache),
        showms: args.showms ?? true,
        expanded: Boolean(args.expanded),
        format: args.format || "json",
      });
      const text =
        res.ok && (args.format || "json") === "json"
          ? `${renderFilterBulkCheck(res.data, { color: false, width: 110 })}\n\n${JSON.stringify(res.data, null, 2)}`
          : JSON.stringify(res.ok ? res.data : res, null, 2);
      return { data: res, content: [{ type: "text", text }] };
    }
    case "hw_filter_vendors": {
      const res = await fetchFilterVendors();
      const text = res.ok
        ? `${renderFilterVendors(res.data, { color: false, width: 110 })}\n\n${JSON.stringify(res.data, null, 2)}`
        : JSON.stringify(res, null, 2);
      return { data: res, content: [{ type: "text", text }] };
    }
    case "hw_services_list":
      return { data: listAllServicesSummary() };
    case "hw_edge_status":
      return { data: await edgeStatus(args) };
    case "hw_service_control":
      return { data: await serviceControl(args) };
    case "hw_service_add":
      return { data: await serviceAdd(args) };
    case "hw_service_delete":
      return { data: await serviceDelete(args) };
    case "hw_edge_reload":
      return { data: await edgeReload(args) };
    case "hw_site_toggle":
      return { data: await siteToggle(args) };
    case "hw_config_test":
      return { data: await configTest(args) };
    case "hw_config_read":
      return { data: await configRead(args) };
    case "hw_config_apply":
      return { data: await configApply(args) };
    case "hw_config_edit":
      return { data: await configEdit(args) };
    case "hw_config_delete":
      return { data: await configDelete(args) };
    case "hw_audit": {
      const res = await readEdgeAudit(args);
      return {
        data: res,
        content: [
          {
            type: "text",
            text: res.ok
              ? `${res.table}\n\n${JSON.stringify({ ok: true, auditFile: res.auditFile, totalMatched: res.totalMatched, entries: res.entries }, null, 2)}`
              : JSON.stringify(res, null, 2),
          },
        ],
      };
    }
    case "hw_anomalies": {
      const res = await scanBackboneAnomalies(args);
      return {
        data: res,
        content: [{ type: "text", text: `${res.formatted}\n\n${JSON.stringify({ ...res, formatted: undefined }, null, 2)}` }],
      };
    }
    case "hw_cloak":
      return { data: await manageCloaks(args, devManager) };
    case "hw_domain":
      return { data: await manageDomains(args) };
    case "hw_linkbot":
      return { data: await manageLinkBot(args) };
    case "hw_libs_health": {
      const res = await inspectLoadedLibsHealth(args);
      return {
        data: res,
        content: [
          {
            type: "text",
            text: res.ok
              ? `${res.table}\n\n${JSON.stringify({ ok: true, host: res.host, mainPid: res.mainPid, count: res.count, unhealthyCount: res.unhealthyCount, libs: res.libs }, null, 2)}`
              : JSON.stringify(res, null, 2),
          },
        ],
      };
    }
    case "hw_build":
      return {
        data: await runProjectBuild({
          project: args.project,
          repoPath: args.worktreePath,
          mode: args.mode,
          offloadHost: args.offloadHost || null,
        }),
      };
    case "hw_test":
      return {
        data: await runSingleTest({
          project: args.project || null,
          repoPath: args.worktreePath || null,
          suite: args.suite || "default",
          filter: args.filter || null,
          accelerated: Boolean(args.accelerated),
          parallel: args.parallel ?? null,
        }),
      };
    case "hw_test_list":
      return { data: discoverSuites({ project: args.project || null, repoPath: args.repoPath || null }) };
    case "hw_test_suite": {
      const res = await runTestSuite({
        suite: args.suite || "quick",
        targets: args.targets || null,
        concurrency: args.concurrency ?? 2,
        failFast: Boolean(args.failFast),
        jobManager,
        progressToken,
        callbackAgent: args.callbackAgent || null,
        callbackUrl: args.callbackUrl || null,
        asyncMode: Boolean(args.async),
      });
      return {
        data: res,
        content: res.table
          ? [{ type: "text", text: `${res.table}\n\n${JSON.stringify({ ...res, table: undefined }, null, 2)}` }]
          : undefined,
      };
    }
    case "hw_deploy":
      return {
        data: await deploySingleCall({
          target: args.target,
          mode: args.mode,
          domain: args.domain,
          worktreePath: args.worktreePath,
          build: args.build ?? !Boolean(args.dryRun),
          offloadHost: args.offloadHost || null,
          test: Boolean(args.test),
          testTier: args.testTier || "default",
          checkConfig: Boolean(args.checkConfig),
          dryRun: Boolean(args.dryRun),
          autoRollback: args.autoRollback ?? true,
          callbackAgent: args.callbackAgent || null,
          callbackUrl: args.callbackUrl || null,
          callbackOnStage: Boolean(args.callbackOnStage),
          asyncMode: Boolean(args.async),
          waitMs: args.waitMs ?? null,
          jobManager,
          progressToken,
        }),
      };
    case "hw_verify":
      return {
        data: await runVerify({
          target: args.target,
          worktreePath: args.worktreePath || null,
          steps: args.steps || null,
          fix: Boolean(args.fix),
          failFast: args.failFast ?? true,
          useEstrogen: args.useEstrogen ?? true,
          dryRun: Boolean(args.dryRun),
          timeoutMs: args.timeoutMs ?? 300_000,
        }),
      };
    case "hw_ship":
      return {
        data: await runShip({
          target: args.target,
          mode: args.mode,
          domain: args.domain || null,
          worktreePath: args.worktreePath || null,
          steps: args.steps || null,
          fix: Boolean(args.fix),
          skipVerify: Boolean(args.skipVerify),
          syncRemoteWorker: args.syncRemoteWorker ?? null,
          reloadEdge: args.reloadEdge ?? true,
          verifyHealth: args.verifyHealth ?? true,
          autoRollback: args.autoRollback ?? true,
          useEstrogen: args.useEstrogen ?? true,
          offloadHost: args.offloadHost || null,
          dryRun: Boolean(args.dryRun),
          asyncMode: Boolean(args.async),
          waitMs: args.waitMs ?? null,
          callbackAgent: args.callbackAgent || null,
          callbackUrl: args.callbackUrl || null,
          jobManager,
          progressToken,
        }),
      };
    case "hw_deploy_status": {
      const job = jobManager.getJob(args.jobId, args.logLines ?? 50);
      if (!job) return { data: { ok: false, error: `Unknown jobId '${args.jobId}'` } };
      return { data: { ok: true, ...job } };
    }
    case "hw_deploy_list":
      return { data: { ok: true, jobs: jobManager.listJobs(args.limit ?? 20) } };
    case "hw_deploy_rollback":
      return { data: await rollbackTarget(args) };
    case "hw_dev_start":
      return { data: await devManager.start(args) };
    case "hw_dev_stop":
      return { data: await devManager.stop(args.id) };
    case "hw_dev_restart":
      return { data: await devManager.restart(args) };
    case "hw_dev_list":
      return { data: { ok: true, servers: devManager.list({ includeStopped: Boolean(args.includeStopped) }) } };
    case "hw_dev_logs":
      return { data: devManager.logs(args) };
    case "hw_worktree_list":
      return { data: await listWorktrees({ project: args.project, repoPath: args.repoPath, devManager }) };
    case "hw_worktree_create":
      return { data: await createWorktree(args) };
    case "hw_worktree_status":
      return { data: await inspectWorktreeState(args.path) };
    case "hw_worktree_sync":
      return { data: await syncWorktree(args) };
    case "hw_worktree_cleanup":
      return { data: await cleanupWorktree({ ...args, devManager }) };
    case "hw_logs":
      return { data: await pullServiceLogs({ ...args, devManager }) };
    case "hw_runtime_api":
      return { data: await queryRuntimeApi(args) };
    case "hw_diagnose_error":
      return { data: parseDiagnostics(args.output, { category: args.category }) };
    case "hw_rbac": {
      const action = args.action || "whoami";
      const opts = { host: args.host || null, identityFile: args.identityFile || null };
      switch (action) {
        case "whoami":
          return { data: await rbacWhoami(opts) };
        case "user_list":
          return { data: await rbacUserList(opts) };
        case "user_grant":
          return { data: await rbacUserGrant({ ...args, ...opts }) };
        case "user_revoke":
          return { data: await rbacUserRevoke({ ...args, ...opts }) };
        case "key_add":
          return { data: await rbacKeyAdd({ ...args, ...opts }) };
        case "key_remove":
          return { data: await rbacKeyRemove({ ...args, ...opts }) };
        case "site_list":
          return { data: await rbacSiteList(opts) };
        case "site_read":
          return { data: await rbacSiteRead({ ...args, ...opts }) };
        case "site_upsert":
          return { data: await rbacSiteUpsert({ ...args, ...opts }) };
        case "site_delete":
          return { data: await rbacSiteDelete({ ...args, ...opts }) };
        case "site_toggle":
          return { data: await rbacSiteToggle({ ...args, ...opts }) };
        case "domain_list":
          return { data: await rbacDomainList(opts) };
        case "domain_add":
          return { data: await rbacDomainAdd({ ...args, ...opts }) };
        case "domain_remove":
          return { data: await rbacDomainRemove({ ...args, ...opts }) };
        case "domain_switch":
          return { data: await rbacDomainSwitch({ ...args, ...opts }) };
        case "domain_verify":
          return { data: await rbacDomainVerify({ ...args, ...opts }) };
        case "domain_transfer":
          return { data: await rbacDomainTransfer({ ...args, ...opts }) };
        case "logs":
          return { data: await rbacLogs({ ...args, ...opts }) };
        case "stats":
          return { data: await rbacStats(opts) };
        case "reload":
          return { data: await rbacReload(opts) };
        default:
          throw new Error(`Unknown hw_rbac action: ${action}`);
      }
    }
    case "hw_npm_browse": {
      const res = await fetchRegistryCatalog({
        registry: args.registry || DEFAULT_NPM_REGISTRY,
        fetchImpl: ctx.fetchImpl || globalThis.fetch,
      });
      const table = res.ok ? renderRegistryBrowseTable(res, { width: args.width ?? 100, color: false }) : "";
      return {
        data: { ...res, formatted: table },
        content: [
          {
            type: "text",
            text: res.ok ? `${table}\n\n${JSON.stringify(res, null, 2)}` : JSON.stringify(res, null, 2),
          },
        ],
      };
    }
    case "hw_npm_info": {
      const res = await fetchPackageInfo(args.name, {
        registry: args.registry || DEFAULT_NPM_REGISTRY,
        version: args.version,
        fetchImpl: ctx.fetchImpl || globalThis.fetch,
      });
      return { data: res };
    }
    case "hw_npm_search": {
      const res = await searchRegistry(args.query, {
        registry: args.registry || DEFAULT_NPM_REGISTRY,
        size: args.size ?? 20,
        fetchImpl: ctx.fetchImpl || globalThis.fetch,
      });
      return { data: res };
    }
    case "hw_npm_publish": {
      const res = await publishPackage({
        dir: args.dir || process.cwd(),
        registry: args.registry || DEFAULT_NPM_REGISTRY,
        registries: Array.isArray(args.registries) ? args.registries : undefined,
        alsoNpmjs: Boolean(args.alsoNpmjs),
        otp: args.otp || null,
        access: args.access || null,
        tag: args.tag || "nightly",
        nightly: args.nightly ?? true,
        dryRun: Boolean(args.dryRun),
        fetchImpl: ctx.fetchImpl || globalThis.fetch,
      });
      return { data: res };
    }
    case "hw_npm_whoami": {
      const res = await npmWhoami({
        registry: args.registry || NPMJS_REGISTRY,
        fetchImpl: ctx.fetchImpl || globalThis.fetch,
      });
      return { data: res };
    }
    case "hw_npm_login": {
      const res = await npmLogin({
        registry: args.registry || NPMJS_REGISTRY,
        token: args.token || null,
        username: args.username || null,
        password: args.password || null,
        otp: args.otp || null,
        persist: args.persist ?? true,
        fetchImpl: ctx.fetchImpl || globalThis.fetch,
      });
      return { data: res };
    }
    case "hw_npm_logout": {
      const res = await npmLogout({
        registry: args.registry || NPMJS_REGISTRY,
        fetchImpl: ctx.fetchImpl || globalThis.fetch,
      });
      return { data: res };
    }
    case "hw_npm_sync": {
      const res = await syncConsumers({
        registry: args.registry || DEFAULT_NPM_REGISTRY,
        channel: args.channel || "latest",
        roots: args.roots,
        dryRun: args.dryRun ?? true,
        apply: Boolean(args.apply),
        fetchImpl: ctx.fetchImpl || globalThis.fetch,
      });
      return { data: res };
    }
    case "hw_cf_status": {
      const started = Date.now();
      const nativeBin = !ctx.fetchImpl ? findNativeHolywispBin() : null;
      if (nativeBin) {
        const res = await runCommand(nativeBin, ["cf", "status"], { timeoutMs: 20_000 });
        const parsed = parseTrailingJson(res.stdout);
        if (parsed) {
          return { data: { ...parsed, durationMs: Date.now() - started } };
        }
        if (!res.ok) {
          return { data: { ok: false, engine: "c11", error: (res.stderr || res.stdout).trim(), durationMs: Date.now() - started } };
        }
      }
      const res = await getCloudflareStatus({ fetchImpl: ctx.fetchImpl || globalThis.fetch });
      return { data: { ...res, engine: "js", durationMs: Date.now() - started } };
    }
    case "hw_cf_pages": {
      if (!args.dir || !args.project) {
        throw new Error("hw_cf_pages requires 'dir' and 'project'");
      }
      const started = Date.now();
      const nativeBin = !ctx.fetchImpl ? findNativeHolywispBin() : null;
      if (nativeBin) {
        const argv = ["cf", "pages", String(args.dir), "--project", String(args.project)];
        if (args.domain) argv.push("--domain", String(args.domain));
        if (args.accountId) argv.push("--account", String(args.accountId));
        if (args.branch) argv.push("--branch", String(args.branch));
        if (args.dryRun) argv.push("--dry-run");
        const res = await runCommand(nativeBin, argv, { timeoutMs: 180_000 });
        const parsed = parseTrailingJson(res.stdout);
        if (parsed) {
          return { data: { ...parsed, durationMs: Date.now() - started } };
        }
        return {
          data: {
            ok: res.ok,
            engine: "c11",
            error: (res.stderr || res.stdout).trim(),
            durationMs: Date.now() - started,
          },
        };
      }
      const res = await deployPages({
        dir: args.dir,
        projectName: args.project,
        customDomain: args.domain || null,
        accountId: args.accountId || null,
        branch: args.branch || "main",
        dryRun: Boolean(args.dryRun),
        fetchImpl: ctx.fetchImpl || globalThis.fetch,
      });
      return { data: { ...res, engine: "js", durationMs: Date.now() - started } };
    }
    case "hw_pm_list": {
      const started = Date.now();
      const nativeBin = !ctx.fetchImpl && !args.registry ? findNativeHolywispBin() : null;
      if (nativeBin) {
        const res = await runCommand(nativeBin, ["pm", "list", "--json"], { timeoutMs: 20_000 });
        const parsed = parseTrailingJson(res.stdout);
        if (parsed) {
          return {
            data: {
              ok: true,
              engine: "c11",
              ...parsed,
              table: renderRegistryBrowseTable(parsed, { width: 110, color: false }),
              durationMs: Date.now() - started,
            },
          };
        }
      }
      const res = await fetchRegistryCatalog({
        registry: args.registry || DEFAULT_NPM_REGISTRY,
        fetchImpl: ctx.fetchImpl || globalThis.fetch,
      });
      return {
        data: {
          ...res,
          engine: "js",
          table: renderRegistryBrowseTable(res, { width: 110, color: false }),
          durationMs: Date.now() - started,
        },
      };
    }
    case "hw_pm_deploy": {
      const started = Date.now();
      const nativeBin = findNativeHolywispBin();
      if (!nativeBin) {
        throw new Error("hw_pm_deploy requires native holywisp binary");
      }
      const argv = ["pm-deploy"];
      if (args.outDir) argv.push(String(args.outDir));
      if (args.dryRun) argv.push("--dry-run");
      const res = await runCommand(nativeBin, argv, { timeoutMs: 180_000 });
      const parsed = parseTrailingJson(res.stdout);
      if (parsed) {
        return { data: { ...parsed, durationMs: Date.now() - started } };
      }
      return {
        data: {
          ok: res.ok,
          engine: "c11",
          stdout: res.stdout.trim(),
          error: res.stderr.trim() || undefined,
          durationMs: Date.now() - started,
        },
      };
    }
    case "hw_cf_deploy": {
      const res = await deployWorker({
        configPath: args.configPath || null,
        dir: args.dir || null,
        accountId: args.accountId || null,
        dryRun: Boolean(args.dryRun),
        fetchImpl: ctx.fetchImpl || globalThis.fetch,
      });
      return { data: res };
    }
    case "hw_cf_dns": {
      const action = args.action || "list";
      if (action === "upsert" && (!args.name || !args.content)) {
        throw new Error("hw_cf_dns upsert requires 'name' and 'content'");
      }
      const started = Date.now();
      const nativeBin = !ctx.fetchImpl ? findNativeHolywispBin() : null;
      if (nativeBin) {
        const argv = ["cf", "dns", action];
        if (action === "upsert") {
          argv.push("--name", String(args.name), "--content", String(args.content));
          if (args.type) argv.push("--type", String(args.type));
          if (args.proxied === false) argv.push("--no-proxy");
          if (args.ttl !== undefined) argv.push("--ttl", String(args.ttl));
          if (args.zoneId) argv.push("--zone", String(args.zoneId));
        } else if (action === "list") {
          if (args.zoneId) argv.push("--zone", String(args.zoneId));
          if (args.name) argv.push("--name", String(args.name));
          if (args.type) argv.push("--type", String(args.type));
        }
        const res = await runCommand(nativeBin, argv, { timeoutMs: 30_000 });
        const parsed = parseTrailingJson(res.stdout);
        if (parsed) {
          return { data: { ...parsed, durationMs: Date.now() - started } };
        }
        if (!res.ok) {
          return { data: { ok: false, engine: "c11", error: (res.stderr || res.stdout).trim(), durationMs: Date.now() - started } };
        }
      }
      const fetchImpl = ctx.fetchImpl || globalThis.fetch;
      if (action === "zones") {
        return { data: { ...(await listZones({ fetchImpl })), engine: "js", durationMs: Date.now() - started } };
      }
      if (action === "tunnels") {
        return { data: { ...(await listTunnelDnsRecords({ fetchImpl })), engine: "js", durationMs: Date.now() - started } };
      }
      if (action === "upsert") {
        const zoneId = args.zoneId || (await findZoneForHostname(args.name, { fetchImpl })).id;
        return {
          data: {
            ...(await upsertDnsRecord(
              zoneId,
              {
                type: args.type || "A",
                name: args.name,
                content: args.content,
                proxied: args.proxied ?? true,
                ttl: args.ttl ?? 1,
              },
              { fetchImpl },
            )),
            engine: "js",
            durationMs: Date.now() - started,
          },
        };
      }
      const zoneId = args.zoneId || (args.name ? (await findZoneForHostname(args.name, { fetchImpl })).id : null);
      if (!zoneId) {
        const zRes = await listZones({ fetchImpl });
        return { data: { ...zRes, engine: "js", durationMs: Date.now() - started } };
      }
      return {
        data: {
          ...(await listDnsRecords(zoneId, { type: args.type || null, name: args.name || null, fetchImpl })),
          engine: "js",
          durationMs: Date.now() - started,
        },
      };
    }
    case "hw_cf_sync_creds": {
      const started = Date.now();
      const nativeBin = !ctx.fetchImpl ? findNativeHolywispBin() : null;
      if (nativeBin) {
        const argv = ["cf", "sync-creds"];
        if (args.host) argv.push("--host", String(args.host));
        if (args.dryRun) argv.push("--dry-run");
        const res = await runCommand(nativeBin, argv, { timeoutMs: 30_000 });
        const parsed = parseTrailingJson(res.stdout);
        if (parsed) {
          return { data: { ...parsed, durationMs: Date.now() - started } };
        }
        if (!res.ok) {
          return { data: { ok: false, engine: "c11", error: (res.stderr || res.stdout).trim(), durationMs: Date.now() - started } };
        }
      }
      const res = await syncCredsToEdge({
        dryRun: Boolean(args.dryRun),
        ...(args.host ? { host: args.host } : {}),
        fetchImpl: ctx.fetchImpl || globalThis.fetch,
      });
      return { data: { ...res, engine: "js", durationMs: Date.now() - started } };
    }
    case "hw_cf_cutover": {
      const started = Date.now();
      const nativeBin = !ctx.fetchImpl ? findNativeHolywispBin() : null;
      if (nativeBin && args.hostname) {
        const argv = ["cf", "cutover", String(args.hostname)];
        if (args.edgeIp) argv.push("--edge-ip", String(args.edgeIp));
        if (args.proxied === false) argv.push("--no-proxy");
        if (args.dryRun) argv.push("--dry-run");
        const res = await runCommand(nativeBin, argv, { timeoutMs: 60_000 });
        const parsed = parseTrailingJson(res.stdout);
        if (parsed) {
          return { data: { ...parsed, durationMs: Date.now() - started } };
        }
        if (!res.ok) {
          return { data: { ok: false, engine: "c11", error: (res.stderr || res.stdout).trim(), durationMs: Date.now() - started } };
        }
      }
      const res = await cutoverTunnelToDirectEdge({
        hostname: args.hostname,
        edgeIp: args.edgeIp || DEFAULT_EDGE_IP,
        proxied: args.proxied ?? true,
        dryRun: Boolean(args.dryRun),
        fetchImpl: ctx.fetchImpl || globalThis.fetch,
      });
      return { data: { ...res, engine: "js", durationMs: Date.now() - started } };
    }
    default:
      if (typeof name === "string" && name.startsWith("captcha_")) return (await import("./captcha/server.mjs")).executeCaptchaTool(name, args, ctx);
      if (typeof name === "string" && name.startsWith("roblox_api_")) return (await import("./roblox-api/server.mjs")).executeRobloxApiTool(name, args, ctx);
      throw new Error(`Unknown tool: ${name}`);
  }
}

export function createRuntime(notifyFn) {
  const devManager = new DevServerManager();
  const jobManager = new JobManager(notifyFn);
  return { devManager, jobManager };
}

export async function handleRpcMessage(msg, runtime) {
  if (!msg || typeof msg !== "object") return null;
  const { id, method, params } = msg;

  if (method === "notifications/initialized" || method === "notifications/cancelled") {
    return null;
  }

  if (method === "initialize") {
    return {
      jsonrpc: "2.0",
      id,
      result: {
        protocolVersion: PROTOCOL_VERSION,
        capabilities: {
          tools: {},
          logging: {},
        },
        serverInfo: SERVER_INFO,
      },
    };
  }

  if (method === "ping") {
    return { jsonrpc: "2.0", id, result: {} };
  }

  if (method === "tools/list") {
    return {
      jsonrpc: "2.0",
      id,
      result: { tools: HOLYWISP_TOOLS },
    };
  }

  if (method === "tools/call") {
    const toolName = params?.name;
    const toolArgs = params?.arguments || {};
    const progressToken = params?._meta?.progressToken ?? null;
    try {
      const out = await executeTool(toolName, toolArgs, {
        ...runtime,
        progressToken,
      });
      const content = out.content || [{ type: "text", text: JSON.stringify(out.data, null, 2) }];
      const isErr = out.data && out.data.ok === false;
      const NOTIFY_TOOLS = new Set([
        "hw_ship",
        "hw_deploy",
        "hw_deploy_rollback",
        "hw_service_control",
        "hw_service_add",
        "hw_service_delete",
        "hw_site_toggle",
        "hw_edge_reload",
        "hw_config_apply",
        "hw_config_edit",
        "hw_config_delete",
        "hw_cloak",
        "hw_domain",
        "hw_linkbot",
        "hw_npm_publish",
        "hw_cf_deploy",
        "hw_cf_pages",
        "hw_pm_deploy",
        "hw_cf_dns",
        "hw_cf_cutover",
        "hw_cf_sync_creds",
      ]);
      if (!isErr && !toolArgs.dryRun && NOTIFY_TOOLS.has(toolName)) {
        const skipReadOnly =
          (toolName === "hw_service_control" && toolArgs.action === "status") ||
          (toolName === "hw_cf_dns" && toolArgs.action !== "upsert") ||
          (toolName === "hw_cloak" && (!toolArgs.action || toolArgs.action === "list")) ||
          (toolName === "hw_domain" && (!toolArgs.action || toolArgs.action === "list"));
        if (!skipReadOnly) {
          const detail =
            toolArgs.project ||
            toolArgs.service ||
            toolArgs.name ||
            toolArgs.hostname ||
            toolArgs.target ||
            toolArgs.domain ||
            toolArgs.action ||
            "updated";
          notifyLilXan(toolName, String(detail), { dryRun: Boolean(toolArgs.dryRun) });
        }
      }
      return {
        jsonrpc: "2.0",
        id,
        result: {
          content,
          isError: Boolean(isErr),
        },
      };
    } catch (err) {
      return {
        jsonrpc: "2.0",
        id,
        result: {
          content: [{ type: "text", text: `Error: ${err?.message || String(err)}` }],
          isError: true,
        },
      };
    }
  }

  if (id === undefined) return null;
  return {
    jsonrpc: "2.0",
    id,
    error: { code: -32601, message: `Method not found: ${method}` },
  };
}

function startStdioServer() {
  const sendNotification = (method, params) => {
    try {
      process.stdout.write(`${JSON.stringify({ jsonrpc: "2.0", method, params })}\n`);
    } catch {}
  };

  const runtime = createRuntime(sendNotification);
  const shutdown = () => {
    void runtime.devManager.shutdownNonPersistent().finally(() => process.exit(0));
  };
  process.on("SIGINT", shutdown);
  process.on("SIGTERM", shutdown);

  const rl = readline.createInterface({ input: process.stdin, crlfDelay: Infinity });
  let rpcQueue = Promise.resolve();
  rl.on("line", (line) => {
    const trimmed = line.trim();
    if (!trimmed) return;
    let parsed;
    try {
      parsed = JSON.parse(trimmed);
    } catch {
      return;
    }
    rpcQueue = rpcQueue
      .then(() => handleRpcMessage(parsed, runtime))
      .then((resp) => {
        if (resp) {
          process.stdout.write(`${JSON.stringify(resp)}\n`);
        }
      })
      .catch(() => {});
  });
  rl.on("close", () => {
    void runtime.devManager.shutdownNonPersistent();
  });
}

const isMain =
  process.argv[1] && path.resolve(fs.realpathSync(process.argv[1])) === path.resolve(fileURLToPath(import.meta.url));
if (isMain) {
  startStdioServer();
}
