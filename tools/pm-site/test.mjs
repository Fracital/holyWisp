import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";

const outDir = process.argv[2] || "/tmp/pm-pages-dist";
const PNG_SIG = Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]);
const FORBIDDEN_RE = /(^|\/)(\.env|acl\.conf|audit\.jsonl|\.git|node_modules)(\/|$)|\.(pem|key)$/i;

let totalFiles = 0;
let maxBytes = 0;
function walk(dir, rel = "") {
  for (const ent of fs.readdirSync(dir, { withFileTypes: true })) {
    const childRel = rel ? `${rel}/${ent.name}` : ent.name;
    const full = path.join(dir, ent.name);
    assert.ok(!FORBIDDEN_RE.test(childRel), `forbidden file leaked: ${childRel}`);
    if (ent.isDirectory()) walk(full, childRel);
    else if (ent.isFile()) {
      totalFiles++;
      const sz = fs.statSync(full).size;
      if (sz > maxBytes) maxBytes = sz;
      assert.ok(sz <= 20 * 1024 * 1024, `file exceeds 20 MiB: ${childRel}`);
    }
  }
}
walk(outDir);
assert.ok(totalFiles <= 18000, `too many files: ${totalFiles}`);

// Verify required root files.
for (const f of ["index.html", "404.html", "agents.txt", "robots.txt", "sitemap.xml", "ads.txt", "_headers", "-/v1/catalog"]) {
  assert.ok(fs.existsSync(path.join(outDir, f)), `missing ${f}`);
}

const indexHtml = fs.readFileSync(path.join(outDir, "index.html"), "utf8");
assert.ok(indexHtml.includes("G-CK53145SLH"), "GA4 ID missing from index.html");
assert.ok(indexHtml.includes("twitter:card") && indexHtml.includes("summary_large_image"), "Twitter card missing");
assert.ok(indexHtml.includes("data-deployed="), "deploy ticker missing");
assert.ok(indexHtml.includes("data-ad-rail"), "side ad rails missing");
assert.ok(indexHtml.includes('<link rel="icon"'), "favicon missing from index.html");
assert.ok(indexHtml.includes("https://github.com/Fracital"), "GitHub link missing from index.html");

// Verify every poster PNG has a valid PNG signature.
const posterRoot = fs.readFileSync(path.join(outDir, "assets/poster.png"));
assert.deepEqual(posterRoot.subarray(0, 8), PNG_SIG, "root poster is not valid PNG");

const pkgSlugs = fs.readdirSync(path.join(outDir, "pkg"));
assert.ok(pkgSlugs.length >= 9, `expected >=9 package pages, got ${pkgSlugs.length}`);
for (const slug of pkgSlugs) {
  const html = fs.readFileSync(path.join(outDir, "pkg", slug, "index.html"), "utf8");
  for (const tab of ["readme", "agents", "files", "commits", "benchmarks"]) {
    assert.ok(html.includes(`data-tab-panel="${tab}"`), `${slug} missing tab ${tab}`);
  }
  assert.ok(html.includes('<link rel="icon"'), `${slug} missing favicon`);
  assert.ok(html.includes("img-grid"), `${slug} missing image grid`);
  assert.ok(html.includes("data-copy"), `${slug} missing copy button`);
  assert.ok(html.includes("<pre><code"), `${slug} missing native pre/code block`);
  const poster = fs.readFileSync(path.join(outDir, "assets", slug, "poster.png"));
  assert.deepEqual(poster.subarray(0, 8), PNG_SIG, `${slug} poster is not valid PNG`);
}

console.log(`PASS pm-site verification: ${pkgSlugs.length} package pages, ${totalFiles} files, max=${maxBytes} bytes`);
