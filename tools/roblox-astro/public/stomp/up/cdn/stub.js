/* eslint-disable */
"use strict";
(() => {
  // Same-origin WebClient pthread worker stub.
  const params = new URLSearchParams(self.location.search);
  const src = params.get("src");
  if (!src) throw new Error("[stub] missing src parameter");
  const engineScriptUrl = new URL(src, self.location.href);
  if (engineScriptUrl.origin !== self.location.origin) {
    throw new Error(`[stub] refusing to load cross-origin engine script from ${engineScriptUrl.href}`);
  }
  self.__rbxOrigin = self.location.origin;
  const wt = params.get("wt");
  if (wt) {
    try {
      const wtUrl = new URL(wt, self.location.href);
      if (
        (wtUrl.protocol === "wss:" || wtUrl.protocol === "ws:") &&
        wtUrl.host === self.location.host &&
        wtUrl.pathname === "/wt-relay"
      ) {
        self.__rbxWtRelayUrl = wtUrl.href;
      }
    } catch {
      // ignore invalid wt query param
    }
  }
  importScripts(engineScriptUrl.href);
})();
