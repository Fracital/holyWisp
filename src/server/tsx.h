/*
 * server/tsx.h - Native zero-dependency C11 TypeScript, JSX/TSX, CSS Modules, and
 * React Fast Refresh compiler for `holywisp build`, `holywisp dev`, and `holywisp bake`.
 *
 * Supports:
 *   - React 18/19 automatic JSX runtime (`react/jsx-runtime`, `react/jsx-dev-runtime`)
 *     and classic pragma (`@jsx`, `@jsxFrag`, `@jsxRuntime classic`, `@jsxImportSource`)
 *   - Full TypeScript syntax stripping with TSX generic-vs-JSX disambiguation
 *     (`<T extends U>(x: T)`, `<T,>`, `import type`, `export type`/`interface`, `as`/`satisfies`,
 *     `enum`/`const enum`, `namespace`, constructor parameter properties, decorators, `!`)
 *   - `'use client'` / `'use server'` directive preservation ahead of runtime imports
 *   - Namespaced JSX tags/attributes (`<svg:path xlink:href="...">`, `<math>`, `aria-*`, `data-*`)
 *   - CSS Modules (`*.module.css`) deterministic class scoping + ES module export generation
 *   - React Fast Refresh (`$RefreshReg$` / `$RefreshSig$`) instrumentation in dev mode
 */
#ifndef HOLYWISP_SERVER_TSX_H
#define HOLYWISP_SERVER_TSX_H

#include <stddef.h>
#include <stdint.h>

typedef struct hw_tsx_opts {
	int is_ts;               // 1 = strip TypeScript syntax (.ts, .tsx)
	int is_jsx;              // 1 = transform JSX elements/fragments (.jsx, .tsx)
	int dev_mode;            // 1 = emit jsxDEV + React Fast Refresh ($RefreshReg$/$RefreshSig$)
	int classic_runtime;     // 1 = force classic createElement runtime (auto-enabled by @jsx pragma)
	const char *filename;    // source filename for jsxDEV metadata & Fast Refresh IDs
	const char *jsx_source;  // default "react" (overridden by @jsxImportSource)
	const char *jsx_pragma;  // default "React.createElement" (overridden by @jsx)
	const char *frag_pragma; // default "React.Fragment" (overridden by @jsxFrag)
} hw_tsx_opts;

void hw_tsx_opts_defaults(hw_tsx_opts *opts);

// Transform a .ts, .tsx, or .jsx module into standard browser-ready ES module JavaScript.
// Allocates `*out_buf` (NUL-terminated, caller frees) and sets `*out_len`.
// Returns 0 on success, -1 on error with message in `err`.
int hw_tsx_transform(const char *src, size_t src_len, const hw_tsx_opts *opts, char **out_buf, size_t *out_len,
                     char *err, size_t err_cap);

// Compile a CSS Module (`*.module.css`) into:
//   - `*out_css` (NUL-terminated, caller frees): scoped CSS with `.name` -> `.name_<hash6>`,
//     preserving `:global(.foo)` selectors untouched.
//   - `*out_js` (NUL-terminated, caller frees): ES module exporting default class map and
//     injecting the scoped `<style>` sheet at runtime when imported directly.
// Returns 0 on success, -1 on error.
int hw_css_module_compile(const char *filename, const char *css_in, size_t css_len, char **out_css, size_t *out_css_len,
                          char **out_js, size_t *out_js_len);

#endif
