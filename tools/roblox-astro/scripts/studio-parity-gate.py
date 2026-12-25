#!/usr/bin/env python3
"""Roblox Studio 0.578 Parity Gate.

Reads the IDA-derived UI spec (docs/studio-0578-ida-ui-spec.json) and audits:
  1. Spec JSON shape and top-level coverage counts (themes, fonts, geometry,
     dialogs, contextMenus, ribbon).
  2. Ribbon items: spec ribbon.tabs dict (excluding separators) + contextualTabs
     compared against studio-ribbon-registry.ts (STUDIO_RIBBON_ITEMS) and the
     live UI source (studio-wasm-ui.ts) including isUnimplementedRibbonBtn and
     #st-collab-btn disabled gates.
  3. Zombie stubs: logOnlyAction(...) and "not wired to (the )?engine yet"
     strings across tools/roblox-astro/src/lib/*.ts.
  4. Event contract: literal dispatchEvent(N, ...) in studio-wasm-ui.ts (with
     sibling src/lib/*.ts callers noted) vs top-level case Nu: in
     rbx_studio_wasm_ui_event() in src/studio_decomp/wasm_ui_driver.c, plus
     case 9u sub-actions in ui_handle_verb() reported separately.
  5. Views / dialogs / contextMenus: STUDIO_VIEWS in studio-views.ts compared
     against spec dialogs (11) and contextMenus (2), with studio-modals.ts
     presence noted in receipts.

Outputs a readable text table to stdout and writes studio-parity-gate.json
next to this script. Exits nonzero if any item is DEAD or MISSING.
"""

from __future__ import annotations

import json
import re
import sys
from collections import Counter, defaultdict
from pathlib import Path
from typing import Any

SCRIPT_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parents[2]

SPEC_PATH = REPO_ROOT / "docs" / "studio-0578-ida-ui-spec.json"
LIB_DIR = REPO_ROOT / "tools" / "roblox-astro" / "src" / "lib"
REGISTRY_PATH = LIB_DIR / "studio-ribbon-registry.ts"
WASM_UI_PATH = LIB_DIR / "studio-wasm-ui.ts"
VIEWS_PATH = LIB_DIR / "studio-views.ts"
MODALS_PATH = LIB_DIR / "studio-modals.ts"
CONTEXT_MENUS_PATH = LIB_DIR / "studio-context-menus.ts"
CONTEXTUAL_TABS_PATH = LIB_DIR / "studio-contextual-tabs.ts"
NATIVE_INPUT_PATH = LIB_DIR / "studio-native-input.ts"
VIEWPORT_PATH = LIB_DIR / "studio-webgl-viewport.ts"
DRIVER_C_PATH = REPO_ROOT / "src" / "studio_decomp" / "wasm_ui_driver.c"
HOST_API_C_PATH = REPO_ROOT / "src" / "studio_decomp" / "wasm_host_api.c"
JSON_OUT_PATH = SCRIPT_DIR / "studio-parity-gate.json"


def rel(path: Path) -> str:
    try:
        return path.relative_to(REPO_ROOT).as_posix()
    except ValueError:
        return str(path)


def line_of(text: str, offset: int) -> int:
    return text.count("\n", 0, offset) + 1


def extract_brace_block(text: str, open_brace_idx: int) -> tuple[str, int]:
    """Return (substring including matching braces, end_index_exclusive)."""
    depth = 0
    in_str: str | None = None
    in_line_comment = False
    in_block_comment = False
    i = open_brace_idx
    n = len(text)
    while i < n:
        ch = text[i]
        nxt = text[i + 1] if i + 1 < n else ""
        if in_line_comment:
            if ch == "\n":
                in_line_comment = False
        elif in_block_comment:
            if ch == "*" and nxt == "/":
                in_block_comment = False
                i += 1
        elif in_str is not None:
            if ch == "\\":
                i += 1
            elif ch == in_str:
                in_str = None
        else:
            if ch == "/" and nxt == "/":
                in_line_comment = True
                i += 1
            elif ch == "/" and nxt == "*":
                in_block_comment = True
                i += 1
            elif ch in ("'", '"', "`"):
                in_str = ch
            elif ch == "{":
                depth += 1
            elif ch == "}":
                depth -= 1
                if depth == 0:
                    return text[open_brace_idx : i + 1], i + 1
        i += 1
    return text[open_brace_idx:], n


def extract_bracket_block(text: str, open_idx: int) -> tuple[str, int]:
    """Return (substring including matching brackets, end_index_exclusive)."""
    depth = 0
    in_str: str | None = None
    in_line_comment = False
    in_block_comment = False
    i = open_idx
    n = len(text)
    while i < n:
        ch = text[i]
        nxt = text[i + 1] if i + 1 < n else ""
        if in_line_comment:
            if ch == "\n":
                in_line_comment = False
        elif in_block_comment:
            if ch == "*" and nxt == "/":
                in_block_comment = False
                i += 1
        elif in_str is not None:
            if ch == "\\":
                i += 1
            elif ch == in_str:
                in_str = None
        else:
            if ch == "/" and nxt == "/":
                in_line_comment = True
                i += 1
            elif ch == "/" and nxt == "*":
                in_block_comment = True
                i += 1
            elif ch in ("'", '"', "`"):
                in_str = ch
            elif ch == "[":
                depth += 1
            elif ch == "]":
                depth -= 1
                if depth == 0:
                    return text[open_idx : i + 1], i + 1
        i += 1
    return text[open_idx:], n


def parse_spec_ribbon(spec: dict[str, Any]) -> tuple[list[dict[str, Any]], list[str], dict[str, Any]]:
    ribbon = spec.get("ribbon", {})
    tabs_raw = ribbon.get("tabs", {})
    contextual = list(ribbon.get("contextualTabs", []))
    primary_order = list(ribbon.get("primaryTabOrder", []))

    items: list[dict[str, Any]] = []
    tab_stats: dict[str, dict[str, Any]] = {}
    total_raw = 0
    total_sep = 0

    if isinstance(tabs_raw, dict):
        for tab_key, tab_val in tabs_raw.items():
            groups = tab_val.get("groups", []) if isinstance(tab_val, dict) else []
            t_raw = 0
            t_sep = 0
            for grp in groups:
                grp_name = grp.get("name", "")
                for it in grp.get("items", []):
                    t_raw += 1
                    total_raw += 1
                    kind = it.get("kind", "unknown")
                    if kind == "separator":
                        t_sep += 1
                        total_sep += 1
                        continue
                    item_id = it.get("id") or it.get("action") or f"{tab_key}:{grp_name}:{t_raw}"
                    label = it.get("text") or it.get("label") or item_id
                    items.append(
                        {
                            "tab": tab_key,
                            "group": grp_name,
                            "id": str(item_id),
                            "action": str(it.get("action") or ""),
                            "kind": str(kind),
                            "label": str(label),
                        }
                    )
            tab_stats[tab_key] = {
                "name": tab_val.get("name", tab_key) if isinstance(tab_val, dict) else tab_key,
                "groups": len(groups),
                "rawItems": t_raw,
                "separators": t_sep,
                "controls": t_raw - t_sep,
            }

    shape = {
        "ribbonType": type(ribbon).__name__,
        "tabsType": type(tabs_raw).__name__,
        "primaryTabOrder": primary_order,
        "contextualTabs": contextual,
        "tabCount": len(tabs_raw) if isinstance(tabs_raw, dict) else 0,
        "totalRawItems": total_raw,
        "totalSeparators": total_sep,
        "totalControls": total_raw - total_sep,
        "tabs": tab_stats,
    }
    return items, contextual, shape


def parse_registry(registry_text: str) -> list[dict[str, Any]]:
    m = re.search(r"export\s+const\s+STUDIO_RIBBON_ITEMS\s*:\s*[^=]+=\s*\[", registry_text)
    if not m:
        return []
    open_idx = m.end() - 1
    block, _ = extract_bracket_block(registry_text, open_idx)
    base_offset = open_idx

    items: list[dict[str, Any]] = []
    i = 1
    n = len(block) - 1
    while i < n:
        if block[i] == "{":
            obj_txt, end_i = extract_brace_block(block, i)
            obj_line = line_of(registry_text, base_offset + i)
            id_m = re.search(r"\bid:\s*'([^']*)'", obj_txt)
            if id_m:
                label_m = re.search(r"\blabel:\s*'([^']*)'", obj_txt)
                tab_m = re.search(r"\btab:\s*'([^']*)'", obj_txt)
                grp_m = re.search(r"\bgroup:\s*'([^']*)'", obj_txt)
                status_m = re.search(r"\bstatus:\s*'([^']*)'", obj_txt)
                req_cap_m = re.search(r"\brequiredCapability:\s*'([^']*)'", obj_txt)
                alias_of_m = re.search(r"\baliasOf:\s*'([^']*)'", obj_txt)
                ev_kind_m = re.search(r"\beventKind:\s*([A-Za-z0-9_.]+)", obj_txt)
                log_m = re.search(r"logOnlyAction\s*\(\s*'([^']*)'", obj_txt)
                log_line = (
                    line_of(registry_text, base_offset + i + log_m.start()) if log_m else None
                )
                items.append(
                    {
                        "id": id_m.group(1),
                        "label": label_m.group(1) if label_m else id_m.group(1),
                        "tab": tab_m.group(1) if tab_m else "",
                        "group": grp_m.group(1) if grp_m else "",
                        "status": status_m.group(1) if status_m else "UNKNOWN",
                        "requiredCapability": req_cap_m.group(1) if req_cap_m else "",
                        "aliasOf": alias_of_m.group(1) if alias_of_m else "",
                        "eventKind": ev_kind_m.group(1) if ev_kind_m else "",
                        "line": obj_line,
                        "isLogOnly": log_m is not None,
                        "logLine": log_line,
                        "logMsg": log_m.group(1) if log_m else "",
                    }
                )
            i = end_i
        else:
            i += 1
    return items


def parse_unimplemented_gate(wasm_ui_text: str) -> dict[str, Any]:
    """Parse isUnimplementedRibbonBtn(b) rules from studio-wasm-ui.ts."""
    m = re.search(r"function\s+isUnimplementedRibbonBtn\s*\([^)]*\)\s*:\s*boolean\s*\{", wasm_ui_text)
    if not m:
        return {
            "present": False,
            "line": None,
            "exactLabels": set(),
            "exactActions": set(),
            "exactIds": set(),
            "includesActions": set(),
            "includesIds": set(),
        }
    open_idx = m.end() - 1
    body, _ = extract_brace_block(wasm_ui_text, open_idx)
    fn_line = line_of(wasm_ui_text, m.start())

    exact_labels = set(re.findall(r"lbl\s*===\s*'([^']+)'", body))
    exact_actions = set(re.findall(r"act\s*===\s*'([^']+)'", body))
    exact_ids = set(re.findall(r"id\s*===\s*'([^']+)'", body))
    includes_actions = set(re.findall(r"act\.includes\(\s*'([^']+)'\s*\)", body))
    includes_ids = set(re.findall(r"id\.includes\(\s*'([^']+)'\s*\)", body))

    return {
        "present": True,
        "line": fn_line,
        "exactLabels": exact_labels,
        "exactActions": exact_actions,
        "exactIds": exact_ids,
        "includesActions": includes_actions,
        "includesIds": includes_ids,
    }


def matches_unimpl_gate(gate: dict[str, Any], item_id: str, action: str, label: str) -> bool:
    if not gate["present"]:
        return False
    lbl = label.strip().lower()
    idl = item_id.strip().lower()
    act = action.strip().lower()
    if lbl in gate["exactLabels"]:
        return True
    if act and act in gate["exactActions"]:
        return True
    if idl and idl in gate["exactIds"]:
        return True
    if idl and idl in gate["exactActions"]:
        return True
    if any(tok in act for tok in gate["includesActions"]) or any(
        tok in idl for tok in gate["includesActions"]
    ):
        return True
    if any(tok in idl for tok in gate["includesIds"]) or any(
        tok in act for tok in gate["includesIds"]
    ):
        return True
    return False


def scan_zombie_stubs() -> list[dict[str, Any]]:
    pat = re.compile(
        r"logOnlyAction\s*\(|is not wired to the engine yet|Not wired to engine yet|isUnimplementedRibbonBtn",
        re.IGNORECASE,
    )
    hits: list[dict[str, Any]] = []
    for path in sorted(LIB_DIR.glob("*.ts")):
        text = path.read_text(encoding="utf-8", errors="replace")
        for lineno, line in enumerate(text.splitlines(), start=1):
            m = pat.search(line)
            if m:
                hits.append(
                    {
                        "file": rel(path),
                        "line": lineno,
                        "match": m.group(0),
                        "snippet": line.strip()[:140],
                    }
                )
    return hits


def parse_c_cases(driver_text: str) -> tuple[dict[int, int], dict[int, int]]:
    """Return (top_level_event_cases, verb_subaction_cases) mapping id -> line."""
    top_cases: dict[int, int] = {}
    verb_cases: dict[int, int] = {}

    ev_m = re.search(r"uint32_t\s+rbx_studio_wasm_ui_event\s*\([^)]*\)\s*\{", driver_text)
    if ev_m:
        body, _ = extract_brace_block(driver_text, ev_m.end() - 1)
        base = ev_m.end() - 1
        for cm in re.finditer(r"^\s*case\s+(\d+)u\s*:", body, re.MULTILINE):
            top_cases.setdefault(int(cm.group(1)), line_of(driver_text, base + cm.start()))

    verb_m = re.search(r"static\s+uint32_t\s+ui_handle_verb\s*\([^)]*\)\s*\{", driver_text)
    if verb_m:
        body, _ = extract_brace_block(driver_text, verb_m.end() - 1)
        base = verb_m.end() - 1
        for cm in re.finditer(r"^\s*case\s+(\d+)u\s*:", body, re.MULTILINE):
            verb_cases.setdefault(int(cm.group(1)), line_of(driver_text, base + cm.start()))
        # ui_handle_verb also delegates ids 1..10 via `if (id >= 1u && id <= 10u)`
        if re.search(r"id\s*>=\s*1u\s*&&\s*id\s*<=\s*10u", body):
            fallback_line = line_of(driver_text, base + body.find("id >= 1u"))
            for vid in range(1, 11):
                verb_cases.setdefault(vid, fallback_line)

    return top_cases, verb_cases


def parse_verb_top_aliases(driver_text: str) -> dict[int, tuple[int, str, int]]:
    """Map case-9u sub-action id -> (top_level_event_id, helper_fn, top_level_line).

    Detects single-statement `return helper();` cases shared verbatim between
    `ui_handle_verb()` and `rbx_studio_wasm_ui_event()` (e.g. 28u/29u mirroring
    top-level 20u/21u for ui_do_undo()/ui_do_redo()).
    """
    top_by_fn: dict[str, tuple[int, int]] = {}
    ev_m = re.search(r"uint32_t\s+rbx_studio_wasm_ui_event\s*\([^)]*\)\s*\{", driver_text)
    if ev_m:
        body, _ = extract_brace_block(driver_text, ev_m.end() - 1)
        base = ev_m.end() - 1
        pat = re.compile(
            r"^\s*case\s+(\d+)u\s*:(?:[ \t]*/\*[^*]*\*/)?\s*\n\s*return\s+([a-zA-Z_]\w*)\s*\(\s*\)\s*;",
            re.MULTILINE,
        )
        for m in pat.finditer(body):
            top_by_fn.setdefault(m.group(2), (int(m.group(1)), line_of(driver_text, base + m.start())))

    aliases: dict[int, tuple[int, str, int]] = {}
    verb_m = re.search(r"static\s+uint32_t\s+ui_handle_verb\s*\([^)]*\)\s*\{", driver_text)
    if verb_m:
        body, _ = extract_brace_block(driver_text, verb_m.end() - 1)
        pat = re.compile(
            r"^\s*case\s+(\d+)u\s*:(?:[ \t]*/\*[^*]*\*/)?\s*\n\s*return\s+([a-zA-Z_]\w*)\s*\(\s*\)\s*;",
            re.MULTILINE,
        )
        for m in pat.finditer(body):
            sub_id = int(m.group(1))
            fn = m.group(2)
            if fn in top_by_fn:
                top_id, top_ln = top_by_fn[fn]
                aliases[sub_id] = (top_id, fn, top_ln)
    return aliases


def parse_ts_dispatch_events(text: str) -> tuple[dict[int, list[int]], dict[int, list[int]]]:
    """Return (event_id -> [lines], case9_sub_id -> [lines])."""
    ev_lines: dict[int, list[int]] = defaultdict(list)
    sub9_lines: dict[int, list[int]] = defaultdict(list)

    for m in re.finditer(r"\bdispatchEvent\s*\(\s*(\d+)\b(?:\s*,\s*(\d+)\b)?", text):
        ev = int(m.group(1))
        ln = line_of(text, m.start())
        ev_lines[ev].append(ln)
        if ev == 9 and m.group(2) is not None:
            sub9_lines[int(m.group(2))].append(ln)

    return dict(ev_lines), dict(sub9_lines)


def parse_views(views_text: str) -> list[dict[str, Any]]:
    m = re.search(r"export\s+const\s+STUDIO_VIEWS\s*:\s*[^=]+=\s*\[", views_text)
    if not m:
        return []
    open_idx = m.end() - 1
    block, _ = extract_bracket_block(views_text, open_idx)
    base_offset = open_idx

    views: list[dict[str, Any]] = []
    i = 1
    n = len(block) - 1
    while i < n:
        if block[i] == "{":
            obj_txt, end_i = extract_brace_block(block, i)
            obj_line = line_of(views_text, base_offset + i)
            id_m = re.search(r"\bid:\s*'([^']*)'", obj_txt)
            if id_m:
                label_m = re.search(r"\blabel:\s*'([^']*)'", obj_txt)
                status_m = re.search(r"\bstatus:\s*'([^']*)'", obj_txt)
                req_cap_m = re.search(r"\brequiredCapability:\s*'([^']*)'", obj_txt)
                host_m = re.search(r"\bhost:\s*'([^']*)'", obj_txt)
                rib_m = re.search(r"\bribbonAction:\s*'([^']*)'", obj_txt)
                views.append(
                    {
                        "id": id_m.group(1),
                        "label": label_m.group(1) if label_m else id_m.group(1),
                        "status": status_m.group(1) if status_m else "UNKNOWN",
                        "requiredCapability": req_cap_m.group(1) if req_cap_m else "",
                        "host": host_m.group(1) if host_m else "",
                        "ribbonAction": rib_m.group(1) if rib_m else "",
                        "line": obj_line,
                    }
                )
            i = end_i
        else:
            i += 1
    return views


def parse_verb_labels(
    driver_text: str, host_api_text: str, spec_ribbon_items: list[dict[str, Any]], wasm_ui_text: str
) -> dict[int, dict[str, str]]:
    """Derive human-readable labels and action names for case-9u sub-actions."""
    labels: dict[int, dict[str, str]] = {}
    spec_by_action = {s["action"]: s for s in spec_ribbon_items if s.get("action")}

    verb_m = re.search(r"static\s+uint32_t\s+ui_handle_verb\s*\([^)]*\)\s*\{", driver_text)
    if verb_m:
        body, _ = extract_brace_block(driver_text, verb_m.end() - 1)
        for cm in re.finditer(r"^\s*case\s+(\d+)u\s*:\s*\{?\s*(?:/\*\s*([^*]+?)\s*\*/)?", body, re.MULTILINE):
            vid = int(cm.group(1))
            if cm.group(2):
                labels.setdefault(vid, {})["driverComment"] = cm.group(2).strip()

    disp_m = re.search(r"uint32_t\s+rbx_studio_wasm_dispatch_verb\s*\([^)]*\)\s*\{", host_api_text)
    if disp_m:
        body, _ = extract_brace_block(host_api_text, disp_m.end() - 1)
        case_spans = list(re.finditer(r"^\s*case\s+(\d+)u\s*:", body, re.MULTILINE))
        for idx, cm in enumerate(case_spans):
            vid = int(cm.group(1))
            end = case_spans[idx + 1].start() if idx + 1 < len(case_spans) else len(body)
            chunk = body[cm.end() : end]
            act_m = re.search(r'rbx_ribbon_mw_trigger_action\s*\([^,]+,\s*"([^"]+)"\)', chunk)
            fn_m = re.search(r"\b(rbx_[a-z0-9_]+_verb_do_it)\s*\(", chunk)
            info = labels.setdefault(vid, {})
            if act_m:
                act = act_m.group(1)
                info["action"] = act
                if act in spec_by_action:
                    s = spec_by_action[act]
                    info["specRef"] = f"{s['tab']}/{s['group']}:{s['id']}"
                ui_m = re.search(re.escape(act), wasm_ui_text)
                if ui_m:
                    info["uiRef"] = f"{rel(WASM_UI_PATH)}:{line_of(wasm_ui_text, ui_m.start())}"
            if fn_m:
                info["cFn"] = fn_m.group(1)

    return labels


def normalize_dialog_slug(name: str) -> list[str]:
    low = name.strip().lower()
    slug = re.sub(r"[^a-z0-9]+", "_", low).strip("_")
    aliases = {
        "brickcolor": ["brick_color", "color_picker"],
        "material": ["material_picker", "material_manager"],
        "publish_to_roblox": ["publish_to_roblox", "publishing"],
        "manage_plugins": ["manage_plugins", "plugins"],
        # Spec names this dialog 'About Roblox Studio' (slug 'about_roblox_studio'),
        # while the live implementation in studio-modals.ts:140, :1305, :1310,
        # :2338-2339 uses the key 'about_studio'.
        "about_roblox_studio": ["about_studio", "about_roblox_studio", "about"],
    }
    return aliases.get(slug, [slug])


def main() -> int:
    spec = json.loads(SPEC_PATH.read_text(encoding="utf-8"))
    registry_text = REGISTRY_PATH.read_text(encoding="utf-8")
    wasm_ui_text = WASM_UI_PATH.read_text(encoding="utf-8")
    views_text = VIEWS_PATH.read_text(encoding="utf-8")
    modals_text = MODALS_PATH.read_text(encoding="utf-8")
    driver_text = DRIVER_C_PATH.read_text(encoding="utf-8")
    host_api_text = HOST_API_C_PATH.read_text(encoding="utf-8")

    # 1. Spec shape & top-level counts
    spec_ribbon_items, contextual_tabs, ribbon_shape = parse_spec_ribbon(spec)
    spec_counts = {
        "themes": len(spec.get("themes", {})),
        "fonts": len(spec.get("fonts", {})),
        "geometry": len(spec.get("geometry", {})),
        "dialogs": len(spec.get("dialogs", {})),
        "contextMenus": len(spec.get("contextMenus", {})),
        "ribbonPrimaryTabs": len(ribbon_shape["primaryTabOrder"]),
        "ribbonContextualTabs": len(contextual_tabs),
        "ribbonRawItems": ribbon_shape["totalRawItems"],
        "ribbonSeparators": ribbon_shape["totalSeparators"],
        "ribbonControlItems": ribbon_shape["totalControls"],
    }

    # 2. Parse registry, unimpl gate, zombie stubs, ribbonGroups render site
    reg_items = parse_registry(registry_text)
    reg_by_id: dict[str, list[dict[str, Any]]] = defaultdict(list)
    for it in reg_items:
        reg_by_id[it["id"]].append(it)

    gate = parse_unimplemented_gate(wasm_ui_text)
    zombie_hits = scan_zombie_stubs()

    items_out: list[dict[str, Any]] = []

    # Check live UI ribbon rendering source & static disabled controls
    rg_m = re.search(r"st\.ribbonGroups\?\.\[st\.activeTab\]", wasm_ui_text)
    rg_line = line_of(wasm_ui_text, rg_m.start()) if rg_m else None
    collab_m = re.search(r'id="st-collab-btn"[^>]*disabled', wasm_ui_text)
    collab_line = line_of(wasm_ui_text, collab_m.start()) if collab_m else None
    collab_dead_m = re.search(r"collabBtn\.addEventListener\('click'[\s\S]{0,120}return;", wasm_ui_text)
    collab_dead_line = line_of(wasm_ui_text, collab_dead_m.start()) if collab_dead_m else None
    if collab_line is not None:
        receipt = f"{rel(WASM_UI_PATH)}:{collab_line}"
        if collab_dead_line is not None:
            receipt += f" (dead listener :{collab_dead_line})"
        items_out.append(
            {
                "area": "chrome",
                "id": "st-collab-btn",
                "label": "Collaborate",
                "state": "DEAD",
                "receipt": receipt,
            }
        )

    # Registry items wired check
    for rit in reg_items:
        rid = rit["id"]
        in_gate = matches_unimpl_gate(gate, rid, rid, rit["label"])
        if rit["isLogOnly"]:
            state = "DEAD"
            receipt = f"{rel(REGISTRY_PATH)}:{rit['logLine']} (logOnlyAction)"
        elif in_gate:
            state = "DEAD"
            receipt = f"{rel(WASM_UI_PATH)}:{gate['line']} (isUnimplementedRibbonBtn)"
        elif rit["status"] == "CAPABILITY-GATED":
            state = "CAPABILITY-GATED"
            cap = rit["requiredCapability"] or "unspecified"
            alias_note = f", aliasOf={rit['aliasOf']}" if rit["aliasOf"] else ""
            receipt = f"{rel(REGISTRY_PATH)}:{rit['line']} (requiredCapability={cap}{alias_note})"
        elif rit["status"] == "DEAD":
            state = "DEAD"
            receipt = f"{rel(REGISTRY_PATH)}:{rit['line']} (status={rit['status']})"
        elif rit["status"] == "MISSING":
            state = "MISSING"
            receipt = f"{rel(REGISTRY_PATH)}:{rit['line']} (status=MISSING)"
        else:
            # Verify whether the UI source actually references this action id or event
            if rid in wasm_ui_text or rid in driver_text:
                state = "WORKING"
                ref_m = re.search(re.escape(rid), wasm_ui_text)
                if ref_m:
                    receipt = f"{rel(WASM_UI_PATH)}:{line_of(wasm_ui_text, ref_m.start())}"
                else:
                    dref_m = re.search(re.escape(rid), driver_text)
                    receipt = f"{rel(DRIVER_C_PATH)}:{line_of(driver_text, dref_m.start())}"
            else:
                state = "DEAD"
                receipt = f"{rel(REGISTRY_PATH)}:{rit['line']} (no reference in studio-wasm-ui.ts or wasm_ui_driver.c)"
        items_out.append(
            {
                "area": "ribbon-registry",
                "id": rid,
                "label": rit["label"],
                "state": state,
                "receipt": receipt,
            }
        )

    # Spec ribbon items compared against registry + live UI source
    spec_ids = {s["id"] for s in spec_ribbon_items}
    for sit in spec_ribbon_items:
        sid = sit["id"]
        sact = sit["action"] or sid
        in_gate = matches_unimpl_gate(gate, sid, sact, sit["label"])
        reg_matches = reg_by_id.get(sid) or reg_by_id.get(sact)
        in_driver = (sid in driver_text) or (sact in driver_text)
        in_wasm_ui = (sid in wasm_ui_text) or (sact in wasm_ui_text)

        if in_gate:
            state = "DEAD"
            receipt = f"{rel(WASM_UI_PATH)}:{gate['line']} (isUnimplementedRibbonBtn)"
        elif reg_matches:
            primary = reg_matches[0]
            if primary["isLogOnly"]:
                state = "DEAD"
                receipt = f"{rel(REGISTRY_PATH)}:{primary['logLine']} (logOnlyAction)"
            elif primary["status"] == "CAPABILITY-GATED":
                state = "CAPABILITY-GATED"
                cap = primary["requiredCapability"] or "unspecified"
                alias_note = f", aliasOf={primary['aliasOf']}" if primary["aliasOf"] else ""
                receipt = f"{rel(REGISTRY_PATH)}:{primary['line']} (requiredCapability={cap}{alias_note})"
            elif primary["status"] == "DEAD":
                state = "DEAD"
                receipt = f"{rel(REGISTRY_PATH)}:{primary['line']} (registry status={primary['status']})"
            elif primary["status"] == "MISSING":
                state = "MISSING"
                receipt = f"{rel(REGISTRY_PATH)}:{primary['line']} (registry status=MISSING)"
            elif in_wasm_ui or in_driver:
                state = "WORKING"
                if in_wasm_ui:
                    hit = re.search(re.escape(sid) + "|" + re.escape(sact), wasm_ui_text)
                    receipt = f"{rel(WASM_UI_PATH)}:{line_of(wasm_ui_text, hit.start())}" if hit else rel(WASM_UI_PATH)
                else:
                    hit = re.search(re.escape(sid) + "|" + re.escape(sact), driver_text)
                    receipt = f"{rel(DRIVER_C_PATH)}:{line_of(driver_text, hit.start())}" if hit else rel(DRIVER_C_PATH)
            else:
                state = "DEAD"
                receipt = f"{rel(REGISTRY_PATH)}:{primary['line']} (no UI/driver reference)"
        elif in_driver or in_wasm_ui:
            state = "MISSING"
            src_path = WASM_UI_PATH if in_wasm_ui else DRIVER_C_PATH
            src_text = wasm_ui_text if in_wasm_ui else driver_text
            hit = re.search(re.escape(sid) + "|" + re.escape(sact), src_text)
            ln = line_of(src_text, hit.start()) if hit else 1
            receipt = f"{rel(src_path)}:{ln} (absent from studio-ribbon-registry.ts)"
        else:
            state = "MISSING"
            receipt = f"{rel(SPEC_PATH)} (tab={sit['tab']} group={sit['group']}; absent from registry & driver)"
        items_out.append(
            {
                "area": "ribbon-spec",
                "id": sid,
                "label": sit["label"],
                "state": state,
                "receipt": receipt,
            }
        )

    # Contextual tabs: item-level check against studio-contextual-tabs.ts (if present) and ribbon.tabs
    ctabs_text = CONTEXTUAL_TABS_PATH.read_text(encoding="utf-8") if CONTEXTUAL_TABS_PATH.exists() else ""
    for ctab in contextual_tabs:
        ctab_hit = re.search(rf"\bid:\s*'{re.escape(ctab)}'", ctabs_text) if ctabs_text else None
        if ctab_hit:
            items_out.append(
                {
                    "area": "ribbon-contextual",
                    "id": ctab,
                    "label": ctab,
                    "state": "WORKING",
                    "receipt": f"{rel(CONTEXTUAL_TABS_PATH)}:{line_of(ctabs_text, ctab_hit.start())}",
                }
            )
        else:
            note = (
                "absent from studio-contextual-tabs.ts and ribbon.tabs"
                if ctabs_text
                else "studio-contextual-tabs.ts absent; absent from ribbon.tabs"
            )
            items_out.append(
                {
                    "area": "ribbon-contextual",
                    "id": ctab,
                    "label": ctab,
                    "state": "MISSING",
                    "receipt": f"{rel(SPEC_PATH)} (contextualTabs; {note})",
                }
            )

    # 3. Event contract: studio-wasm-ui.ts vs wasm_ui_driver.c
    c_top_cases, c_verb_cases = parse_c_cases(driver_text)
    ui_ev_lines, ui_sub9_lines = parse_ts_dispatch_events(wasm_ui_text)

    sibling_ev_callers: dict[int, list[str]] = defaultdict(list)
    sibling_sub9_callers: dict[int, list[str]] = defaultdict(list)
    for ts_path in sorted(LIB_DIR.glob("*.ts")):
        if ts_path == WASM_UI_PATH:
            continue
        t_ev, t_sub9 = parse_ts_dispatch_events(ts_path.read_text(encoding="utf-8", errors="replace"))
        for ev_id, lns in t_ev.items():
            sibling_ev_callers[ev_id].append(f"{ts_path.name}:{lns[0]}")
        for sv_id, lns in t_sub9.items():
            sibling_sub9_callers[sv_id].append(f"{ts_path.name}:{lns[0]}")

    for ev_id in sorted(c_top_cases):
        c_ln = c_top_cases[ev_id]
        if ev_id in ui_ev_lines:
            state = "WORKING"
            receipt = f"{rel(DRIVER_C_PATH)}:{c_ln} <- {rel(WASM_UI_PATH)}:{ui_ev_lines[ev_id][0]}"
        elif ev_id in sibling_ev_callers:
            state = "WORKING"
            sibs = ", ".join(sibling_ev_callers[ev_id])
            receipt = f"{rel(DRIVER_C_PATH)}:{c_ln} <- {sibs} (not directly in studio-wasm-ui.ts)"
        else:
            state = "DEAD"
            receipt = f"{rel(DRIVER_C_PATH)}:{c_ln} (zero literal dispatchEvent callers)"
        items_out.append(
            {
                "area": "event-top",
                "id": f"case {ev_id}u",
                "label": f"event {ev_id}",
                "state": state,
                "receipt": receipt,
            }
        )

    for ev_id in sorted(ui_ev_lines):
        if ev_id not in c_top_cases:
            items_out.append(
                {
                    "area": "event-top",
                    "id": f"dispatchEvent({ev_id})",
                    "label": f"event {ev_id}",
                    "state": "MISSING",
                    "receipt": f"{rel(WASM_UI_PATH)}:{ui_ev_lines[ev_id][0]} (no case {ev_id}u in wasm_ui_driver.c)",
                }
            )

    # Case 9u sub-actions (ui_handle_verb) reported separately with labels
    verb_labels = parse_verb_labels(driver_text, host_api_text, spec_ribbon_items, wasm_ui_text)
    verb_top_aliases = parse_verb_top_aliases(driver_text)
    aliased_sub9: list[dict[str, Any]] = []
    for sub_id in sorted(c_verb_cases):
        c_ln = c_verb_cases[sub_id]
        vinfo = verb_labels.get(sub_id, {})
        label_parts = []
        if vinfo.get("driverComment"):
            label_parts.append(vinfo["driverComment"])
        if vinfo.get("action"):
            label_parts.append(vinfo["action"])
        desc = " / ".join(label_parts) if label_parts else f"verb {sub_id}"
        alias_info = verb_top_aliases.get(sub_id)
        if sub_id in ui_sub9_lines:
            state = "WORKING"
            receipt = (
                f"{rel(DRIVER_C_PATH)}:{c_ln} <- dispatchEvent(9, {sub_id}) at "
                f"{rel(WASM_UI_PATH)}:{ui_sub9_lines[sub_id][0]}"
            )
        elif sub_id in sibling_sub9_callers:
            state = "WORKING"
            sibs = ", ".join(sibling_sub9_callers[sub_id])
            receipt = f"{rel(DRIVER_C_PATH)}:{c_ln} <- {sibs}"
        elif alias_info and (alias_info[0] in ui_ev_lines or alias_info[0] in sibling_ev_callers):
            top_id, helper_fn, top_ln = alias_info
            state = "WORKING"
            caller_ref = (
                f"{rel(WASM_UI_PATH)}:{ui_ev_lines[top_id][0]}"
                if top_id in ui_ev_lines
                else ", ".join(sibling_ev_callers[top_id])
            )
            receipt = (
                f"{rel(DRIVER_C_PATH)}:{c_ln} (duplicate alias of top-level case {top_id}u "
                f"at :{top_ln} calling {helper_fn}() <- dispatchEvent({top_id}) at {caller_ref})"
            )
            aliased_sub9.append(
                {
                    "subId": sub_id,
                    "topEventId": top_id,
                    "helperFn": helper_fn,
                    "cLine": c_ln,
                    "topCLine": top_ln,
                    "caller": caller_ref,
                }
            )
        else:
            state = "DEAD"
            extras = []
            if vinfo.get("cFn"):
                extras.append(f"cFn={vinfo['cFn']}")
            if vinfo.get("specRef"):
                extras.append(f"spec={vinfo['specRef']}")
            if vinfo.get("uiRef"):
                extras.append(f"ui={vinfo['uiRef']}")
            extra_str = f"; {', '.join(extras)}" if extras else ""
            receipt = (
                f"{rel(DRIVER_C_PATH)}:{c_ln} (case-9u sub-action / ui_handle_verb: {desc}; "
                f"zero literal dispatchEvent(9, {sub_id}) callers{extra_str})"
            )
        items_out.append(
            {
                "area": "event-sub9",
                "id": f"verb {sub_id}u",
                "label": f"case-9u sub-action {sub_id}: {desc}",
                "state": state,
                "receipt": receipt,
            }
        )

    for sub_id in sorted(ui_sub9_lines):
        if sub_id not in c_verb_cases:
            items_out.append(
                {
                    "area": "event-sub9",
                    "id": f"dispatchEvent(9,{sub_id})",
                    "label": f"case 9u sub-action {sub_id}",
                    "state": "MISSING",
                    "receipt": f"{rel(WASM_UI_PATH)}:{ui_sub9_lines[sub_id][0]} (no case {sub_id}u in ui_handle_verb)",
                }
            )

    # 4. Views, dialogs, and contextMenus
    views = parse_views(views_text)
    view_by_id = {v["id"]: v for v in views}
    for v in views:
        if v["status"] == "PRESENT":
            state = "WORKING"
            receipt = f"{rel(VIEWS_PATH)}:{v['line']} (status={v['status']})"
        elif v["status"] == "CAPABILITY-GATED":
            state = "CAPABILITY-GATED"
            cap = v["requiredCapability"] or "unspecified"
            receipt = f"{rel(VIEWS_PATH)}:{v['line']} (requiredCapability={cap})"
        elif v["status"] == "BROKEN":
            state = "DEAD"
            receipt = f"{rel(VIEWS_PATH)}:{v['line']} (status={v['status']})"
        else:
            state = "MISSING"
            receipt = f"{rel(VIEWS_PATH)}:{v['line']} (status={v['status']})"
        items_out.append(
            {
                "area": "views",
                "id": v["id"],
                "label": v["label"],
                "state": state,
                "receipt": receipt,
            }
        )

    # Spec-derived dock/manager panels that may be absent from STUDIO_VIEWS entirely.
    # (terrain_editor and material_manager may be added as CAPABILITY-GATED in studio-views.ts;
    # team_create and video_recorder are checked here so none go unreported.)
    spec_view_surfaces = [
        ("terrain_editor", "Terrain Editor", ("toggleTerrainToolsDockAction", "toggleTerrainToolsDockAliasAction")),
        ("material_manager", "Material Manager", ("materialManagerAction",)),
        ("team_create", "Team Create", ("toggleTeamCreateDockAction",)),
        ("video_recorder", "Video Recorder", ("toggleVideoRecordAction",)),
    ]
    for vid, vlabel, action_ids in spec_view_surfaces:
        if vid in view_by_id:
            continue
        spec_hits = [s for s in spec_ribbon_items if s["id"] in action_ids or s["action"] in action_ids]
        if not spec_hits:
            continue
        refs = ", ".join(f"{s['tab']}/{s['group']}:{s['id']}" for s in spec_hits)
        items_out.append(
            {
                "area": "views",
                "id": vid,
                "label": vlabel,
                "state": "MISSING",
                "receipt": f"{rel(SPEC_PATH)} ({refs}; absent from studio-views.ts)",
            }
        )

    spec_dialogs = spec.get("dialogs", {})
    for dname in spec_dialogs:
        aliases = normalize_dialog_slug(dname)
        view_match = next((view_by_id[a] for a in aliases if a in view_by_id), None)
        modal_case_hit = None
        for a in aliases:
            hm = re.search(rf"\bcase\s+'{re.escape(a)}'\s*:", modals_text)
            if hm:
                modal_case_hit = (a, line_of(modals_text, hm.start()))
                break
        if view_match and view_match["status"] == "PRESENT":
            state = "WORKING"
            receipt = f"{rel(VIEWS_PATH)}:{view_match['line']} (id={view_match['id']})"
            if modal_case_hit:
                receipt += f" + {rel(MODALS_PATH)}:{modal_case_hit[1]}"
        elif modal_case_hit:
            state = "WORKING"
            receipt = (
                f"{rel(MODALS_PATH)}:{modal_case_hit[1]} (case '{modal_case_hit[0]}')"
            )
        else:
            state = "MISSING"
            receipt = f"{rel(SPEC_PATH)} (dialog '{dname}' absent from STUDIO_VIEWS and studio-modals.ts)"
        items_out.append(
            {
                "area": "dialogs",
                "id": aliases[0],
                "label": dname,
                "state": state,
                "receipt": receipt,
            }
        )

    spec_cmenus = spec.get("contextMenus", {})
    cmenus_text = CONTEXT_MENUS_PATH.read_text(encoding="utf-8") if CONTEXT_MENUS_PATH.exists() else ""
    native_input_text = NATIVE_INPUT_PATH.read_text(encoding="utf-8") if NATIVE_INPUT_PATH.exists() else ""
    viewport_text = VIEWPORT_PATH.read_text(encoding="utf-8") if VIEWPORT_PATH.exists() else ""

    def parse_cmenu_actions(text: str, const_name: str) -> set[str]:
        m = re.search(rf"export\s+const\s+{re.escape(const_name)}\b[^=]*=\s*\[", text)
        if not m:
            return set()
        block, _ = extract_bracket_block(text, m.end() - 1)
        actions = set(re.findall(r"\bactionId:\s*'([^']+)'", block))
        actions.update(re.findall(r"\bmenuItem\s*\(\s*'[^']*'\s*,\s*'([^']+)'", block))
        return actions

    cmenu_const_map = {
        "explorerRightClick": "EXPLORER_RIGHT_CLICK_MENU",
        "viewportRightClick": "VIEWPORT_RIGHT_CLICK_MENU",
    }
    for cm_name, cm_items in spec_cmenus.items():
        cm_key = "explorer" if "explorer" in cm_name.lower() else "viewport"
        const_name = cmenu_const_map.get(cm_name, "")
        reg_actions = parse_cmenu_actions(cmenus_text, const_name) if cmenus_text else set()
        action_entries = [it for it in cm_items if it.get("kind") != "separator" and it.get("actionId")]
        missing_in_reg: list[str] = []
        missing_in_wiring: list[str] = []
        wire_path = NATIVE_INPUT_PATH if cm_key == "explorer" else VIEWPORT_PATH
        wire_text = native_input_text if cm_key == "explorer" else viewport_text
        for it in action_entries:
            aid = str(it["actionId"])
            if aid not in reg_actions:
                missing_in_reg.append(aid)
            if (
                aid not in wasm_ui_text
                and aid not in reg_by_id
                and aid not in native_input_text
                and const_name not in wire_text
            ):
                missing_in_wiring.append(aid)
        cm_hit = re.search(rf"{cm_key}:x,y|'{cm_key}:|\"{cm_key}:|`{cm_key}:", wasm_ui_text)
        wire_hit = re.search(rf"\b{re.escape(const_name)}\b", wire_text) if const_name and wire_text else None
        modal_cm_hit = re.search(rf"'{cm_key}:|\"{cm_key}:|`{cm_key}:", modals_text)
        view_present = cm_name in view_by_id
        # Item-level entries for each missing actionId so the report names every gap.
        for aid in missing_in_reg:
            items_out.append(
                {
                    "area": "contextMenus",
                    "id": f"{cm_name}:{aid}",
                    "label": f"{cm_name} -> {aid}",
                    "state": "MISSING",
                    "receipt": f"{rel(SPEC_PATH)} (absent from {rel(CONTEXT_MENUS_PATH)})",
                }
            )
        has_handler = bool(view_present or cm_hit or wire_hit or modal_cm_hit)
        if not missing_in_reg and cmenus_text and has_handler:
            sources: list[str] = []
            if wire_hit:
                sources.append(f"{rel(wire_path)}:{line_of(wire_text, wire_hit.start())}")
            if cm_hit:
                sources.append(f"{rel(WASM_UI_PATH)}:{line_of(wasm_ui_text, cm_hit.start())}")
            if not sources and modal_cm_hit:
                sources.append(f"{rel(MODALS_PATH)}:{line_of(modals_text, modal_cm_hit.start())}")
            state = "WORKING" if not missing_in_wiring else "MISSING"
            extra = f"; missing in UI/registry: {', '.join(missing_in_wiring)}" if missing_in_wiring else ""
            receipt = (
                f"{rel(CONTEXT_MENUS_PATH)} ({len(action_entries)}/{len(action_entries)} actions, "
                f"{len(cm_items)} spec entries); {', '.join(sources)}{extra}"
            )
        else:
            state = "MISSING"
            receipt = (
                f"{rel(SPEC_PATH)} (contextMenu '{cm_name}': {len(cm_items)} spec entries, "
                f"{len(missing_in_reg)} absent from {rel(CONTEXT_MENUS_PATH)})"
            )
        items_out.append(
            {
                "area": "contextMenus",
                "id": cm_name,
                "label": cm_name,
                "state": state,
                "receipt": receipt,
            }
        )

    # Compute summaries
    totals = Counter(it["state"] for it in items_out)
    by_area: dict[str, dict[str, int]] = defaultdict(
        lambda: {"WORKING": 0, "DEAD": 0, "MISSING": 0, "CAPABILITY-GATED": 0}
    )
    for it in items_out:
        by_area[it["area"]][it["state"]] += 1

    # Top-level event ids with zero callers in studio-wasm-ui.ts specifically
    no_wasm_ui_caller = [
        {"id": ev_id, "cLine": c_top_cases[ev_id], "siblingCallers": sibling_ev_callers.get(ev_id, [])}
        for ev_id in sorted(c_top_cases)
        if ev_id not in ui_ev_lines
    ]

    report = {
        "specPath": rel(SPEC_PATH),
        "specBuild": spec.get("build"),
        "specTopKeys": list(spec.keys()),
        "specShape": {
            "ribbon": ribbon_shape,
            "dialogs": list(spec_dialogs.keys()),
            "contextMenus": {k: len(v) for k, v in spec_cmenus.items()},
        },
        "specCounts": spec_counts,
        "liveSources": {
            "ribbonGroupsRenderLine": rg_line,
            "isUnimplementedRibbonBtnLine": gate["line"],
            "collabBtnDisabledLine": collab_line,
            "collabBtnDeadListenerLine": collab_dead_line,
            "registryItemCount": len(reg_items),
            "registryExtraNotInSpec": sorted(set(reg_by_id.keys()) - spec_ids),
            "zombieStubCount": len(zombie_hits),
        },
        "eventContract": {
            "cTopLevelCases": sorted(c_top_cases.keys()),
            "wasmUiDirectEvents": sorted(ui_ev_lines.keys()),
            "topLevelZeroWasmUiCallers": no_wasm_ui_caller,
            "wasmUiWithoutCHandler": sorted(set(ui_ev_lines.keys()) - set(c_top_cases.keys())),
            "case9SubActionsInC": sorted(c_verb_cases.keys()),
            "case9SubActionsCalledInWasmUi": sorted(ui_sub9_lines.keys()),
            "case9SubActionsAliasedToTopLevel": aliased_sub9,
            "case9SubActionsZeroCallers": [
                sv
                for sv in sorted(c_verb_cases)
                if sv not in ui_sub9_lines
                and sv not in sibling_sub9_callers
                and sv not in {a["subId"] for a in aliased_sub9}
            ],
        },
        "zombieStubs": zombie_hits,
        "summary": {
            "totals": {
                "DEAD": totals["DEAD"],
                "MISSING": totals["MISSING"],
                "CAPABILITY-GATED": totals["CAPABILITY-GATED"],
                "WORKING": totals["WORKING"],
            },
            "byArea": dict(by_area),
        },
        "items": items_out,
    }

    JSON_OUT_PATH.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")

    # Print readable text report
    print(f"Studio 0.578 Parity Gate  (spec build: {spec.get('build')})")
    print(f"Spec top keys: {', '.join(spec.keys())}")
    print(
        f"Spec counts: themes={spec_counts['themes']} fonts={spec_counts['fonts']} "
        f"geometry={spec_counts['geometry']} dialogs={spec_counts['dialogs']} "
        f"contextMenus={spec_counts['contextMenus']} "
        f"ribbonTabs={spec_counts['ribbonPrimaryTabs']} "
        f"contextualTabs={spec_counts['ribbonContextualTabs']} "
        f"ribbonItems={spec_counts['ribbonRawItems']} "
        f"(controls={spec_counts['ribbonControlItems']}, separators={spec_counts['ribbonSeparators']})"
    )
    print(
        f"Ribbon shape: ribbon.tabs is a {ribbon_shape['tabsType']} "
        f"({', '.join(ribbon_shape['primaryTabOrder'])}); "
        f"contextualTabs={contextual_tabs}"
    )
    print(
        f"Live UI: st.ribbonGroups at {rel(WASM_UI_PATH)}:{rg_line}, "
        f"isUnimplementedRibbonBtn at :{gate['line']}, "
        f"#st-collab-btn disabled at :{collab_line} (dead listener :{collab_dead_line})"
    )
    print(f"Zombie stub hits in src/lib/*.ts: {len(zombie_hits)}")
    print()

    print("=== EVENT CONTRACT ===")
    print(f"  C top-level cases ({len(c_top_cases)}): {sorted(c_top_cases.keys())}")
    print(f"  studio-wasm-ui.ts direct dispatchEvent ids ({len(ui_ev_lines)}): {sorted(ui_ev_lines.keys())}")
    print("  Top-level C cases with zero callers in studio-wasm-ui.ts:")
    for entry in no_wasm_ui_caller:
        sib = ", ".join(entry["siblingCallers"]) if entry["siblingCallers"] else "NONE in any src/lib/*.ts"
        print(f"    case {entry['id']}u (L{entry['cLine']}): siblings={sib}")
    print(f"  UI events with no C handler: {sorted(set(ui_ev_lines.keys()) - set(c_top_cases.keys()))}")
    print(
        f"  case-9u sub-actions (ui_handle_verb) in C: {sorted(c_verb_cases.keys())}"
    )
    print(
        f"  case-9u sub-actions (ui_handle_verb) called literally in studio-wasm-ui.ts: "
        f"{sorted(ui_sub9_lines.keys())}"
    )
    aliased_ids = {a["subId"] for a in aliased_sub9}
    if aliased_sub9:
        alias_summary = ", ".join(
            f"{a['subId']}u->case {a['topEventId']}u ({a['helperFn']})" for a in aliased_sub9
        )
        print(f"  case-9u sub-actions aliased to live top-level events ({len(aliased_sub9)}): {alias_summary}")
    zero_sub9 = [
        sv
        for sv in sorted(c_verb_cases)
        if sv not in ui_sub9_lines and sv not in sibling_sub9_callers and sv not in aliased_ids
    ]
    print(f"  case-9u sub-actions (ui_handle_verb) with zero literal callers ({len(zero_sub9)}): {zero_sub9}")
    for sv in zero_sub9:
        vinfo = verb_labels.get(sv, {})
        parts = []
        if vinfo.get("driverComment"):
            parts.append(vinfo["driverComment"])
        if vinfo.get("action"):
            parts.append(vinfo["action"])
        if vinfo.get("specRef"):
            parts.append(f"spec={vinfo['specRef']}")
        if vinfo.get("cFn"):
            parts.append(f"cFn={vinfo['cFn']}")
        print(f"    case-9u verb {sv}u: {' | '.join(parts) if parts else 'unlabeled'}")
    print()

    print("=== SUMMARY BY AREA ===")
    print(f"{'AREA':<20} {'DEAD':>6} {'MISSING':>8} {'CAP-GATED':>10} {'WORKING':>8}")
    for area in sorted(by_area):
        c = by_area[area]
        print(f"{area:<20} {c['DEAD']:>6} {c['MISSING']:>8} {c['CAPABILITY-GATED']:>10} {c['WORKING']:>8}")
    print()

    cap_gated = [it for it in items_out if it["state"] == "CAPABILITY-GATED"]
    if cap_gated:
        print(f"=== CAPABILITY-GATED ITEMS ({len(cap_gated)}) ===")
        print(f"{'AREA':<18} {'STATE':<16} {'ID':<38} RECEIPT")
        for it in cap_gated:
            print(f"{it['area']:<18} {it['state']:<16} {it['id']:<38} {it['receipt']}")
        print()

    non_working = [it for it in items_out if it["state"] in ("DEAD", "MISSING")]
    print(f"=== DEAD / MISSING ITEMS ({len(non_working)}) ===")
    print(f"{'AREA':<18} {'STATE':<8} {'ID':<38} RECEIPT")
    for it in non_working:
        print(f"{it['area']:<18} {it['state']:<8} {it['id']:<38} {it['receipt']}")
    print()

    print(f"JSON written to: {JSON_OUT_PATH}")
    print(
        f"DEAD {totals['DEAD']} / MISSING {totals['MISSING']} / "
        f"CAPABILITY-GATED {totals['CAPABILITY-GATED']} / WORKING {totals['WORKING']}"
    )
    return 1 if non_working else 0


if __name__ == "__main__":
    sys.exit(main())
