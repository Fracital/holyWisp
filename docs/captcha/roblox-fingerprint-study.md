# Roblox Client Fingerprinting & Device Telemetry Study (Design Reference)

> **Scope & Research Ethics:** This is a read-only forensic study of Roblox's public web
> fingerprinting, device-probing, and session-binding architecture, derived from polite,
> unauthenticated `GET`/`HEAD` requests (`tools/captcha-research/probe_fingerprint.py`,
> 2026-12-20) and static inspection of Roblox's publicly served JavaScript bundles. It contains
> **no** evasion, spoofing, or bypass tooling. Its purpose is to inform holyWisp's own
> **server-side** fingerprinting and clearance-cookie binding design (replacing `estrogen`'s
> client-trusted score and UA-only cookie binding per `#343`/`#344`).

---

## 1. HTTP, Cookie, Header & Network Layer Signals

Observed directly from unauthenticated `GET` responses to `https://www.roblox.com/login`,
`https://www.roblox.com/`, `https://apis.roblox.com/captcha/v1/metadata`, and
`HEAD https://arkoselabs.roblox.com/v2/476068BF-9607-4799-B53D-966BE98E2B81/api.js`:

### 1.1 Tracking Cookies Set on First Unauthenticated GET

| Cookie | Observed Format | Domain | Observed TTL | Role |
|---|---|---|---|---|
| `RBXEventTrackerV2` | `CreateDate=12/20/2026 00:26:11&rbxuid=&browserid=1797747971801001` | `roblox.com` | ~28 years (to 2054) | Persistent cross-account browser tracker (`browserid` / `btid` parsed in `CoreUtilities.js@298970`) |
| `GuestData` | `UserID=-1087257601` | `.roblox.com` | ~28 years (to 2054) | Persistent negative guest identifier upgraded to 30-year expiry by `Roblox.CookieUpgrader` |
| `rbx-ip2` | `1` | `roblox.com` | 1 hour | IPv2/ingress routing marker |

### 1.2 Server-Issued & Client-Sent Headers

- **`roblox-machine-id` (response header & `<head data-machine-id="...">`):** UUIDv4-formatted
  identifier generated on every unauthenticated page load (e.g., `4c5dcdc5-d96f-5628-99cb-ffc72880303a`).
- **`x-bound-auth-token` (request header, HBA):** Cryptographic per-request ECDSA P-256 signature
  binding the session cookie to a non-extractable browser key (see Section 2.2).
- **`Accept-CH` Client Hints (on `arkoselabs.roblox.com/v2/.../api.js`):** Explicitly opts the
  browser into sending **13 high-entropy Client Hints** on subsequent requests for passive UA vs.
  Client-Hint consistency checks:
  `Device-Memory`, `Sec-CH-UA`, `Sec-CH-UA-Arch`, `Sec-CH-UA-Bitness`, `Sec-CH-DPR`,
  `Sec-CH-UA-Full-Version-List`, `Sec-CH-UA-Mobile`, `Sec-CH-UA-Model`, `Sec-CH-Viewport-Width`,
  `Sec-CH-UA-Platform`, `Sec-CH-UA-Platform-Version`, `Sec-CH-Width`, `Sec-CH-UA-Form-Factors`.
- **Server-Side User-Agent Classification (`<meta name="device-meta">`):** Roblox parses the
  incoming `User-Agent` server-side and reflects 22 flags into HTML (`data-device-type`,
  `data-operating-system`, `data-is-desktop`, `data-is-phone`, `data-is-tablet`, `data-is-console`,
  `data-is-in-app`, `data-is-android-app`, `data-is-ios-app`, `data-is-win32-app`, `data-is-studio`,
  `data-is-game-client-browser`, `data-is-chrome-os`, `data-is-pcgdk-app`, etc.). Any mismatch
  between server-classified UA and client-side JS/Client-Hint/WebGL signals is a strong automation
  indicator.
- **Transport & Edge Telemetry:**
  - `www.roblox.com` / `apis.roblox.com` terminate TLS 1.3 + HTTP/2 at Envoy (`server: public-gateway`,
    `x-ingress-proxy: true`, `x-roblox-edge: c085`/`c086`, `x-ratelimit-limit` / `remaining` / `reset`).
  - `arkoselabs.roblox.com` advertises HTTP/3 (`alt-svc: h3=":443"; ma=86400`) via CloudFront.
  - Network Error Logging (`nel` / `report-to: https://ncs.roblox.com/upload`) and CSP violation
    reporting (`report-uri https://metrics.roblox.com/v1/csp/report?type=enforce`).

---

## 2. Shipped JavaScript Bundle Forensic Inventory

All URLs, byte sizes, byte offsets, and excerpts below were verified directly against the live
static JS bundles referenced by `https://www.roblox.com/login` on 2026-12-20.

### 2.1 Layer A — Embedded FingerprintJS in `Challenge.js` (35 Entropy Sources)

- **Bundle URL:** `https://js.rbxcdn.com/594475027a591d41f1e35fd64356f67161e5cf39df0648b5aa5c7c5b5d6ae932-Challenge.js` (913,424 bytes)
- **Byte range:** `@389400`–`@413924` (24,524 bytes)

Roblox bundles FingerprintJS directly inside `Challenge.js` (`CH = { ... }`) to compute a
deterministic `visitorId` hash (`CB(this.components)`, `@412742`) across **35** browser/hardware
entropy sources:

| Signal Category | Exact Keys & Byte Offsets in `Challenge.js` |
|---|---|
| **Fonts & Rendering** | `fonts` (`@389404`, measures 53 fonts in a hidden `about:blank` iframe against `monospace`/`sans-serif`/`serif` via `mmMwWLliI0O&1`), `fontPreferences` (`@399456`) |
| **Graphics & Audio** | `canvas` (`@404672`), `videoCard` (`@408054`, WebGL vendor/renderer), `audio` (`@400448`, `OfflineAudioContext` fingerprint) |
| **Display & Media Queries** | `screenFrame` (`@401684`), `colorDepth` (`@403021`), `screenResolution` (`@403146`), `colorGamut` (`@406602`), `invertedColors` (`@406754`), `forcedColors` (`@406825`), `monochrome` (`@406892`), `contrast` (`@407081`), `reducedMotion` (`@407204`), `hdr` (`@407281`) |
| **Hardware & OS** | `osCpu` (`@402567`), `deviceMemory` (`@403076`), `hardwareConcurrency` (`@403280`), `cpuClass` (`@404086`), `platform` (`@404133`), `architecture` (`@408473`), `math` (`@407341`, engine-specific transcendentals) |
| **Browser & Storage** | `languages` (`@402608`), `timezone` (`@403364`), `sessionStorage` (`@403676`), `localStorage` (`@403756`), `indexedDB` (`@403832`), `openDatabase` (`@404033`), `plugins` (`@404415`), `touchSupport` (`@405693`), `vendor` (`@405972`), `vendorFlavors` (`@406019`), `cookiesEnabled` (`@406363`), `pdfViewerEnabled` (`@408410`), `domBlockers` (`@390095`) |

**Quoted excerpt (`Challenge.js@389400`):**
```js
CH={fonts:function(){return CS(function(e,t){var n=t.document,r=n.body;r.style.fontSize="48px";
var i=n.createElement("div"),a={},o={},l=function(e){var t=n.createElement("span"),r=t.style;
return r.position="absolute",r.top="0",r.left="0",r.fontFamily=e,t.textContent="mmMwWLliI0O&1",
i.appendChild(t),t},u=CA.map(l),...})}}
```

In addition, **Rostile** (`Challenge.js@479705`) captures behavioral pointer signals on visible
challenges (`buttonClicked`, `click: { x, y, timestamp, duration }`, `completionTime`,
`mouseMovements`, `screenSize`, `buttonLocation`, `windowSize`, `isMobile`).

### 2.2 Layer B — Hardware-Backed Authentication (HBA / `x-bound-auth-token`) in `CoreUtilities.js`

- **Bundle URL:** `https://js.rbxcdn.com/c11860ae9325b054f1f95b3a6af8ff3d98ea2c168c9dc7301eec778d456c1b9e-CoreUtilities.js` (927,840 bytes)
- **Live public endpoint verified:** `GET https://apis.roblox.com/hba-service/v1/getServerNonce` ->
  `200 OK`, returning a fresh 16-character uppercase alphanumeric nonce (e.g., `"72FKBHY76G76M9DG"`).
- **HTML config (`<meta name="hardware-backed-authentication-data">` on `/login`):**
  Enables `data-is-bound-auth-token-enabled="true"` across a **48-subdomain whitelist**
  (`auth.roblox.com`, `economy.roblox.com`, `games.roblox.com`, `trades.roblox.com`, etc.) with
  IndexedDB coordinates `hbaDB` / `hbaObjectStore` / `hba_keys` (version `1`).

**Key generation (`CoreUtilities.js@301292`):**
```js
window.crypto.subtle.generateKey({name:"ECDSA",namedCurve:"P-256"},!1,["sign","verify"])
```
The second argument `!1` (`extractable = false`) guarantees the private key cannot be exported out
of the browser's WebCrypto/IndexedDB container, cryptographically binding the session to the
browser instance.

**Per-request `x-bound-auth-token` signing (`CoreUtilities.js@439800..@441700`):**
```js
u=Math.floor(Date.now()/1e3).toString(),
...
c=b.sent(), // SHA-256 base64 of request body (or "")
l=e.url,
d=(null!=(n=e.method)?n:"").toUpperCase(),
f=dx.parse(e.url).getOrThrow().path,
h=[c,u,l,d].join("|"),
p=["",u,f,d].join("|"),
...
Promise.all([d$(fl.privateKey,h),d$(fl.privateKey,p)])
...
return[2,u3(["v1",c,u,v,m].join("|"))]
```
Wire header format: `x-bound-auth-token: v1|<bodySha256B64>|<unixSec>|<ecdsaSigFullUrl>|<ecdsaSigPathOnly>`.

### 2.3 Layer C — Hidden CPU & WebGPU Hardware Benchmark (`/device-probe?v=1.6.1`)

- **Trigger (`CoreUtilities.js@922800..@926800`):** On page `load`, Roblox spawns a hidden `1x1`
  same-origin iframe at `/device-probe?v=1.6.1` (synchronized across tabs via `navigator.locks.request("rbx-device-probe", ...)`).
- **Verified live response (`GET https://www.roblox.com/device-probe?v=1.6.1`, `200 OK`, 621 bytes):**
  ```html
  const post = message => window.parent.postMessage(
    { type: "rbx-device-probe:result", version: 4, ...message },
    window.location.origin
  );
  import("/device-probe/probe.js?v=1.6.1")
    .then(({ probe, PROBE_VERSION }) =>
      probe({ cpuWorkerUrl: "/device-probe/cpu-worker.js?v=1.6.1" })
        .then(scores => ({ version: PROBE_VERSION, scores })))
    .then(({ version, scores }) => post({ version, ok: true, scores }), ...);
  ```
- **Collected hardware metrics (`CoreUtilities.js@924200`):**
  `singleThreadScore` (Web Worker CPU benchmark), `webgpuScore` (WebGPU render benchmark),
  `isolated` (`crossOriginIsolated`), and `measuredWhileVisible` (aborts with `reason: "hidden"` if
  `document.visibilityState === "hidden"` to avoid background-tab throttling artifacts).

### 2.4 Layer D — Rotating Client-Side Telemetry/Challenge Script (`ChefScript`)

- **Verified live endpoint:** `GET https://apis.roblox.com/rotating-client-service/v1/prelude/latest`
  -> `200 OK`, `content-type: text/javascript`, 6,934 bytes of obfuscated JS containing a freshly
  rotated `ChefScript.prelude.nonce` UUID on every request.
- **Loader (`Challenge.js@805825` & `CoreUtilities.js@379000..@381200`):** Injects the prelude
  script, fetches challenge-specific base64-encoded thunks via `challengeFetch({identifier, challengeId})`,
  executes them in-DOM, and signs results with `ChefScript.prelude.signingKeys`.

### 2.5 Layer E — PerimeterX / HUMAN Security Sensor (`px_main.min.js`)

- **Bundle URL:** `https://client.px-cloud.net/PXbf8PROpW/main.min.js` (252,480 bytes, loaded directly
  in `<head>` of `https://www.roblox.com/login`).
- **App ID (`@175`):** `window._pxAppId = "PXbf8PROpW"`.
- **Exfiltration collector (`@29591`):** `https://collector-a.px-cloud.net/api/v2/collector/...`.
- **Verified signal collectors (exact byte offsets):**
  - **WebGL & Canvas (`@143836..@143938`):**
    `var h=r.getContext("webgl")||r.getContext("experimental-webgl"); ... e["X0EvRRkpLXU="]=n.canvasfp, e["XiBuJBtJYBQ="]=n.webglVendor, e["RT81ewNRNE4="]=n.webglRenderer`
  - **AudioContext (`@142540`):** `new(ip.OfflineAudioContext||ip.webkitOfflineAudioContext)(1,44100,44100)`
  - **Headless / Automation Detection (`@190410`, `@80799`):** `navigator.webdriver` enumeration and
    `Notification.permission` vs `navigator.permissions.query({name:"notifications"})` consistency check.
  - **Hardware / Navigator (`@180197`, `@175693`, `@175727`, `@122973`, `@169368`):**
    `hardwareConcurrency`, `deviceMemory`, `languages`, `plugins`, `Intl.DateTimeFormat().resolvedOptions().timeZone`, `getBattery` (`@156572`).
  - **Behavioral Events (`@85245`, `@107454`):** `mousemove`, `touchmove`, `mousewheel` sampling.

### 2.6 Layer F — CSP-Authorized Fraud & Telemetry Vendors

From the live `Content-Security-Policy` header on `https://www.roblox.com/login`:
- **Arkose Labs BDA** (`*.arkoselabs.com`, `funcaptcha.com`) — encrypted Browser Data Asset
  fingerprint submitted during FunCaptcha initialization.
- **LexisNexis ThreatMetrix** (`h.online-metrix.net`) — device profiling for payment/fraud flows.
- **Kount / Equifax** (`*.kaptcha.com`) — fraud/device telemetry.
- **Veriff** (`cdn.veriff.me`) — identity verification.

---

## 3. Numbered Design Requirements for holyWisp's Fingerprinting & Binding

These requirements translate the Roblox/PerimeterX/Arkose defense-in-depth findings into concrete
server-first rules for `@fingerprint-study` and holyWisp's C firewall (directly fixing `estrogen`
weaknesses #1, #2, #5, #6, #7 in `#344`):

1. **F1 — Server-Derived Fingerprint as the Primary Trust Anchor (Never Trust Client Score):**
   Compute a canonical server-side fingerprint `fp_hash = SHA-256(tls_fp || h2_fp || header_order_fp || ua_class || ip_prefix)` directly inside holyWisp from the live TLS handshake (JA4/cipher/ALPN/SNI/extensions), HTTP/2 or HTTP/3 frame/header ordering, `Accept`/`Accept-Language`/`Sec-Fetch-*`/`Sec-CH-UA-*` header presence & consistency, and `/24` (IPv4) or `/48` (IPv6) IP prefix. Any client-submitted `score` or `verdict` MUST be ignored for pass/fail decisions (score it `0` server-side; log only for telemetry).
2. **F2 — Cross-Layer Consistency Checks (UA vs. TLS vs. Client Hints vs. Headers):**
   Reuse `estrogen`'s `detect.ts` signal taxonomy and weights, but evaluate cross-layer
   contradictions **server-side** (e.g., Chrome `User-Agent` paired with non-Chrome TLS JA4 or
   missing `Sec-Fetch-Mode`/`Sec-CH-UA`; curl/Go/Python TLS fingerprint claiming a desktop browser
   UA; `Accept: */*` without `Accept-Language`).
3. **F3 — Passive Client Hints Opt-In (`Accept-CH`):**
   Emit `Accept-CH: Sec-CH-UA, Sec-CH-UA-Mobile, Sec-CH-UA-Platform, Sec-CH-UA-Arch` on challenge
   and interstitial responses (mirroring `arkoselabs.roblox.com`) to enable passive browser-vs-UA
   consistency verification without extra JS round trips.
4. **F4 — Clearance Cookie Bound to Server Fingerprint & Challenge (Not Just UA):**
   Extend `estrogen`'s clearance cookie (`__estrogen_fw` / `__hw_clearance`) MAC from
   `HMAC(K, "cl:" + rayId + ":" + expiresAt + ":" + uaHash)` to
   `HMAC(K, "cl:" + rayId + ":" + expiresAt + ":" + fp_hash + ":" + ip_prefix_hash)` with
   `HttpOnly; Secure; SameSite=Lax`. A cookie replayed from a different TLS stack, header profile,
   or IP prefix MUST be rejected and re-challenged.
5. **F5 — Optional Non-Extractable WebCrypto Session Binding (HBA-Inspired, High-Value Routes):**
   For high-value authenticated or repeat-abuse routes, support an optional non-extractable WebCrypto
   ECDSA P-256 key stored in IndexedDB (mirroring Roblox's `hbaDB` / `x-bound-auth-token` pattern)
   signing `(timestamp | method | path | body_sha256)` against a server-issued nonce, preventing
   clearance/session cookie theft and replay from headless HTTP farms.
6. **F6 — Minimal, Privacy-Respecting Client Signals Verified Against Server Clock:**
   Where the interstitial collects lightweight browser signals (e.g., `webdriver`, `plugins`,
   `languages`, `hardwareConcurrency`, `WebGL` renderer, `Notification.permission` mismatch, pointer
   event timing), send **raw structured observations** (never a pre-summed score) over the
   challenge verification POST, hash/verify them server-side, and cross-check timing against
   `server_now - issuedAt`.
7. **F7 — Per-Fingerprint & Per-IP Reputation, Rate Limits & Escalation:**
   Maintain bounded, TTL-evicted counters keyed by both `ip_prefix` and `fp_hash` (shared across
   workers). Automatically step up challenge tier (Tier 0 PoW -> Tier 1 single-wave visual -> Tier 2
   multi-wave visual -> `429` lockout with `Retry-After`) as failure or request velocity rises.
8. **F8 — Zero Third-Party Fingerprinting Dependencies:**
   All TLS/HTTP2/header fingerprinting and HMAC cookie binding MUST live in-tree in pure C11 inside
   holyWisp with zero external SaaS collectors (unlike Roblox's Arkose/PerimeterX/ThreatMetrix
   stack), keeping latency sub-millisecond and user telemetry strictly first-party.
