# Universal Roblox Place & Model Loader (`.rbxl`, `.rbxlx`, `.rbxm`, `.rbxmx`)

holyWisp's `hw_rcc_place_load()` (`src/apps/rcc_rooms.c` + `src/apps/rcc_place_xml.{h,c}`) loads
Roblox places and models across all eras (2004–2026) into a single normalized `hw_rcc_place`
representation consumed by the join-batch replicator, `legacy_client` script extractor, lobby
orchestrator, and HTTP place upload validator.

## Format Auto-Detection

`hw_rcc_place_load()` probes the first 4 KiB of the file rather than trusting the filename
extension (many 2004–2013 `.rbxl` archives are XML despite carrying the `.rbxl` extension):

1. **XML** (`hw_rcc_place_is_xml()`): skips an optional UTF-8 BOM (`EF BB BF`), ASCII whitespace,
   XML declarations/processing instructions (`<?...?>`), and XML comments (`<!--...-->`, such as
   UniversalSynSaveInstance headers), then matches `<roblox` (and explicitly excludes binary
   `<roblox!`). Dispatches to `hw_rcc_place_load_xml_file()`.
2. **Binary**: matches the 14-byte signature `<roblox!\x89\xff\r\n\x1a\n` and parses binary chunks.

## Streaming XML Parser (`src/apps/rcc_place_xml.{h,c}`)

Pure C11 with zero external dependencies, streaming directly from `FILE *` via a fixed 64 KiB I/O
buffer (or from an in-memory buffer via `hw_rcc_place_load_xml_mem()`):

- **Hierarchy**: parses nested `<Item class="..." referent="...">` elements with dynamic parent
  stack (up to depth 4096) and O(1) FNV-1a open-addressing hash maps for class IDs, referents, and
  shared strings.
- **Text & Escaping**: handles `<![CDATA[...]]>` (including split `]]]]><![CDATA[>` sections in
  Lua scripts), standard XML entities (`&lt;`, `&gt;`, `&amp;`, `&quot;`, `&apos;`), and numeric
  character references (`&#...;`, `&#x...;`) encoded to UTF-8, in both element text and attribute
  values.
- **Properties**: populates `hw_rcc_prop` with identical binary layouts to the binary loader:
  - Strings & scripts: `<string>`, `<ProtectedString>` (including `Script`, `LocalScript`,
    `ModuleScript` `Source`), `<BinaryString>` (base64-decoded), `<Content>` (`<url>` / `<uri>` /
    `<null/>`).
  - Primitives: `<bool>`, `<int>`, `<BrickColor>`, `<token>`, `<int64>`, `<float>`, `<double>`,
    `<SecurityCapabilities>`.
  - Geometry & UI: `<CoordinateFrame>` (`X,Y,Z,R00..R22`), `<OptionalCoordinateFrame>`,
    `<Vector3>`, `<Vector2>`, `<Vector3int16>`, `<Color3>` (both `<R><G><B>` and legacy packed
    uint32), `<Color3uint8>`, `<UDim>`, `<UDim2>`, `<NumberRange>`, `<Faces>`, `<Axes>`,
    `<NumberSequence>`, `<ColorSequence>`, `<Font>`, `<UniqueId>`.
  - References & deduplication: `<Ref>` (resolved in a post-pass to support forward references such
    as `Workspace.CurrentCamera`), `<SharedString>` (resolved against `<SharedStrings>` at the end
    of `<roblox>`).
  - Unknown property or top-level elements are skipped cleanly without aborting the load.

## Binary Loader (`src/apps/rcc_rooms.c`)

- **Chunk decompression**: supports uncompressed (`clen == 0`), LZ4 block, and **Zstd**
  (`0x28 0xB5 0x2F 0xFD`, via lazy `dlopen("libzstd.so.1")` with zero hard link dependency).
- **Property types**: handles Roblox binary property type IDs `0x01..0x22` (`STRING`, `BOOL`,
  `INT32`, `FLOAT`, `DOUBLE`, `UDIM`, `UDIM2`, `RAY`, `FACES`, `AXES`, `BRICKCOLOR`, `COLOR3`,
  `VECTOR2`, `VECTOR3`, `CFRAME`, `ENUM`, `REF`, `VECTOR3INT16`, `NUMBERSEQ`, `COLORSEQ`,
  `NUMBERRANGE`, `RECT`, `PHYSPROPS`, `COLOR3U8`, `INT64`, `SHAREDSTRING`, legacy `0x1D` bytecode,
  `OPTCFRAME`, `UNIQUEID`, `FONT`, `SECURITYCAPS`, and modern `0x22` `CONTENT`), skipping any
  future/unknown type cleanly.

## Place Resolution & Uploads

`rcc_rooms.c` accepts `.rbxl`, `.rbxm`, `.rbxlx`, and `.rbxmx` in place directory listing,
extensionless place lookup (probing `.rbxl`, `.rbxlx`, `.rbxm`, `.rbxmx`), and HTTP place upload
validation (auto-selecting `.rbxlx` or `.rbxl` when the upload name omits an extension).

## Verification

- Unit tests: `tests/test_rbxl_universal.c` (`ctest -R test_rbxl_universal`).
- Batch stress test mode: `./build/release/test_rbxl_universal --scan <files...>`.
