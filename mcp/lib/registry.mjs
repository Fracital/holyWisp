/**
 * Canonical project, site, systemd unit, and edge deployment registry for holywisp-mcp.
 */
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";

const CPU_JOBS = String(Math.max(1, os.cpus().length));
const DEFAULT_SERVICES_FILE = path.join(os.homedir(), ".config", "holywisp-mcp", "services.json");
export function getServicesFilePath() {
  return process.env.HOLYWISP_MCP_SERVICES_FILE || DEFAULT_SERVICES_FILE;
}

const PACKAGE_ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..", "..");
export const HOLYWISP_REPO =
  process.env.HOLYWISP_REPO || (fs.existsSync("/home/dev/src/holyWisp") ? "/home/dev/src/holyWisp" : PACKAGE_ROOT);
const EXE_NAME = process.platform === "win32" ? "holywisp.exe" : "holywisp";
export const HOLYWISP_RELEASE_BIN = path.join(HOLYWISP_REPO, "build", "release", EXE_NAME);
export const HOLYWISP_DEBUG_BIN = path.join(HOLYWISP_REPO, "build", "debug", EXE_NAME);
export const INFRA_REPO = "/home/dev/src/infra";
export const EDGE_HOST = process.env.HOLYWISP_EDGE_HOST || "edge";
export const AMPH_HOST = process.env.HOLYWISP_AMPH_HOST || "amph";
export const AGY_AGENTS_BIN = "/home/dev/.local/share/fuck/agy-agents";
export const STATE_ROOT = process.env.HOLYWISP_MCP_STATE_DIR || path.join(os.tmpdir(), "holywisp-mcp");

export const CORE_EDGE_UNITS = [
  "abulxt-edge-wisp.service",
  "abulxt-edge-router.service",
  "cloudflared-divide-edge.service",
  "edge-mail.service",
];

export const PROJECTS = {
  holywisp: {
    name: "holywisp",
    aliases: ["holyWisp", "wisp"],
    repo: "/home/dev/src/holyWisp",
    description: "holyWisp C11 Wisp relay, HTTP/2 + HTTP/3 + QUIC edge webserver, and native app host.",
    buildDirHint: ["build/release", "build/debug", "build"],
    defaultMode: "release",
    builds: {
      release: {
        cmd: ["cmake", "--build", "build/release", "--target", "holywisp", "-j", CPU_JOBS],
        artifact: "build/release/holywisp",
      },
      "release-all": {
        cmd: ["cmake", "--build", "build/release", "-j", CPU_JOBS],
        artifact: "build/release/holywisp",
      },
      debug: {
        cmd: ["cmake", "--build", "build/debug", "--target", "holywisp", "-j", CPU_JOBS],
        artifact: "build/debug/holywisp",
      },
      configure: {
        cmd: ["cmake", "--preset", "release"],
        artifact: "build/release",
      },
    },
    tests: {
      default: ["ctest", "--test-dir", "build/release", "--output-on-failure", "-j", CPU_JOBS],
      fast: [
        "ctest",
        "--test-dir",
        "build/release",
        "--output-on-failure",
        "-E",
        "^(test_e2e|test_e2e_wt|test_flow|test_dns|test_abuse|test_udp_warp)$",
        "-j",
        CPU_JOBS,
      ],
      debug: ["ctest", "--test-dir", "build/debug", "--output-on-failure", "-j", CPU_JOBS],
    },
    dev: {
      default: {
        type: "holywisp-config",
        portEnv: "PORT",
        readyPath: "/health",
      },
    },
    deploy: {
      modes: {
        binary: {
          kind: "remote-binary",
          host: EDGE_HOST,
          localPath: "build/release/holywisp",
          remotePath: "/opt/abulxt-wisp/holywisp",
          chmod: "0755",
          restartUnit: "abulxt-edge-wisp.service",
          healthUrls: ["https://wisp.baby/live", "https://holywisp.fracit.al/health"],
        },
      },
      defaultMode: "binary",
      configCheck: "edge",
    },
    site: "wisp.baby.conf",
    unit: "abulxt-edge-wisp.service",
    healthUrls: ["https://wisp.baby/live", "https://holywisp.fracit.al/health"],
  },

  powermouse: {
    name: "powermouse",
    aliases: ["powerMouse", "stomp", "stomp-edge", "powermouse-edge"],
    repo: "/home/dev/src/powermouse",
    description: "powerMouse / STomp proxy client and Rust libstomp_edge.so HMR C-ABI module.",
    buildDirHint: ["dist", "build", "rust/stomp-edge/target"],
    defaultMode: "default",
    builds: {
      default: {
        cmd: ["npm", "run", "build"],
        artifact: "dist",
      },
      so: {
        cwdSubdir: "rust/stomp-edge",
        cmd: ["cargo", "build", "--release"],
        artifact: "rust/stomp-edge/target/release/libstomp_edge.so",
      },
      web: {
        cmd: ["npm", "run", "build:demo-site", "--", "--holywisp", "--out", "dist-demo"],
        artifact: "dist-demo",
      },
      all: {
        cmd: [
          "bash",
          "-c",
          "cargo build --release --manifest-path rust/stomp-edge/Cargo.toml && npm run build:demo-site -- --holywisp --out dist-demo",
        ],
        artifact: "dist-demo",
      },
    },
    tests: {
      default: ["npm", "test"],
      so: ["cargo", "test", "--manifest-path", "rust/stomp-edge/Cargo.toml"],
      stomp: ["npm", "run", "stomp:test"],
    },
    dev: {
      default: {
        cmd: ["npm", "run", "dev"],
        portEnv: "PORT",
        readyRegex: "(listening|ready|http://127\\.0\\.0\\.1:|http://localhost:)",
      },
      demo: {
        cmd: ["npm", "run", "demo"],
        portEnv: "PORT",
        readyRegex: "(listening|ready|http://127\\.0\\.0\\.1:|http://localhost:)",
      },
    },
    deploy: {
      modes: {
        so: {
          kind: "remote-binary",
          host: EDGE_HOST,
          localPath: "rust/stomp-edge/target/release/libstomp_edge.so",
          remotePath: "/usr/lib/holywisp/apps/libstomp_edge.so",
          chmod: "0755",
          restartUnit: "abulxt-edge-wisp.service",
          healthUrls: ["https://stomp.fracit.al/", "https://stomp.fracit.al/api/status"],
        },
        web: {
          kind: "rsync-release",
          host: EDGE_HOST,
          localDir: "dist-demo",
          releaseBase: "/srv/edge-sites/powermouse",
          keepReleases: 5,
          reloadUnit: "abulxt-edge-wisp.service",
          healthUrls: ["https://stomp.fracit.al/", "https://stomp.fracit.al/config.js"],
        },
        all: {
          kind: "multi",
          steps: ["so", "web"],
          healthUrls: ["https://stomp.fracit.al/", "https://stomp.fracit.al/api/status"],
        },
      },
      defaultMode: "so",
      configCheck: "none",
    },
    site: "stomp.conf",
    unit: "abulxt-edge-wisp.service",
    logGrep: "stomp_edge|stomp\\.fracit\\.al",
    healthUrls: ["https://stomp.fracit.al/", "https://stomp.fracit.al/api/status"],
  },

  vibeos: {
    name: "vibeos",
    aliases: ["vibeOS"],
    repo: "/home/dev/src/vibeos",
    description: "vibeOS Astro SPA served from /var/cache/holywisp/vibeos/current on vibeos.fracit.al.",
    buildDirHint: ["dist", "dist-lite", ".astro"],
    defaultMode: "default",
    builds: {
      default: {
        cmd: [
          "sh",
          "-c",
          "./node_modules/.bin/tsc --project tsconfig.dom.json --noEmit --incremental --tsBuildInfoFile /home/dev/.cache/vibeos-tsc.tsbuildinfo && ./node_modules/.bin/astro build && node tooling/check-build.mjs && node tooling/protect-build.mjs dist && node tooling/version-native.mjs dist && node tooling/check-build.mjs --protected",
        ],
        artifact: "dist",
      },
      lite: {
        cmd: [
          "sh",
          "-c",
          "node tooling/stage-dusk.mjs && ./node_modules/.bin/tsc --project tsconfig.dom.json --noEmit --incremental --tsBuildInfoFile /home/dev/.cache/vibeos-tsc.tsbuildinfo && VIBEOS_VARIANT=lite ./node_modules/.bin/astro build && node tooling/check-build.mjs --lite && node tooling/protect-build.mjs dist-lite && node tooling/version-native.mjs dist-lite && node tooling/check-build.mjs --lite --protected",
        ],
        artifact: "dist-lite",
      },
      desktop: {
        cmd: [
          "./node_modules/.bin/tsc",
          "--project",
          "tsconfig.dom.json",
          "--noEmit",
          "--incremental",
          "--tsBuildInfoFile",
          "/home/dev/.cache/vibeos-tsc.tsbuildinfo",
        ],
        artifact: "dist",
      },
      wasm: {
        cmd: ["bash", "tooling/build-vibe-core-wasm.sh"],
        artifact: "public/vibedos-wasm",
      },
      cli: {
        cmd: [
          "sh",
          "-c",
          "CARGO_TARGET_DIR=${CARGO_TARGET_DIR:-/home/dev/.cache/vibeos-cargo-target} cargo build --manifest-path rust/Cargo.toml --release -p vibe-box && node tooling/stage-vibebox-cli.mjs",
        ],
        artifact: "public/vibebox",
      },
      snapshots: {
        cmd: ["node", "tooling/build-snapshot-manifest.mjs"],
        artifact: "public/vibedos-states",
      },
      precompress: {
        cmd: ["node", "tooling/precompress-dist.mjs", "dist"],
        artifact: "dist",
      },
      quick: {
        cmd: [
          "sh",
          "-c",
          "./node_modules/.bin/tsc --project tsconfig.dom.json --noEmit --incremental --tsBuildInfoFile /home/dev/.cache/vibeos-tsc.tsbuildinfo && ./node_modules/.bin/astro build && node tooling/protect-build.mjs dist && node tooling/version-native.mjs dist",
        ],
        artifact: "dist",
      },
      web: {
        cmd: [
          "sh",
          "-c",
          "./node_modules/.bin/tsc --project tsconfig.dom.json --noEmit --incremental --tsBuildInfoFile /home/dev/.cache/vibeos-tsc.tsbuildinfo && ./node_modules/.bin/astro build && node tooling/check-build.mjs && node tooling/protect-build.mjs dist && node tooling/version-native.mjs dist && node tooling/check-build.mjs --protected",
        ],
        artifact: "dist",
      },
    },
    tests: {
      default: [
        "sh",
        "-c",
        "node tooling/stage-dusk.mjs && node tooling/stage-native.mjs && node tooling/stage-vscode.mjs && node tooling/smoke-dusk-fs-patch.mjs && ./node_modules/.bin/tsc --project tsconfig.dom.json --noEmit && node tooling/check-build.mjs --source && node tooling/verify-windows-replays.mjs && node tooling/verify-ida-skeleton-equivalence.mjs",
      ],
      replays: ["node", "tooling/verify-windows-replays.mjs"],
      "c-parity": ["node", "tooling/verify-ida-skeleton-equivalence.mjs"],
    },
    dev: {
      default: {
        cmd: ["npm", "run", "dev", "--", "--port", "{port}", "--host", "127.0.0.1"],
        readyPath: "/",
      },
      wisp: {
        cmd: ["node", "tooling/dev-holywisp.mjs", "--bridge", "--host", "127.0.0.1", "--port", "{port}"],
        readyRegex: "(listening|Local:|http://)",
      },
      native: {
        cmd: ["node", "tooling/dev-holywisp.mjs", "--native", "--host", "127.0.0.1", "--port", "{port}"],
        readyRegex: "(listening|Local:|http://)",
      },
      static: {
        type: "holywisp-static",
        rootSubdir: "dist",
        nginxConfig: "/home/dev/src/holyWisp/deploy/etc/holywisp/sites-available/vibeos.conf",
        readyPath: "/",
      },
    },
    deploy: {
      modes: {
        web: {
          kind: "rsync-release",
          host: EDGE_HOST,
          localDir: "dist",
          releaseBase: "/var/cache/holywisp/vibeos",
          keepReleases: 3,
          optionalPreScript: "tooling/precompress-dist.mjs",
          reloadUnit: "abulxt-edge-wisp.service",
          verifyProfile: "vibeos",
          healthUrls: ["https://vibeos.fracit.al/", "https://vibeos.fracit.al/vibebox/manifest.json"],
        },
        quick: {
          kind: "rsync-release",
          host: EDGE_HOST,
          localDir: "dist",
          releaseBase: "/var/cache/holywisp/vibeos",
          keepReleases: 3,
          optionalPreScript: "tooling/precompress-dist.mjs",
          reloadUnit: "abulxt-edge-wisp.service",
          verifyProfile: "vibeos",
          healthUrls: ["https://vibeos.fracit.al/", "https://vibeos.fracit.al/vibebox/manifest.json"],
        },
        wasm: {
          kind: "rsync",
          host: EDGE_HOST,
          localDir: "public/vibedos-wasm",
          remoteDir: "/var/cache/holywisp/vibeos/current/vibedos-wasm",
          mkdir: true,
          optionalPreScript: "tooling/precompress-dist.mjs",
          preScriptDir: "public",
          reloadUnit: null,
          verifyProfile: "vibeos-wasm",
          healthUrls: ["https://vibeos.fracit.al/vibedos-wasm/vibe-core.wasm"],
        },
        cli: {
          kind: "rsync",
          host: EDGE_HOST,
          localDir: "public/vibebox",
          remoteDir: "/var/cache/holywisp/vibeos/current/vibebox",
          mkdir: true,
          reloadUnit: null,
          verifyProfile: "vibeos-cli",
          healthUrls: ["https://vibeos.fracit.al/vibebox/manifest.json"],
        },
        native: {
          kind: "rsync",
          host: EDGE_HOST,
          localDir: "dist/native",
          remoteDir: "/var/cache/holywisp/vibeos/current/native",
          mkdir: true,
          optionalPreScript: "tooling/precompress-dist.mjs",
          preScriptDir: "dist",
          reloadUnit: null,
          verifyProfile: "vibeos-native",
          healthUrls: ["https://vibeos.fracit.al/native/session.json"],
        },
        snapshots: {
          kind: "rsync",
          host: EDGE_HOST,
          localDir: "public/vibedos-states",
          remoteDir: "/var/cache/holywisp/vibeos/current/vibedos-states",
          mkdir: true,
          reloadUnit: null,
          verifyProfile: "vibeos-snapshots",
          healthUrls: ["https://vibeos.fracit.al/vibedos-states/manifest.json"],
        },
      },
      defaultMode: "web",
      configCheck: "none",
    },
    site: "vibeos.conf",
    unit: "abulxt-edge-wisp.service",
    logGrep: "vibeos\\.fracit\\.al",
    healthUrls: ["https://vibeos.fracit.al/"],
  },

  fracital: {
    name: "fracital",
    aliases: ["Fracital"],
    repo: "/home/dev/src/fracital",
    description: "Fracital Vite/React SPA and backend served on https://fracit.al/.",
    buildDirHint: ["dist"],
    defaultMode: "default",
    builds: {
      default: {
        cmd: ["npm", "run", "build"],
        artifact: "dist",
      },
    },
    tests: {
      default: ["npm", "test"],
      lint: ["npm", "run", "lint"],
    },
    dev: {
      default: {
        cmd: ["npm", "run", "dev", "--", "--port", "{port}", "--host", "127.0.0.1"],
        readyPath: "/",
      },
      backend: {
        cmd: ["npm", "run", "start:nobuild"],
        portEnv: "PORT",
        readyRegex: "(listening|http://|ready)",
      },
      static: {
        type: "holywisp-static",
        rootSubdir: "dist",
        readyPath: "/",
      },
    },
    deploy: {
      modes: {
        web: {
          kind: "rsync-release",
          host: EDGE_HOST,
          localDir: "dist",
          releaseBase: "/srv/edge-sites/fracital",
          keepReleases: 5,
          reloadUnit: null,
          healthUrls: ["https://fracit.al/"],
        },
      },
      defaultMode: "web",
      configCheck: "none",
    },
    site: "fracital.conf",
    unit: "abulxt-edge-wisp.service",
    logGrep: "fracit\\.al|fracital",
    healthUrls: ["https://fracit.al/"],
  },

  "cloaks-fracital": {
    name: "cloaks-fracital",
    aliases: ["cloaks"],
    repo: "/home/dev/src/cloaks-fracital",
    description: "Cloaked Fracital domain builds synced to /opt/cloaks-fracital/<domain>/dist/.",
    buildDirHint: ["dist"],
    defaultMode: "default",
    builds: {},
    tests: {},
    dev: {},
    deploy: {
      modes: {
        web: {
          kind: "rsync-domain",
          host: EDGE_HOST,
          localPattern: "{domain}/dist",
          remotePattern: "/opt/cloaks-fracital/{domain}/dist",
          mkdir: true,
          reloadUnit: null,
          healthUrls: [],
        },
      },
      defaultMode: "web",
      configCheck: "none",
    },
    site: "fracital.conf",
    unit: "abulxt-edge-wisp.service",
    healthUrls: [],
  },

  kewl: {
    name: "kewl",
    aliases: ["holywisp-kewl", "kewl-hw"],
    repo: "/home/dev/src/kewl",
    description: "kewl native module (libhw_kewl.so), V8 bundles, grand-floor map, and web dist on https://k.eli.gift/.",
    buildDirHint: ["apps/web/dist", "packages/hw-v8-adapter/dist", "apps/holywisp-kewl/build"],
    defaultMode: "all",
    builds: {
      so: {
        cmd: [
          "bash",
          "-lc",
          `cmake -S apps/holywisp-kewl -B apps/holywisp-kewl/build -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build apps/holywisp-kewl/build -j${CPU_JOBS}`,
        ],
        artifact: "apps/holywisp-kewl/build/libhw_kewl.so",
      },
      maps: {
        cwdSubdir: "packages/kn-maps",
        cmd: [
          "corepack",
          "pnpm",
          "exec",
          "tsx",
          "-e",
          "import { writeFileSync } from 'node:fs'; import { KN_MGM2 } from './src/index.ts'; writeFileSync('../../apps/holywisp-kewl/grand-floor.json', KN_MGM2.json);",
        ],
        artifact: "apps/holywisp-kewl/grand-floor.json",
      },
      bundles: {
        cmd: ["corepack", "pnpm", "--filter", "@app/hw-v8-adapter", "build:bundles"],
        artifact: "packages/hw-v8-adapter/dist/api.mjs",
      },
      web: {
        cmd: ["corepack", "pnpm", "--filter", "@app/web", "build"],
        artifact: "apps/web/dist",
      },
      default: {
        cmd: ["corepack", "pnpm", "--filter", "@app/web", "build"],
        artifact: "apps/web/dist",
      },
      all: {
        steps: ["so", "maps", "bundles", "web"],
        artifact: "apps/holywisp-kewl/build/libhw_kewl.so",
      },
    },
    tests: {
      default: ["corepack", "pnpm", "test"],
      so: ["ctest", "--test-dir", "apps/holywisp-kewl/build", "--output-on-failure"],
      maps: ["corepack", "pnpm", "--filter", "@app/kn-maps", "test"],
      bundles: ["corepack", "pnpm", "--filter", "@app/hw-v8-adapter", "test"],
    },
    dev: {},
    deploy: {
      modes: {
        so: {
          kind: "remote-binary",
          host: EDGE_HOST,
          localPath: "apps/holywisp-kewl/build/libhw_kewl.so",
          remotePath: "/usr/lib/holywisp/apps/libhw_kewl.so",
          chmod: "0755",
          restartUnit: "abulxt-edge-wisp.service",
          healthUrls: ["https://k.eli.gift/", "https://k.eli.gift/_kewl/health"],
        },
        maps: {
          kind: "scp-files",
          host: EDGE_HOST,
          files: ["apps/holywisp-kewl/grand-floor.json"],
          remoteDir: "/opt/kewl-bundles",
          reloadUnit: "abulxt-edge-wisp.service",
          reloadSignal: "HUP",
          healthUrls: ["https://k.eli.gift/", "https://k.eli.gift/_kewl/health"],
        },
        web: {
          kind: "rsync",
          host: EDGE_HOST,
          localDir: "apps/web/dist",
          remoteDir: "/var/www/kewl",
          mkdir: true,
          reloadUnit: "abulxt-edge-wisp.service",
          reloadSignal: "HUP",
          healthUrls: ["https://k.eli.gift/", "https://k.eli.gift/_kewl/health"],
        },
        "web-admin": {
          kind: "rsync",
          host: EDGE_HOST,
          localDir: "apps/web/dist-admin",
          remoteDir: "/var/www/kewl-admin",
          mkdir: true,
          reloadUnit: "abulxt-edge-wisp.service",
          reloadSignal: "HUP",
          healthUrls: ["https://k.eli.gift/", "https://k.eli.gift/_kewl/health"],
        },
        bundles: {
          kind: "scp-files",
          host: EDGE_HOST,
          files: [
            "packages/hw-v8-adapter/dist/api.mjs",
            "packages/hw-v8-adapter/dist/fairness.mjs",
            "packages/hw-v8-adapter/dist/gateway.mjs",
            "apps/holywisp-kewl/grand-floor.json",
          ],
          remoteDir: "/opt/kewl-bundles",
          reloadUnit: "abulxt-edge-wisp.service",
          reloadSignal: "HUP",
          healthUrls: ["https://k.eli.gift/", "https://k.eli.gift/_kewl/health"],
        },
        all: {
          kind: "multi",
          steps: ["bundles", "web", "web-admin", "so"],
          healthUrls: ["https://k.eli.gift/", "https://k.eli.gift/_kewl/health"],
        },
      },
      defaultMode: "all",
      configCheck: "none",
    },
    site: "kewl.conf",
    unit: "abulxt-edge-wisp.service",
    logGrep: "kewl|k\\.eli\\.gift",
    healthUrls: ["https://k.eli.gift/", "https://k.eli.gift/_kewl/health"],
  },

  holt: {
    name: "holt",
    aliases: [],
    repo: "/home/dev/src/holt",
    description: "Holt native C module (libhw_holt.so) and web embed.",
    buildDirHint: ["build-c-release", "main/dist"],
    defaultMode: "so",
    builds: {
      so: {
        cmd: ["cmake", "--build", "build-c-release", "-j", CPU_JOBS],
        artifact: "build-c-release/libhw_holt.so",
      },
      web: {
        cwdSubdir: "main",
        cmd: ["npm", "run", "build"],
        artifact: "main/dist",
      },
    },
    tests: {
      default: ["ctest", "--test-dir", "build-c-release", "--output-on-failure"],
    },
    dev: {},
    deploy: {
      modes: {
        so: {
          kind: "remote-binary",
          host: EDGE_HOST,
          localPath: "build-c-release/libhw_holt.so",
          remotePath: "/usr/lib/holywisp/apps/libhw_holt.so",
          chmod: "0755",
          restartUnit: "abulxt-edge-wisp.service",
          healthUrls: ["https://fracit.al/_holt/health"],
          healthAcceptStatuses: [200, 403],
        },
        extensions: {
          kind: "rsync-ext-bundles",
          host: EDGE_HOST,
          localDirs: [
            "/home/dev/.local/share/holt/extensions",
            "/home/dev/.local/share/holt/extensions-staging",
          ],
          remoteDir: "/opt/holt/extensions",
          mkdir: true,
          chmod: "Du=rwx,Dgo=rx,Fu=rw,Fgo=r",
          healthUrls: ["https://fracit.al/_holt/health"],
          healthAcceptStatuses: [200, 403],
        },
        "imtlazarus-list": {
          kind: "rsync-file",
          host: EDGE_HOST,
          localPath: "/home/dev/.local/share/holt/extensions-staging/imtlazarus/bl/categories.js",
          remotePath: "/opt/holt/extensions/imtlazarus/bl/categories.js",
          mkdir: true,
          chmod: "Fu=rw,Fgo=r",
          healthUrls: ["https://fracit.al/_holt/health"],
          healthAcceptStatuses: [200, 403],
        },
        all: {
          kind: "multi",
          steps: ["extensions", "so"],
          healthUrls: ["https://fracit.al/_holt/health"],
          healthAcceptStatuses: [200, 403],
        },
        web: {
          kind: "holt-web",
          host: EDGE_HOST,
          localDir: "main/dist",
          remoteDir: "/var/www/holt/dist",
          embedLocal: "main/loader/holt-embed.js",
          embedRemote: "/var/www/holt/holt-embed.js",
          reloadUnit: "abulxt-edge-wisp.service",
          reloadSignal: "HUP",
          healthUrls: ["https://fracit.al/_holt/health"],
          healthAcceptStatuses: [200, 403],
        },
      },
      defaultMode: "all",
      configCheck: "none",
    },
    site: "fracital.conf",
    unit: "abulxt-edge-wisp.service",
    logGrep: "holt",
    healthUrls: ["https://fracit.al/_holt/health"],
    healthAcceptStatuses: [200, 403],
  },

  fg: {
    name: "fg",
    aliases: ["flyinggorilla", "FlyingGorilla"],
    repo: "/home/dev/src/FlyingGorilla",
    description: "FlyingGorilla C11 server module (libhw_flyinggorilla.so) and optional WebGL client.",
    buildDirHint: ["server/build-c"],
    defaultMode: "so",
    builds: {
      so: {
        cmd: [
          "bash",
          "-lc",
          `[ -f server/build-c/CMakeCache.txt ] || cmake -S server -B server/build-c -DCMAKE_BUILD_TYPE=Release -DFG_WERROR=ON && cmake --build server/build-c -j ${CPU_JOBS}`,
        ],
        artifact: "server/build-c/libhw_flyinggorilla.so",
      },
    },
    tests: {
      default: ["ctest", "--test-dir", "server/build-c", "--output-on-failure"],
    },
    dev: {},
    deploy: {
      modes: {
        so: {
          kind: "remote-binary",
          host: EDGE_HOST,
          localPath: "server/build-c/libhw_flyinggorilla.so",
          remotePath: "/usr/lib/holywisp/apps/libhw_flyinggorilla.so",
          chmod: "0755",
          restartUnit: "abulxt-edge-wisp.service",
          healthUrls: [
            "https://pages.eli.gift/fg/",
            "https://pages.eli.gift/fg/api/readyz",
            "https://pages.eli.gift/fg/api/v1/config",
          ],
        },
        web: {
          kind: "rsync",
          host: EDGE_HOST,
          localDir: "client/Build-WebGL",
          remoteDir: "/srv/static/pages.eli.gift/fg",
          mkdir: true,
          optional: true,
          missingHint:
            "WebGL client is not built into client/Build-WebGL. Build with headless Unity 6000.6.0f1 via: bash server/deploy/build-webgl.sh (default output: ~/Downloads/gorillagame/meal/meal).",
          reloadUnit: null,
          healthUrls: ["https://pages.eli.gift/fg/"],
        },
      },
      defaultMode: "so",
      configCheck: "none",
    },
    site: "flyinggorilla.conf",
    unit: "abulxt-edge-wisp.service",
    logGrep: "flyinggorilla",
    healthUrls: [
      "https://pages.eli.gift/fg/",
      "https://pages.eli.gift/fg/api/readyz",
      "https://pages.eli.gift/fg/api/v1/config",
    ],
  },

  wispbaby: {
    name: "wispbaby",
    aliases: ["wisp.baby"],
    repo: "/home/dev/src/wisp.baby",
    fallbackRepo: "/home/dev/src/infra/wispbaby",
    description: "wisp.baby status and WebTransport frontend.",
    buildDirHint: ["site"],
    defaultMode: "web",
    builds: {},
    tests: {},
    dev: {
      static: {
        type: "holywisp-static",
        rootSubdir: "site",
        readyPath: "/",
      },
    },
    deploy: {
      modes: {
        web: {
          kind: "rsync",
          host: EDGE_HOST,
          localDir: "site",
          remoteDir: "/var/www/wispbaby-dist",
          mkdir: true,
          reloadUnit: null,
          healthUrls: ["https://wisp.baby/live"],
        },
      },
      defaultMode: "web",
      configCheck: "none",
    },
    site: "wisp.baby.conf",
    unit: "abulxt-edge-wisp.service",
    logGrep: "wisp\\.baby",
    healthUrls: ["https://wisp.baby/live"],
  },

  abstractv2: {
    name: "abstractv2",
    aliases: ["abstract", "abulxt"],
    repo: "/home/dev/src/abstractv2",
    description: "Abstract v2 SPA, singlefile cloaks, and canvas targets synced to amph.",
    buildDirHint: ["main/dist", "canvaslms/abstract-canvas/dist"],
    defaultMode: "spa",
    builds: {
      spa: {
        cwdSubdir: "main",
        cmd: ["npm", "run", "build"],
        artifact: "main/dist",
      },
    },
    tests: {},
    dev: {},
    deploy: {
      modes: {
        spa: {
          kind: "rsync",
          host: AMPH_HOST,
          localDir: "main/dist",
          remoteDir: "/opt/abulxt-main-site/dist/current",
          mkdir: false,
          reloadUnit: null,
          healthUrls: [],
        },
        singlefile: {
          kind: "rsync",
          host: AMPH_HOST,
          localDir: "singlefile",
          remoteDir: "/opt/cloaks/singlefile/current",
          mkdir: false,
          reloadUnit: null,
          healthUrls: [],
        },
        canvas: {
          kind: "rsync",
          host: AMPH_HOST,
          localDir: "canvaslms/abstract-canvas/dist",
          remoteDir: "/opt/abulxt-main-site/canvas-app/current",
          mkdir: false,
          reloadUnit: null,
          healthUrls: [],
        },
      },
      defaultMode: "spa",
      configCheck: "none",
    },
    site: "abstract.conf",
    unit: "abulxt-edge-wisp.service",
    logGrep: "abstract",
    healthUrls: [],
  },

  "pm-cdn": {
    name: "pm-cdn",
    aliases: ["pm", "npm-cdn", "pm.eli.gift"],
    repo: "/home/dev/src/holyWisp",
    cfWorker: "edge/pm-cdn/wrangler.toml",
    description: "Cloudflare Worker + R2 cache serving https://pm.eli.gift/ in front of https://pm.int.eli.gift/.",
    buildDirHint: [],
    defaultMode: "worker",
    builds: {},
    tests: {
      default: ["node", "--test", "mcp/test/npm_registry.test.mjs", "mcp/test/cloudflare.test.mjs"],
    },
    dev: {},
    deploy: {
      modes: {
        worker: {
          kind: "cf-worker",
          configPath: "edge/pm-cdn/wrangler.toml",
          healthUrls: ["https://pm.eli.gift/"],
        },
      },
      defaultMode: "worker",
      configCheck: "none",
    },
    site: "pm.conf",
    unit: "abulxt-edge-wisp.service",
    logGrep: "pm\\.int\\.eli\\.gift|pm\\.eli\\.gift",
    healthUrls: ["https://pm.eli.gift/"],
  },
};

// Services monitored for logs and status even when they do not have a devbox deploy target here.
export const HOSTED_SERVICES = {
  holywisp: { unit: "abulxt-edge-wisp.service", host: EDGE_HOST, site: "holywisp.conf" },
  "edge-wisp": { unit: "abulxt-edge-wisp.service", host: EDGE_HOST, site: "holywisp.conf" },
  "edge-router": { unit: "abulxt-edge-router.service", host: EDGE_HOST },
  cloudflared: { unit: "cloudflared-divide-edge.service", host: EDGE_HOST },
  "edge-mail": { unit: "edge-mail.service", host: EDGE_HOST },
  "kewl-tunnel": { unit: "kewl-tunnel.service", host: EDGE_HOST },
  krunk: { unit: "kn-brain-coord.service", host: EDGE_HOST, site: "krunk.io.conf", units: ["kn-brain-coord.service", "kn-brain-finder.service", "kn-rentd.service"] },
  "kn-coord": { unit: "kn-brain-coord.service", host: EDGE_HOST, site: "krunk.io.conf" },
  "kn-finder": { unit: "kn-brain-finder.service", host: EDGE_HOST, site: "krunk.io.conf" },
  "kn-rentd": { unit: "kn-rentd.service", host: EDGE_HOST, site: "krunk.io.conf" },
  vault: { unit: "abulxt-edge-wisp.service", host: EDGE_HOST, site: "vault.conf", grep: "vault|v\\.eli\\.gift", healthUrls: ["https://v.eli.gift/"] },
  snootyrecords: { unit: "abulxt-edge-wisp.service", host: EDGE_HOST, site: "snootyrecords.conf", grep: "snootyrecords", healthUrls: ["https://snootyrecords.fracit.al/"] },
  pages: { unit: "abulxt-edge-wisp.service", host: EDGE_HOST, site: "pages.eli.gift.conf", grep: "pages\\.eli\\.gift", healthUrls: ["https://pages.eli.gift/"] },
  holyunblocker: { unit: "abulxt-edge-wisp.service", host: EDGE_HOST, site: "holyunblocker.conf", grep: "holyunb\\.locker", healthUrls: ["https://holyunb.locker/"] },
  splash: { unit: "abulxt-edge-wisp.service", host: EDGE_HOST, site: "splash.conf", grep: "splash" },
};

export function loadCustomServices() {
  const p = getServicesFilePath();
  if (!fs.existsSync(p)) return {};
  try {
    const raw = JSON.parse(fs.readFileSync(p, "utf8"));
    return raw && typeof raw === "object" && !Array.isArray(raw) ? raw : {};
  } catch {
    return {};
  }
}

export function saveCustomService(entry) {
  if (!entry || !entry.name || !/^[a-zA-Z0-9._-]+$/.test(entry.name)) {
    throw new Error(`Invalid custom service name '${entry?.name || ""}'.`);
  }
  const p = getServicesFilePath();
  fs.mkdirSync(path.dirname(p), { recursive: true });
  const existing = loadCustomServices();
  existing[entry.name] = {
    aliases: [],
    buildDirHint: ["dist", "build"],
    defaultMode: "default",
    builds: {},
    tests: {},
    dev: {},
    healthUrls: [],
    ...entry,
    custom: true,
    updatedAt: new Date().toISOString(),
  };
  const tmp = `${p}.tmp`;
  fs.writeFileSync(tmp, `${JSON.stringify(existing, null, 2)}\n`);
  fs.renameSync(tmp, p);
  return existing[entry.name];
}

export function deleteCustomService(name) {
  const key = String(name || "").trim();
  const p = getServicesFilePath();
  const existing = loadCustomServices();
  if (!Object.prototype.hasOwnProperty.call(existing, key)) {
    return { deleted: false, existed: false };
  }
  delete existing[key];
  fs.mkdirSync(path.dirname(p), { recursive: true });
  const tmp = `${p}.tmp`;
  fs.writeFileSync(tmp, `${JSON.stringify(existing, null, 2)}\n`);
  fs.renameSync(tmp, p);
  return { deleted: true, existed: true };
}

export function getMergedProjects() {
  return { ...PROJECTS, ...loadCustomServices() };
}

export function resolveProject(nameOrPath) {
  if (!nameOrPath) return null;
  const key = String(nameOrPath).trim();
  const lower = key.toLowerCase();
  const all = Object.values(getMergedProjects());
  for (const proj of all) {
    if (proj.name.toLowerCase() === lower) return proj;
    if (proj.aliases?.some((a) => a.toLowerCase() === lower)) return proj;
  }
  const abs = path.resolve(key);
  for (const proj of all) {
    if (proj.repo && (abs === proj.repo || abs.startsWith(`${proj.repo}/`))) return proj;
  }
  return null;
}

export function listAllServicesSummary() {
  const all = getMergedProjects();
  return {
    projects: Object.values(all).map((p) => ({
      name: p.name,
      aliases: p.aliases || [],
      repo: p.repo || null,
      site: p.site || null,
      unit: p.unit || null,
      custom: Boolean(p.custom),
      buildModes: Object.keys(p.builds || {}),
      testSuites: Object.keys(p.tests || {}),
      devModes: Object.keys(p.dev || {}),
      deployModes: Object.keys(p.deploy?.modes || {}),
      healthUrls: p.healthUrls || [],
    })),
    hostedServices: HOSTED_SERVICES,
    coreUnits: CORE_EDGE_UNITS,
    customServicesFile: getServicesFilePath(),
  };
}
