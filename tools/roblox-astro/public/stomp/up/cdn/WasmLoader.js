/* eslint-disable */
"use strict";
(() => {
  // Same-origin WasmLoader for holyWisp Roblox Web.
  // Resolves all engine assets strictly from same-origin /stomp/up/cdn (no outbound *.rbxcdn.com).
  const PLAYER_SCRIPT = "WasmPlayer.js?v=10";

  const loaderBase = (() => {
    const tag = document.currentScript;
    if (tag instanceof HTMLScriptElement && tag.src) {
      try {
        const u = new URL(".", tag.src);
        if (u.origin === location.origin) {
          return u.href.replace(/\/$/, "");
        }
      } catch {
        // fall through to same-origin default
      }
    }
    return new URL("/stomp/up/cdn", location.href).href.replace(/\/$/, "");
  })();

  const apiBaseUrls = {
    prod: {
      clientSettingsHost: location.host,
      settingsFlagsHost: location.host,
      setupCdnBase: loaderBase,
      websiteHost: location.host,
    },
    st1: {
      clientSettingsHost: location.host,
      settingsFlagsHost: location.host,
      setupCdnBase: loaderBase,
      websiteHost: location.host,
    },
    st2: {
      clientSettingsHost: location.host,
      settingsFlagsHost: location.host,
      setupCdnBase: loaderBase,
      websiteHost: location.host,
    },
    st3: {
      clientSettingsHost: location.host,
      settingsFlagsHost: location.host,
      setupCdnBase: loaderBase,
      websiteHost: location.host,
    },
  };

  function isServerName(value) {
    return typeof value === "string" && Object.prototype.hasOwnProperty.call(apiBaseUrls, value);
  }

  function resolveSameOriginBase(raw) {
    if (typeof raw === "string" && raw) {
      try {
        const u = new URL(raw, location.href);
        if (u.origin === location.origin) {
          return u.href.replace(/\/$/, "");
        }
      } catch {
        // ignore invalid URL
      }
    }
    return loaderBase;
  }

  async function resolveLoaderContext() {
    const host = window.robloxWasmHostConfig || { server: "prod", useCdnBinary: false };
    const server = isServerName(host.server) ? host.server : "prod";
    const engineBase = resolveSameOriginBase(host.cdnBase || loaderBase);
    const workerStubUrl = host.workerStubUrl !== void 0
      ? new URL(host.workerStubUrl, location.href).href
      : `${engineBase}/stub.js`;
    return {
      engineBase,
      channel: null,
      server,
      workerStubUrl,
    };
  }

  function showEngineLoadError() {
    const message = "Failed to load engine. Please reload the page.";
    const status = document.getElementById("status");
    if (status) status.textContent = message;
    const overlay = document.getElementById("loading-overlay");
    const errorPanel = overlay?.querySelector(".loading-error-panel");
    if (!overlay || !errorPanel) return;
    const title = document.getElementById("loading-error-title");
    const errorMessage = document.getElementById("loading-error-message");
    if (title) title.textContent = "Error";
    if (errorMessage) errorMessage.textContent = message;
    document.getElementById("loading-error-leave")?.addEventListener("click", () => {
      window.close();
      window.location.replace("about:blank");
    });
    errorPanel.hidden = false;
    overlay.classList.add("loading-failed");
    overlay.setAttribute("aria-label", "Unable to start Roblox");
    overlay.setAttribute("aria-busy", "false");
  }

  (async () => {
    const context = await resolveLoaderContext();
    window.__wasmLoaderContext = context;
    const playerUrl = `${context.engineBase}/${PLAYER_SCRIPT}`;
    const script = document.createElement("script");
    script.crossOrigin = "anonymous";
    script.src = playerUrl;
    script.onerror = () => {
      console.error(`[WasmLoader] Failed to load ${playerUrl}`);
      showEngineLoadError();
    };
    (document.body || document.head || document.documentElement).appendChild(script);
  })().catch((err) => {
    console.error("[WasmLoader] Engine resolution failed", err);
    showEngineLoadError();
  });
})();
