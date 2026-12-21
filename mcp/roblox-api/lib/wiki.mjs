/**
 * Live read-only Roblox documentation & wiki fetcher with local disk caching:
 * - Roblox Creator Docs (https://create.roblox.com/docs/reference/engine/...)
 * - Fandom Roblox Wiki MediaWiki API (https://roblox.fandom.com/api.php)
 * - Cached API-Dump.json + 2006-2026 Legacy API context
 */
import crypto from "node:crypto";
import fs from "node:fs";
import path from "node:path";
import { DEFAULT_CACHE_DIR, DEFAULT_CACHE_TTL_MS, getClassReflection, getEnumInfo, searchApi } from "./api_dump.mjs";

export const FANDOM_API_BASE = "https://roblox.fandom.com/api.php";
export const CREATOR_DOCS_BASE = "https://create.roblox.com/docs/reference/engine";

const DEFAULT_FETCH_TIMEOUT_MS = 10_000;

function cacheKey(source, topic) {
  const hash = crypto.createHash("sha256").update(`${source}:${topic.toLowerCase()}`).digest("hex").slice(0, 24);
  return `${source}-${hash}.json`;
}

function readDiskCache(cacheDir, fileName, ttlMs) {
  const fullPath = path.join(cacheDir, "wiki", fileName);
  try {
    const st = fs.statSync(fullPath);
    if (Date.now() - st.mtimeMs < ttlMs) {
      return JSON.parse(fs.readFileSync(fullPath, "utf8"));
    }
  } catch {
    return null;
  }
  return null;
}

function writeDiskCache(cacheDir, fileName, payload) {
  try {
    const dir = path.join(cacheDir, "wiki");
    fs.mkdirSync(dir, { recursive: true });
    const fullPath = path.join(dir, fileName);
    fs.writeFileSync(fullPath, JSON.stringify(payload), "utf8");
  } catch {
    // Non-fatal
  }
}

async function fetchWithTimeout(fetchImpl, url, timeoutMs = DEFAULT_FETCH_TIMEOUT_MS) {
  const ctrl = new AbortController();
  const timer = setTimeout(() => ctrl.abort(), timeoutMs);
  try {
    return await fetchImpl(url, {
      signal: ctrl.signal,
      headers: {
        "User-Agent": "holyWisp-roblox-api-mcp/1.0 (+https://github.com/holywisp)",
        Accept: "application/json, text/html;q=0.9, */*;q=0.8",
      },
    });
  } finally {
    clearTimeout(timer);
  }
}

function decodeHtmlEntities(str) {
  return str
    .replace(/&nbsp;/g, " ")
    .replace(/&amp;/g, "&")
    .replace(/&lt;/g, "<")
    .replace(/&gt;/g, ">")
    .replace(/&quot;/g, '"')
    .replace(/&#39;/g, "'")
    .replace(/&#x27;/g, "'")
    .replace(/&#(\d+);/g, (_, n) => String.fromCharCode(Number(n)));
}

/**
 * Extract clean title, description, and structured sections from Creator Docs HTML.
 */
export function parseCreatorDocsHtml(html, url) {
  const titleMatch = html.match(/<title[^>]*>([\s\S]*?)<\/title>/i);
  const title = titleMatch ? decodeHtmlEntities(titleMatch[1].replace(/\s+/g, " ").trim()) : null;

  const metaDescMatch =
    html.match(/<meta[^>]+name=["']description["'][^>]+content=["']([^"']*)["']/i) ||
    html.match(/<meta[^>]+content=["']([^"']*)["'][^>]+name=["']description["']/i);
  const metaDescription = metaDescMatch ? decodeHtmlEntities(metaDescMatch[1].trim()) : null;

  // Prefer <main> or <article> content, stripping script/style/nav/svg
  const mainMatch = html.match(/<main[^>]*>([\s\S]*?)<\/main>/i) || html.match(/<article[^>]*>([\s\S]*?)<\/article>/i);
  let body = mainMatch ? mainMatch[1] : html;
  body = body
    .replace(/<script[\s\S]*?<\/script>/gi, " ")
    .replace(/<style[\s\S]*?<\/style>/gi, " ")
    .replace(/<svg[\s\S]*?<\/svg>/gi, " ")
    .replace(/<nav[\s\S]*?<\/nav>/gi, " ");

  // Extract heading-delimited sections
  const sections = [];
  const parts = body.split(/(?=<h[1-3][^>]*>)/i);
  for (const part of parts) {
    const hMatch = part.match(/^<h[1-3][^>]*>([\s\S]*?)<\/h[1-3]>/i);
    const heading = hMatch
      ? decodeHtmlEntities(hMatch[1].replace(/<[^>]+>/g, " ").replace(/\s+/g, " ").trim())
      : "Overview";
    const rawText = hMatch ? part.slice(hMatch[0].length) : part;
    const text = decodeHtmlEntities(
      rawText
        .replace(/<(?:p|div|li|br|tr|pre)[^>]*>/gi, "\n")
        .replace(/<[^>]+>/g, " ")
        .replace(/[ \t]+/g, " ")
        .replace(/\n{3,}/g, "\n\n")
        .trim()
    );
    if (text.length >= 20) {
      sections.push({ heading, content: text.slice(0, 2000) });
    }
    if (sections.length >= 8) break;
  }

  return {
    source: "creator-docs",
    url,
    title,
    summary: metaDescription || sections[0]?.content?.slice(0, 500) || null,
    sections,
  };
}

/**
 * Split MediaWiki plain-text extract (`== Heading ==`) into structured sections.
 */
export function parseMediaWikiSections(extract) {
  if (!extract || typeof extract !== "string") return [];
  const lines = extract.split(/\r?\n/);
  const sections = [];
  let curHeading = "Overview";
  let buf = [];

  const flush = () => {
    const content = buf.join("\n").trim();
    if (content) {
      sections.push({ heading: curHeading, content: content.slice(0, 2000) });
    }
    buf = [];
  };

  for (const line of lines) {
    const hm = line.match(/^={2,4}\s*(.+?)\s*={2,4}\s*$/);
    if (hm) {
      flush();
      curHeading = hm[1].trim();
    } else {
      buf.push(line);
    }
  }
  flush();
  return sections.slice(0, 10);
}

/**
 * Query Roblox Creator Docs for a topic (class, enum, datatype, global, or library).
 */
export async function fetchCreatorDocs(topic, options = {}) {
  const { fetchImpl = globalThis.fetch, index = null, timeoutMs = DEFAULT_FETCH_TIMEOUT_MS } = options;
  const clean = topic.trim();
  const candidates = [];

  if (index?.classesByLower?.has(clean.toLowerCase())) {
    const cls = index.classesByLower.get(clean.toLowerCase());
    candidates.push(`${CREATOR_DOCS_BASE}/classes/${encodeURIComponent(cls.name)}`);
  } else if (index?.enumsByLower?.has(clean.replace(/^Enum\./i, "").toLowerCase())) {
    const en = index.enumsByLower.get(clean.replace(/^Enum\./i, "").toLowerCase());
    candidates.push(`${CREATOR_DOCS_BASE}/enums/${encodeURIComponent(en.name)}`);
  } else {
    candidates.push(
      `${CREATOR_DOCS_BASE}/classes/${encodeURIComponent(clean)}`,
      `${CREATOR_DOCS_BASE}/datatypes/${encodeURIComponent(clean)}`,
      `${CREATOR_DOCS_BASE}/enums/${encodeURIComponent(clean.replace(/^Enum\./i, ""))}`,
      `${CREATOR_DOCS_BASE}/libraries/${encodeURIComponent(clean)}`
    );
  }

  for (const url of candidates) {
    try {
      const resp = await fetchWithTimeout(fetchImpl, url, timeoutMs);
      if (!resp.ok) continue;
      const html = await resp.text();
      if (!html || html.length < 200) continue;
      const parsed = parseCreatorDocsHtml(html, url);
      if (parsed.summary || parsed.sections.length > 0) {
        return parsed;
      }
    } catch {
      // Try next candidate
    }
  }
  return null;
}

/**
 * Query Fandom Roblox Wiki via MediaWiki API (action=query).
 */
export async function fetchFandomWiki(topic, options = {}) {
  const { fetchImpl = globalThis.fetch, timeoutMs = DEFAULT_FETCH_TIMEOUT_MS } = options;
  const clean = topic.trim();

  // Step 1: Try exact title lookup with redirects
  const directUrl =
    `${FANDOM_API_BASE}?action=query&format=json&redirects=1&prop=extracts|info&explaintext=1&exintro=0&inprop=url&titles=${encodeURIComponent(clean)}`;

  try {
    const resp = await fetchWithTimeout(fetchImpl, directUrl, timeoutMs);
    if (resp.ok) {
      const data = await resp.json();
      const pages = data?.query?.pages || {};
      const page = Object.values(pages).find((p) => p && !p.missing && p.extract);
      if (page) {
        const sections = parseMediaWikiSections(page.extract);
        return {
          source: "fandom",
          title: page.title,
          url: page.fullurl || `https://roblox.fandom.com/wiki/${encodeURIComponent(page.title.replace(/ /g, "_"))}`,
          summary: sections[0]?.content?.slice(0, 600) || page.extract.slice(0, 600),
          sections,
        };
      }
    }
  } catch {
    // Fall through to search
  }

  // Step 2: MediaWiki search fallback
  const searchUrl =
    `${FANDOM_API_BASE}?action=query&format=json&list=search&srlimit=3&srsearch=${encodeURIComponent(clean)}`;
  try {
    const sResp = await fetchWithTimeout(fetchImpl, searchUrl, timeoutMs);
    if (!sResp.ok) return null;
    const sData = await sResp.json();
    const hits = sData?.query?.search || [];
    if (hits.length === 0) return null;
    const topTitle = hits[0].title;

    const pageUrl =
      `${FANDOM_API_BASE}?action=query&format=json&redirects=1&prop=extracts|info&explaintext=1&exintro=0&inprop=url&titles=${encodeURIComponent(topTitle)}`;
    const pResp = await fetchWithTimeout(fetchImpl, pageUrl, timeoutMs);
    if (!pResp.ok) return null;
    const pData = await pResp.json();
    const pages = pData?.query?.pages || {};
    const page = Object.values(pages).find((p) => p && !p.missing);
    if (!page) return null;
    const sections = parseMediaWikiSections(page.extract || "");
    return {
      source: "fandom",
      title: page.title,
      url: page.fullurl || `https://roblox.fandom.com/wiki/${encodeURIComponent(page.title.replace(/ /g, "_"))}`,
      summary: sections[0]?.content?.slice(0, 600) || (page.extract || "").slice(0, 600),
      sections,
      relatedTitles: hits.map((h) => h.title),
    };
  } catch {
    return null;
  }
}

/**
 * Build API-Dump + Legacy context for any wiki topic.
 */
function buildApiDumpContext(index, topic) {
  if (!index) return null;
  const clean = topic.trim();

  const clsRes = getClassReflection(index, clean, { includeInherited: false, includeDeprecated: true });
  if (clsRes.ok) {
    return {
      kind: clsRes.legacyOnly ? "legacy" : "class",
      name: clsRes.name,
      superclass: clsRes.superclass || null,
      deprecated: Boolean(clsRes.deprecated),
      tags: clsRes.tags || [],
      memberCounts: clsRes.counts || null,
      legacyNotes: clsRes.legacyNotes || clsRes.legacyEntries || [],
    };
  }

  const enumRes = getEnumInfo(index, clean);
  if (enumRes.ok) {
    return {
      kind: "enum",
      name: enumRes.name,
      itemCount: enumRes.itemCount,
      sampleItems: enumRes.items.slice(0, 15).map((i) => `${i.name}=${i.value}`),
    };
  }

  const searchRes = searchApi(index, clean, { kind: "all", includeDeprecated: true, limit: 8 });
  if (searchRes.ok && searchRes.results.length > 0) {
    return {
      kind: "searchMatches",
      matches: searchRes.results,
    };
  }
  return null;
}

/**
 * Unified Roblox wiki/docs lookup across Creator Docs, Fandom Roblox Wiki,
 * and cached API-Dump.json context.
 */
export async function lookupRobloxWiki(topic, options = {}) {
  const {
    source = "auto",
    index = null,
    cacheDir = DEFAULT_CACHE_DIR,
    ttlMs = DEFAULT_CACHE_TTL_MS,
    fetchImpl = globalThis.fetch,
    useCache = true,
    timeoutMs = DEFAULT_FETCH_TIMEOUT_MS,
  } = options;

  if (!topic || typeof topic !== "string" || !topic.trim()) {
    return { ok: false, error: "Topic must be a non-empty string." };
  }

  const cleanTopic = topic.trim();
  const validSources = new Set(["auto", "creator-docs", "fandom", "api-dump"]);
  const mode = validSources.has(source) ? source : "auto";
  const keyFile = cacheKey(mode, cleanTopic);

  if (useCache) {
    const cached = readDiskCache(cacheDir, keyFile, ttlMs);
    if (cached) {
      return { ...cached, cached: true };
    }
  }

  const apiContext = buildApiDumpContext(index, cleanTopic);
  const articles = [];
  const errors = [];

  if (mode === "creator-docs" || mode === "auto") {
    try {
      const cd = await fetchCreatorDocs(cleanTopic, { fetchImpl, index, timeoutMs });
      if (cd) articles.push(cd);
    } catch (err) {
      errors.push(`creator-docs: ${err?.message || String(err)}`);
    }
  }

  if (mode === "fandom" || (mode === "auto" && (articles.length === 0 || apiContext?.kind === "legacy"))) {
    try {
      const fw = await fetchFandomWiki(cleanTopic, { fetchImpl, timeoutMs });
      if (fw) articles.push(fw);
    } catch (err) {
      errors.push(`fandom: ${err?.message || String(err)}`);
    }
  }

  const result = {
    ok: articles.length > 0 || apiContext !== null,
    topic: cleanTopic,
    source: mode,
    cached: false,
    articles,
    apiContext,
    ...(errors.length > 0 ? { fetchWarnings: errors } : {}),
  };

  if (useCache && result.ok) {
    writeDiskCache(cacheDir, keyFile, result);
  }
  return result;
}
