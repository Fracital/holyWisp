#!/usr/bin/env python3
"""Minimal WebDriver BiDi client for driving Firefox over ws://127.0.0.1:9224/session.

Used to run the authenticated Roblox capture against a cloned Firefox profile.
Never prints cookie values or auth tokens: only names, lengths, and shapes.
"""
import asyncio
import json
import sys
import urllib.request

import websockets


class BiDi:
    def __init__(self, url="ws://127.0.0.1:9224/session"):
        self.url = url
        self.ws = None
        self.msg_id = 0
        self.pending = {}
        self.events = []

    async def __aenter__(self):
        self.ws = await websockets.connect(self.url, max_size=64 * 1024 * 1024)
        self.task = asyncio.create_task(self._reader())
        await self.call("session.new", {"capabilities": {}})
        return self

    async def __aexit__(self, *exc):
        try:
            await self.call("session.end", {})
        except Exception:
            pass
        await self.ws.close()

    async def _reader(self):
        async for raw in self.ws:
            msg = json.loads(raw)
            if "id" in msg:
                fut = self.pending.pop(msg["id"], None)
                if fut and not fut.done():
                    fut.set_result(msg)
            else:
                self.events.append(msg)
                if self.events and len(self.events) > 20000:
                    del self.events[:10000]

    async def call(self, method, params=None, timeout=30):
        self.msg_id += 1
        mid = self.msg_id
        fut = asyncio.get_event_loop().create_future()
        self.pending[mid] = fut
        await self.ws.send(json.dumps({"id": mid, "method": method, "params": params or {}}))
        resp = await asyncio.wait_for(fut, timeout=timeout)
        if "error" in resp:
            raise RuntimeError(f"{method} -> {resp['error']}")
        return resp.get("result", {})

    async def eval(self, ctx, expr, await_promise=True):
        r = await self.call(
            "script.evaluate",
            {
                "expression": expr,
                "target": {"context": ctx},
                "awaitPromise": await_promise,
            },
        )
        return r

    def drain_events(self, method=None):
        if method is None:
            out = self.events
            self.events = []
            return out
        out = [e for e in self.events if e.get("method") == method]
        self.events = [e for e in self.events if e.get("method") != method]
        return out


def http_json(url, timeout=10):
    with urllib.request.urlopen(url, timeout=timeout) as r:
        return json.loads(r.read().decode())


if __name__ == "__main__":
    async def main():
        async with BiDi() as b:
            tree = await b.call("browsingContext.getTree", {})
            ctxs = tree.get("contexts", [])
            print("contexts:", [(c.get("context"), c.get("url")) for c in ctxs])
            if not ctxs:
                return
            ctx = ctxs[0]["context"]
            nav = await b.call("browsingContext.navigate", {"context": ctx, "url": sys.argv[1] if len(sys.argv) > 1 else "about:blank", "wait": "complete"}, timeout=60)
            print("nav:", json.dumps(nav)[:300])
            res = await b.eval(ctx, "JSON.stringify({t:document.title,u:location.href,txt:(document.body?document.body.innerText.slice(0,400):'')})")
            print("eval:", json.dumps(res)[:1200])

    asyncio.run(main())
