/*
 * include/holywisp/studio_parity.h - Pure C11 parity helpers matching RobloxStudioBeta.exe
 * (0.578.0.5780566, PE32 ImageBase 0x00400000) IDA-decompiled contracts:
 *   - GraphicsMode backend selection (0x03f47868..0x03f47898, 0x00bf6660)
 *   - StudioEmbeddedAuthorizationDialog sizing (0x00908ee3..0x00908f42)
 *   - RBX_STUDIO_NS-<pid> OAuth named-pipe envelope build/validate (sub_FC8950, sub_FC7610, sub_FCCE80)
 *   - RobloxStudioRibbon.xml inspection (0x00ef6de0)
 */
#ifndef HOLYWISP_STUDIO_PARITY_H
#define HOLYWISP_STUDIO_PARITY_H

#include "holywisp/buf.h"

#include <stddef.h>
#include <stdint.h>

typedef enum hw_studio_graphics_mode {
	HW_STUDIO_GFX_AUTOMATIC = 1,
	HW_STUDIO_GFX_D3D11 = 2,
	HW_STUDIO_GFX_OPENGL = 4,
	HW_STUDIO_GFX_METAL = 5,
	HW_STUDIO_GFX_VULKAN = 6,
	HW_STUDIO_GFX_NO_GRAPHICS = 9,
} hw_studio_graphics_mode;

typedef struct hw_studio_ribbon_stats {
	size_t tabs;
	size_t groups;
	size_t quick_access_items;
	size_t system_button_items;
} hw_studio_ribbon_stats;

typedef struct hw_studio_system_menu_stats {
	size_t menus;
	size_t submenus;
	size_t actions;
	size_t separators;
	size_t expansions;
	size_t action_groups;
	size_t fflag_gated;
	size_t internal_items;
	size_t windows_only;
	size_t debug_only;
} hw_studio_system_menu_stats;

typedef struct hw_studio_system_menu_action_info {
	int found;
	char menu_name[64];
	char submenu_name[64];
	char menu_enabled_if[64];
	char menu_visible_if[64];
	char fflag[128];
	int internal_only;
	int windows_only;
	int debug_only;
} hw_studio_system_menu_action_info;

typedef enum hw_studio_rbxm_compression {
	HW_STUDIO_RBXM_COMP_NONE = 0,
	HW_STUDIO_RBXM_COMP_LZ4 = 1,
	HW_STUDIO_RBXM_COMP_ZSTD = 2,
} hw_studio_rbxm_compression;

typedef struct hw_studio_rbxm_header {
	uint16_t version;
	uint32_t class_count;
	uint32_t instance_count;
} hw_studio_rbxm_header;

typedef struct hw_studio_rbxm_chunk_header {
	char tag[5]; // NUL-terminated 4CC ("META", "SSTR", "INST", "PROP", "PRNT", "SIGN", "END")
	uint32_t compressed_len;
	uint32_t uncompressed_len;
	uint32_t reserved;
	uint32_t payload_len; // uncompressed_len if compressed_len == 0 else compressed_len
} hw_studio_rbxm_chunk_header;

typedef struct hw_studio_rbxm_inst_chunk {
	uint32_t class_id;
	char class_name[128];
	uint8_t object_format; // 0 = regular, 1 = service-rooted
	uint32_t instance_count;
} hw_studio_rbxm_inst_chunk;

typedef struct hw_studio_rbxm_prnt_chunk {
	uint8_t format; // must be 0
	uint32_t link_count;
} hw_studio_rbxm_prnt_chunk;

typedef struct hw_studio_rbxm_prop_header {
	uint32_t class_id;
	char prop_name[128];
	uint8_t type_id;
	size_t data_offset; // byte offset in payload where columnar values begin
} hw_studio_rbxm_prop_header;

typedef struct hw_studio_rbxm_udim {
	float scale;
	int32_t offset;
} hw_studio_rbxm_udim;

typedef struct hw_studio_rbxm_udim2 {
	float x_scale;
	int32_t x_offset;
	float y_scale;
	int32_t y_offset;
} hw_studio_rbxm_udim2;

typedef struct hw_studio_rbxm_number_range {
	float min_val;
	float max_val;
} hw_studio_rbxm_number_range;

typedef struct hw_studio_rbxm_phys_props {
	uint8_t custom; // 0 = default, 1 = custom fields populated
	float density;
	float friction;
	float elasticity;
	float friction_weight;
	float elasticity_weight;
} hw_studio_rbxm_phys_props;

typedef struct hw_studio_rbxm_cframe {
	float pos[3]; // x, y, z
	float rot[9]; // row-major 3x3 rotation matrix
} hw_studio_rbxm_cframe;

typedef struct hw_studio_rbxm_opt_cframe {
	uint8_t present;
	hw_studio_rbxm_cframe value;
} hw_studio_rbxm_opt_cframe;

typedef struct hw_studio_rbxm_rect {
	float min_x;
	float min_y;
	float max_x;
	float max_y;
} hw_studio_rbxm_rect;

typedef struct hw_studio_rbxm_font {
	char family[256];
	uint16_t weight;
	uint8_t style;
	char cached_face_id[128];
} hw_studio_rbxm_font;

typedef struct hw_studio_rbxm_ray {
	float origin[3];
	float direction[3];
} hw_studio_rbxm_ray;

typedef struct hw_studio_rbxm_vec3i16 {
	int16_t x;
	int16_t y;
	int16_t z;
} hw_studio_rbxm_vec3i16;

typedef struct hw_studio_rbxm_content {
	uint32_t source_type; // 0 = None, 1 = Uri, 2 = Object
	char uri[256];
	int32_t object_ref;
} hw_studio_rbxm_content;

typedef struct hw_studio_rbxm_num_seq_kp {
	float time;
	float value;
	float envelope;
} hw_studio_rbxm_num_seq_kp;

typedef struct hw_studio_rbxm_col_seq_kp {
	float time;
	float r;
	float g;
	float b;
	float envelope;
} hw_studio_rbxm_col_seq_kp;

typedef struct hw_studio_oauth2_config {
	char client_id[128];
	char metadata_url[512];
	char china_client_id[128];
	char china_metadata_url[512];
	size_t distributor_count;
} hw_studio_oauth2_config;

typedef struct hw_studio_app_settings {
	char content_folder[256];
	char base_url[512];
} hw_studio_app_settings;

typedef struct hw_studio_component_types_stats {
	size_t export_types;
	size_t extern_types;
	size_t methods;
	size_t signals;
} hw_studio_component_types_stats;

typedef struct hw_studio_component_extern_info {
	int found;
	size_t methods;
	size_t signals;
} hw_studio_component_extern_info;

typedef struct hw_studio_component_export_info {
	int found;
	size_t fields;
	size_t optional_fields;
} hw_studio_component_export_info;

typedef struct hw_studio_reflection_stats {
	size_t classes;
	size_t explorer_image_indices;
	size_t preferred_parents;
	size_t members;
	size_t enums;
	size_t enum_items;
	size_t property_containers;
	size_t function_containers;
	size_t event_containers;
	size_t yield_function_containers;
	size_t callback_containers;
	size_t non_browsable_classes;
} hw_studio_reflection_stats;

typedef struct hw_studio_reflection_class_info {
	int found;
	int has_explorer_image_index;
	int explorer_image_index;
	int has_explorer_order;
	int explorer_order;
	int browsable;  // -1 unset, 0 false, 1 true
	int insertable; // -1 unset, 0 false, 1 true
	int deprecated; // -1 unset, 0 false, 1 true
	char class_category[64];
	char preferred_parent[64];
	char preferred_parents[128];
} hw_studio_reflection_class_info;

typedef struct hw_studio_reflection_enum_info {
	int found;
	size_t item_count;
	char first_item[64];
	char last_item[64];
} hw_studio_reflection_enum_info;

typedef struct hw_studio_reflection_member_info {
	int found;
	int has_property_order;
	int property_order;
	int deprecated; // -1 unset, 0 false, 1 true
	int browsable;  // -1 unset, 0 false, 1 true
	char slider_scaling[64];
	char constraint[64];
	char fflag[128];
} hw_studio_reflection_member_info;

// Populate `out` with the ordered graphics backends attempted by RobloxViewStudio::createView
// (0x00bf6660). Returns the number of backends written (0 for HW_STUDIO_GFX_NO_GRAPHICS).
// Rewrites OpenGL -> Automatic when `gl_disable_on_windows` is non-zero, and falls back to
// Automatic (D3D11 [, OpenGL]) for Metal and other Win32 default arms.
size_t hw_studio_select_graphics_backends(hw_studio_graphics_mode mode, int gl_disable_on_windows,
                                          hw_studio_graphics_mode *out, size_t max_out);

// Translate CRenderSettings::GraphicsMode to RBX::Graphics::Device::API via table 0x03f93630.
// Returns -1 for unmapped modes (e.g. Automatic=1, NoGraphics=9).
int hw_studio_graphics_mode_to_device_api(int mode);

// Compute StudioEmbeddedAuthorizationDialog fixed client size from main window dimensions.
void hw_studio_embedded_auth_dialog_size(int parent_w, int parent_h, int *out_w, int *out_h);

// Format the OAuth named-pipe server name ("RBX_STUDIO_NS-<pid>" or "\\.\pipe\RBX_STUDIO_NS-<pid>").
int hw_studio_oauth_pipe_name(uint32_t pid, int win32_prefix, char *out, size_t out_cap);

// Format the QSettings Qtitan dock layout key for mode 0 (edit_), 1 (play_), or 2 (pserv_).
int hw_studio_dock_layout_key(int mode, char *out, size_t out_cap);

// Return the QAction objectName registered in UpdateUIManager::initDockWidgetActions (0x00d9cc70)
// for a dock ID (0..7, 9..12, 14), or NULL if unmapped.
const char *hw_studio_dock_action_name(int dock_id);

// Return the file-dialog extension glob (0x05bc97f0) or translation key (0x05bc97f8) for a
// Studio file-type enum ID (0, 1, 2, 5, 6, 9, 10, 11), or NULL if unknown.
const char *hw_studio_file_type_glob(int file_type_id);
const char *hw_studio_file_type_key(int file_type_id);

// Return 1 if `path` ends with ".rbxp" case-insensitively (0x02160510), else 0.
int hw_studio_is_project_path(const char *path);

// Compute QTextDocumentPrivate::availableUndoSteps (0x1000f680) and availableRedoSteps (0x1000f660).
int hw_studio_textdoc_available_undo_steps(int undo_enabled, int undo_state);
int hw_studio_textdoc_available_redo_steps(int undo_enabled, int stack_size, int undo_state);

// Return 1 if an inactive RobloxViewStudio should render on this frame (0x00bf75e0: 1 of 4 frames).
int hw_studio_inactive_viewport_should_render(uint32_t frame_counter);

// Return the relative Qtitan::DockPanelArea (1=Left, 2=Right, 4=Top, 8=Bottom) used by
// StudioDockPanelManager::setDockWidgetVisible (0x00da8f40) when docking next to an existing sibling.
// Returns `default_area` when no sibling exists, 2 (Right) for Top/Bottom siblings, else 8 (Bottom).
int hw_studio_dock_relative_area(int default_area, int has_sibling);

// Return 1 for valid Qtitan Office2016Style theme IDs (1=White, 3=Black, 0x00ef7e00), else 0.
int hw_studio_office_theme_valid(int theme_id);

typedef enum hw_studio_attr_type {
	HW_STUDIO_ATTR_STRING = 0x02,
	HW_STUDIO_ATTR_BOOL = 0x03,
	HW_STUDIO_ATTR_DOUBLE = 0x06,
	HW_STUDIO_ATTR_UDIM = 0x09,
	HW_STUDIO_ATTR_UDIM2 = 0x0a,
	HW_STUDIO_ATTR_BRICK_COLOR = 0x0b,
	HW_STUDIO_ATTR_COLOR3 = 0x0c,
	HW_STUDIO_ATTR_VECTOR2 = 0x0d,
	HW_STUDIO_ATTR_VECTOR3 = 0x0e,
	HW_STUDIO_ATTR_NUMBER_RANGE = 0x1b,
	HW_STUDIO_ATTR_RECT = 0x1f,
} hw_studio_attr_type;

typedef struct hw_studio_attr_entry {
	char name[128];
	uint8_t type;
	char str_val[256];
	uint8_t bool_val;
	double double_val;
	uint32_t u32_val;
	float floats[4]; // Color3 [0..2], Vector2 [0..1], Vector3 [0..2], NumberRange [0..1], Rect [0..3], UDim/UDim2 scales
	int32_t ints[2]; // UDim offset [0], UDim2 offsets [0..1]
} hw_studio_attr_entry;

// Decode a Roblox AttributesSerialize binary blob (u32 count + [u32 nameLen, name, u8 type, value]*).
int hw_studio_decode_attributes(const uint8_t *buf, size_t len, hw_studio_attr_entry *out, size_t max_out,
                                size_t *out_count, char *err, size_t err_cap);

// Encode Roblox AttributesSerialize entries into the binary wire format.
int hw_studio_encode_attributes(const hw_studio_attr_entry *entries, size_t count, uint8_t *out, size_t out_cap,
                                size_t *out_written, char *err, size_t err_cap);

// Decode a Roblox CollectionService Tags blob (NUL-separated UTF-8 tag strings).
int hw_studio_decode_tags(const uint8_t *buf, size_t len, char (*out_tags)[64], size_t max_tags, size_t *out_count);

// Encode UTF-8 tag strings into a Roblox CollectionService Tags blob (NUL-separated).
int hw_studio_encode_tags(const char *const *tags, size_t count, uint8_t *out, size_t out_cap, size_t *out_written);

// Classify a Studio 0.751 HTTP API path into a canonical service bucket ("oauth2", "datastores",
// "messaging", "badges", "marketplace", "teleport", "text_filter", "asset_delivery", "gamejoin",
// "toolbox", "develop", "team_create", "presence", "avatar", or NULL if unrecognized).
const char *hw_studio_api_route_classify(const char *path);

// Format a StudioCookieManager Windows Credential Manager target ("<base_url>:RobloxStudioAuth<key>").
int hw_studio_cookie_cred_target(const char *base_url, const char *key, char *out, size_t out_cap);

// Derive BuiltInPlugins / BuiltInStandalonePlugins path from AppSettings <ContentFolder> (0x00eab4c0).
int hw_studio_app_settings_plugin_dir(const char *content_folder, int standalone, char *out, size_t out_cap);

// Classify a place/model header per Serializer::checkHeaderForXML (0x01665c60):
// returns 1 for binary ("<roblox!"), 0 for XML (first byte '<'), or -1 on short/invalid input.
int hw_studio_rbxm_classify_format(const uint8_t *data, size_t len);

// Validate and parse a 32-byte binary .rbxl/.rbxm header (SerializerBinary::deserialize, 0x015874b0).
int hw_studio_rbxm_parse_header(const uint8_t *data, size_t len, hw_studio_rbxm_header *out, char *err, size_t err_cap);

// Encode a 32-byte binary .rbxl/.rbxm header (magic + signature + version 0 + counts).
int hw_studio_rbxm_encode_header(const hw_studio_rbxm_header *hdr, uint8_t out[32]);

// Validate and parse a 16-byte .rbxl/.rbxm chunk header (SerializerBinary::readChunk, 0x01589a00).
int hw_studio_rbxm_parse_chunk_header(const uint8_t *data, size_t len, hw_studio_rbxm_chunk_header *out, char *err,
                                      size_t err_cap);

// Encode a 16-byte .rbxl/.rbxm chunk header (4-byte tag + compLen + uncompLen + reserved).
int hw_studio_rbxm_encode_chunk_header(const char tag[4], uint32_t compressed_len, uint32_t uncompressed_len,
                                       uint32_t reserved, uint8_t out[16]);

// Determine .rbxl/.rbxm chunk compression from compressedLen and first 4 payload bytes (0x01589ab9).
hw_studio_rbxm_compression hw_studio_rbxm_detect_compression(uint32_t compressed_len, const uint8_t *payload,
                                                             size_t payload_len);

// Decode byte-interleaved big-endian zigzag-delta referent IDs (sub_158A1D0, 0x0158a1d0).
int hw_studio_rbxm_decode_referents(const uint8_t *buf, size_t len, int32_t *out, size_t count);

// Encode referent IDs into byte-interleaved big-endian zigzag-delta wire format.
int hw_studio_rbxm_encode_referents(const int32_t *refs, size_t count, uint8_t *out, size_t out_cap);

// Decode byte-interleaved big-endian zigzag Int32 values (PROP 0x03).
int hw_studio_rbxm_decode_int32s(const uint8_t *buf, size_t len, int32_t *out, size_t count);

// Encode Int32 values into byte-interleaved big-endian zigzag wire format (PROP 0x03).
int hw_studio_rbxm_encode_int32s(const int32_t *vals, size_t count, uint8_t *out, size_t out_cap);

// Decode byte-interleaved big-endian zigzag Int64 values (PROP 0x1b).
int hw_studio_rbxm_decode_int64s(const uint8_t *buf, size_t len, int64_t *out, size_t count);

// Encode Int64 values into byte-interleaved big-endian zigzag wire format (PROP 0x1b).
int hw_studio_rbxm_encode_int64s(const int64_t *vals, size_t count, uint8_t *out, size_t out_cap);

// Parse an uncompressed INST chunk payload (SerializerBinary::readInst, 0x015859b0).
int hw_studio_rbxm_parse_inst(const uint8_t *payload, size_t len, hw_studio_rbxm_inst_chunk *out,
                              int32_t *out_referents, size_t max_referents, uint8_t *out_service_markers,
                              size_t max_markers, char *err, size_t err_cap);

// Encode an uncompressed INST chunk payload; writes bytes used to `out_written` if non-NULL.
int hw_studio_rbxm_encode_inst(const hw_studio_rbxm_inst_chunk *inst, const int32_t *referents,
                               const uint8_t *service_markers, uint8_t *out, size_t out_cap, size_t *out_written);

// Parse an uncompressed PRNT chunk payload (SerializerBinary::readPrnt, 0x015869c0).
int hw_studio_rbxm_parse_prnt(const uint8_t *payload, size_t len, hw_studio_rbxm_prnt_chunk *out,
                              int32_t *out_child_refs, int32_t *out_parent_refs, size_t max_links, char *err,
                              size_t err_cap);

// Encode an uncompressed PRNT chunk payload; writes bytes used to `out_written` if non-NULL.
int hw_studio_rbxm_encode_prnt(const int32_t *child_refs, const int32_t *parent_refs, uint32_t link_count,
                               uint8_t *out, size_t out_cap, size_t *out_written);

// Parse an uncompressed META chunk payload (SerializerBinary::readMeta, 0x01586650) and optionally
// look up `key` (writing value to `out_val` and setting `*out_found = 1`).
int hw_studio_rbxm_meta_find(const uint8_t *payload, size_t len, const char *key, char *out_val, size_t val_cap,
                             int *out_found, uint32_t *out_entry_count, char *err, size_t err_cap);

// Validate an uncompressed SSTR shared-string chunk (0x01587af0), report entry count, and optionally
// extract the 16-byte MD5 and data slice for `want_index`.
int hw_studio_rbxm_sstr_inspect(const uint8_t *payload, size_t len, uint32_t want_index, uint32_t *out_count,
                                uint8_t out_md5[16], const uint8_t **out_data, size_t *out_data_len, char *err,
                                size_t err_cap);

// Parse the header of an uncompressed PROP chunk (SerializerBinary::readProp, 0x01586e70).
int hw_studio_rbxm_parse_prop_header(const uint8_t *payload, size_t len, hw_studio_rbxm_prop_header *out, char *err,
                                     size_t err_cap);

// Encode the header of an uncompressed PROP chunk (classId + propName + typeId).
int hw_studio_rbxm_encode_prop_header(uint32_t class_id, const char *prop_name, uint8_t type_id, uint8_t *out,
                                      size_t out_cap, size_t *out_written);

// Decode byte-interleaved rotated IEEE-754 Float32 values (sign bit rotated to LSB).
int hw_studio_rbxm_decode_floats(const uint8_t *buf, size_t len, float *out, size_t count);

// Encode IEEE-754 Float32 values into byte-interleaved rotated wire format.
int hw_studio_rbxm_encode_floats(const float *vals, size_t count, uint8_t *out, size_t out_cap);

// Decode 3-plane interleaved rotated Float32 Vector3 values (PROP 0x0e) into packed [x,y,z] triples.
int hw_studio_rbxm_decode_vector3s(const uint8_t *buf, size_t len, float *out_xyz, size_t count);

// Encode packed [x,y,z] Vector3 triples into 3-plane interleaved rotated Float32 wire format (PROP 0x0e).
int hw_studio_rbxm_encode_vector3s(const float *xyz, size_t count, uint8_t *out, size_t out_cap);

// Decode 3-plane Color3uint8 values (PROP 0x1a) into packed [r,g,b] triples.
int hw_studio_rbxm_decode_color3uint8(const uint8_t *buf, size_t len, uint8_t *out_rgb, size_t count);

// Encode packed [r,g,b] Color3uint8 triples into 3-plane wire format (PROP 0x1a).
int hw_studio_rbxm_encode_color3uint8(const uint8_t *rgb, size_t count, uint8_t *out, size_t out_cap);

// Validate `count` sequential length-prefixed strings (PROP 0x01) and return slice at `index`.
int hw_studio_rbxm_decode_string_at(const uint8_t *buf, size_t len, size_t count, size_t index, const uint8_t **out_ptr,
                                    size_t *out_len);

// Encode `count` C strings into sequential length-prefixed wire format (PROP 0x01).
int hw_studio_rbxm_encode_strings(const char *const *strs, size_t count, uint8_t *out, size_t out_cap,
                                  size_t *out_written);

// Decode UDim values (PROP 0x06): interleaved Float32 scales + interleaved zigzag Int32 offsets.
int hw_studio_rbxm_decode_udims(const uint8_t *buf, size_t len, hw_studio_rbxm_udim *out, size_t count);

// Encode UDim values (PROP 0x06) into interleaved Float32 scales + zigzag Int32 offsets.
int hw_studio_rbxm_encode_udims(const hw_studio_rbxm_udim *vals, size_t count, uint8_t *out, size_t out_cap);

// Decode UDim2 values (PROP 0x07): scaleX, scaleY, offsetX, offsetY planes.
int hw_studio_rbxm_decode_udim2s(const uint8_t *buf, size_t len, hw_studio_rbxm_udim2 *out, size_t count);

// Encode UDim2 values (PROP 0x07) into scaleX, scaleY, offsetX, offsetY planes.
int hw_studio_rbxm_encode_udim2s(const hw_studio_rbxm_udim2 *vals, size_t count, uint8_t *out, size_t out_cap);

// Decode NumberRange values (PROP 0x17): N pairs of little-endian IEEE-754 float32 (min, max).
int hw_studio_rbxm_decode_number_ranges(const uint8_t *buf, size_t len, hw_studio_rbxm_number_range *out, size_t count);

// Encode NumberRange values into N pairs of little-endian IEEE-754 float32 (PROP 0x17).
int hw_studio_rbxm_encode_number_ranges(const hw_studio_rbxm_number_range *vals, size_t count, uint8_t *out,
                                        size_t out_cap);

// Decode PhysicalProperties values (PROP 0x19, 0x0158a8d0): per-instance flag (0=default, 1=5 LE f32).
int hw_studio_rbxm_decode_phys_props(const uint8_t *buf, size_t len, hw_studio_rbxm_phys_props *out, size_t count);

// Encode PhysicalProperties values (PROP 0x19); writes bytes used to `out_written` if non-NULL.
int hw_studio_rbxm_encode_phys_props(const hw_studio_rbxm_phys_props *vals, size_t count, uint8_t *out, size_t out_cap,
                                     size_t *out_written);

// Decode byte-interleaved big-endian uint32 values (PROP 0x0b BrickColor, 0x12 Enum, 0x1c SharedString).
int hw_studio_rbxm_decode_u32s(const uint8_t *buf, size_t len, uint32_t *out, size_t count);

// Encode uint32 values into byte-interleaved big-endian wire format.
int hw_studio_rbxm_encode_u32s(const uint32_t *vals, size_t count, uint8_t *out, size_t out_cap);

// Decode a Roblox CFrame axis-aligned orientation ID (1..36, e.g. 0x02 = identity) into a row-major 3x3 matrix.
int hw_studio_rbxm_decode_cframe_orient(uint8_t orient_id, float out_rot[9]);

// Decode CFrame values (PROP 0x10): orientation byte (0=9 LE floats, 1..36=axis enum) + interleaved X/Y/Z.
int hw_studio_rbxm_decode_cframes(const uint8_t *buf, size_t len, hw_studio_rbxm_cframe *out, size_t count);

// Encode CFrame values (PROP 0x10) as raw 9-float rotation matrices + interleaved X/Y/Z.
int hw_studio_rbxm_encode_cframes(const hw_studio_rbxm_cframe *vals, size_t count, uint8_t *out, size_t out_cap);

// Decode OptionalCFrame values (PROP 0x1e): u8(0x10) + CFrames + u8(0x02) + presence bytes.
int hw_studio_rbxm_decode_opt_cframes(const uint8_t *buf, size_t len, hw_studio_rbxm_opt_cframe *out, size_t count);

// Encode OptionalCFrame values (PROP 0x1e) as u8(0x10) + raw CFrames + u8(0x02) + presence bytes.
int hw_studio_rbxm_encode_opt_cframes(const hw_studio_rbxm_opt_cframe *vals, size_t count, uint8_t *out,
                                      size_t out_cap);

// Decode 2-plane interleaved rotated Float32 Vector2 values (PROP 0x0d) into packed [x,y] pairs.
int hw_studio_rbxm_decode_vector2s(const uint8_t *buf, size_t len, float *out_xy, size_t count);

// Encode packed [x,y] Vector2 pairs into 2-plane interleaved rotated Float32 wire format (PROP 0x0d).
int hw_studio_rbxm_encode_vector2s(const float *xy, size_t count, uint8_t *out, size_t out_cap);

// Decode 3-plane interleaved rotated Float32 Color3 values (PROP 0x0c) into packed [r,g,b] triples.
int hw_studio_rbxm_decode_color3s(const uint8_t *buf, size_t len, float *out_rgb, size_t count);

// Encode packed [r,g,b] Color3 triples into 3-plane interleaved rotated Float32 wire format (PROP 0x0c).
int hw_studio_rbxm_encode_color3s(const float *rgb, size_t count, uint8_t *out, size_t out_cap);

// Decode 8-byte interleaved big-endian uint64 values (PROP 0x21 SecurityCapabilities).
int hw_studio_rbxm_decode_u64s(const uint8_t *buf, size_t len, uint64_t *out, size_t count);

// Encode uint64 values into 8-byte interleaved big-endian wire format (PROP 0x21).
int hw_studio_rbxm_encode_u64s(const uint64_t *vals, size_t count, uint8_t *out, size_t out_cap);

// Decode N little-endian IEEE-754 Float64 values (PROP 0x05).
int hw_studio_rbxm_decode_float64s(const uint8_t *buf, size_t len, double *out, size_t count);

// Encode N IEEE-754 Float64 values into little-endian wire format (PROP 0x05).
int hw_studio_rbxm_encode_float64s(const double *vals, size_t count, uint8_t *out, size_t out_cap);

// Decode 4-plane interleaved rotated Float32 Rect values (PROP 0x18: minX, minY, maxX, maxY).
int hw_studio_rbxm_decode_rects(const uint8_t *buf, size_t len, hw_studio_rbxm_rect *out, size_t count);

// Encode Rect values into 4-plane interleaved rotated Float32 wire format (PROP 0x18).
int hw_studio_rbxm_encode_rects(const hw_studio_rbxm_rect *vals, size_t count, uint8_t *out, size_t out_cap);

// Decode 16-byte column-interleaved UniqueId values (PROP 0x1f) into packed 16-byte entries.
int hw_studio_rbxm_decode_unique_ids(const uint8_t *buf, size_t len, uint8_t (*out_ids)[16], size_t count);

// Encode packed 16-byte UniqueId entries into column-interleaved wire format (PROP 0x1f).
int hw_studio_rbxm_encode_unique_ids(const uint8_t (*ids)[16], size_t count, uint8_t *out, size_t out_cap);

// Decode sequential Font records (PROP 0x20: family, u16 weight, u8 style, cachedFaceId).
int hw_studio_rbxm_decode_fonts(const uint8_t *buf, size_t len, hw_studio_rbxm_font *out, size_t count);

// Encode sequential Font records (PROP 0x20); writes bytes used to `out_written` if non-NULL.
int hw_studio_rbxm_encode_fonts(const hw_studio_rbxm_font *vals, size_t count, uint8_t *out, size_t out_cap,
                                size_t *out_written);

// Decode N sequential Ray records (PROP 0x08: 6 little-endian f32 per Ray: origin xyz + dir xyz).
int hw_studio_rbxm_decode_rays(const uint8_t *buf, size_t len, hw_studio_rbxm_ray *out, size_t count);

// Encode N sequential Ray records into little-endian wire format (PROP 0x08).
int hw_studio_rbxm_encode_rays(const hw_studio_rbxm_ray *vals, size_t count, uint8_t *out, size_t out_cap);

// Decode N sequential Vector3int16 records (PROP 0x14: 3 little-endian i16 per vector).
int hw_studio_rbxm_decode_vec3i16s(const uint8_t *buf, size_t len, hw_studio_rbxm_vec3i16 *out, size_t count);

// Encode N sequential Vector3int16 records into little-endian wire format (PROP 0x14).
int hw_studio_rbxm_encode_vec3i16s(const hw_studio_rbxm_vec3i16 *vals, size_t count, uint8_t *out, size_t out_cap);

// Decode modern Content array (PROP 0x22: interleaved sourceTypes + uriCount/uris + objCount/refs).
int hw_studio_rbxm_decode_contents(const uint8_t *buf, size_t len, hw_studio_rbxm_content *out, size_t count);

// Encode modern Content array (PROP 0x22); writes bytes used to `out_written` if non-NULL.
int hw_studio_rbxm_encode_contents(const hw_studio_rbxm_content *vals, size_t count, uint8_t *out, size_t out_cap,
                                   size_t *out_written);

// Decode a single NumberSequence record (PROP 0x15: u32 kpCount + N*(time,value,envelope) LE f32).
// Writes consumed byte count to `out_consumed` if non-NULL.
int hw_studio_rbxm_decode_number_seq(const uint8_t *buf, size_t len, hw_studio_rbxm_num_seq_kp *out, size_t max_kps,
                                     size_t *out_count, size_t *out_consumed);

// Encode a single NumberSequence record (PROP 0x15); writes bytes used to `out_written` if non-NULL.
int hw_studio_rbxm_encode_number_seq(const hw_studio_rbxm_num_seq_kp *kps, size_t count, uint8_t *out, size_t out_cap,
                                     size_t *out_written);

// Decode a single ColorSequence record (PROP 0x16: u32 kpCount + N*(time,r,g,b,envelope) LE f32).
int hw_studio_rbxm_decode_color_seq(const uint8_t *buf, size_t len, hw_studio_rbxm_col_seq_kp *out, size_t max_kps,
                                    size_t *out_count, size_t *out_consumed);

// Encode a single ColorSequence record (PROP 0x16); writes bytes used to `out_written` if non-NULL.
int hw_studio_rbxm_encode_color_seq(const hw_studio_rbxm_col_seq_kp *kps, size_t count, uint8_t *out, size_t out_cap,
                                    size_t *out_written);

// Validate and copy Faces (PROP 0x09, mask 0x3F) or Axes (PROP 0x0a, mask 0x07) bitmask arrays.
int hw_studio_rbxm_decode_bitmasks(const uint8_t *buf, size_t len, uint8_t valid_mask, uint8_t *out, size_t count);

// Validate and encode Faces (0x3F) or Axes (0x07) bitmask arrays.
int hw_studio_rbxm_encode_bitmasks(const uint8_t *vals, size_t count, uint8_t valid_mask, uint8_t *out, size_t out_cap);

// Return the canonical Roblox binary PROP type name for type_id (0x01..0x23), or NULL if unknown.
const char *hw_studio_rbxm_prop_type_name(uint8_t type_id);

// Map Studio CommandBar security identity names to numeric levels (0x00ed6310):
// "GameScript" -> 2, "CommandBar" -> 4, "ElevatedStudioPlugin" -> 6, else -1.
int hw_studio_security_identity_level(const char *name);

// Build the exact 7-key UTF-8 JSON envelope sent over \\.\pipe\RBX_STUDIO_NS-<pid>.
int hw_studio_oauth_build_envelope(const char *base_url, const char *app_name, uint32_t pid, const char *code,
                                   const char *state, hw_buf *out, char *err, size_t err_cap);

// Strictly validate a received RBX_STUDIO_NS-<pid> JSON envelope against sub_FC7610/sub_FCCE80 rules.
// Rejects userid combined with code/state (Mismatch 1), missing code or state (Mismatch 2),
// wrong BuildIdentifier (Mismatch 3), wrong SchemaVersion/Event/ProcessContext/ProcessId,
// unknown inner keys, and state mismatch. Writes decoded `code` to `out_code`.
int hw_studio_oauth_validate_envelope(const char *json, size_t len, const char *expected_build_id,
                                      const char *expected_state, char *out_code, size_t code_cap, char *err,
                                      size_t err_cap);

// Validate inner LaunchAuthConfig JSON for Mode 1 (WebLaunchUserId, 0x00fccfbf): requires decimal
// int64 `userid` and rejects `code`, `state`, or unknown keys.
int hw_studio_oauth_validate_launch_mode1(const char *msg_json, size_t msg_len, int64_t *out_userid, char *err,
                                          size_t err_cap);

// Parse RobloxStudioRibbon.xml (skipping XML comments) and count TabPage, Group, QuickAccessBar
// addaction items, and SystemPopup direct items.
int hw_studio_ribbon_inspect_xml(const char *xml_path, hw_studio_ribbon_stats *out, char *err, size_t err_cap);

// Parse SystemMenu.xml or StartPageSystemMenu.xml (skipping XML comments) and count Menu, SubMenu,
// Action, Separator, Expansion, ActionGroup, and gated/platform attributes.
int hw_studio_system_menu_inspect_xml(const char *path, hw_studio_system_menu_stats *out, char *err, size_t err_cap);

// Look up a named <Action name="..."> in SystemMenu.xml / StartPageSystemMenu.xml and extract its
// enclosing Menu/SubMenu names plus its own fflag/internal/isWindowsOnly/debugOnly attributes.
int hw_studio_system_menu_find_action_xml(const char *path, const char *action_name,
                                          hw_studio_system_menu_action_info *out, char *err, size_t err_cap);

// Parse ApplicationConfig/OAuth2Config.json and extract distributors.Global (and optional
// distributors.ChinaJointVenture) clientId and metadataUrl plus distributor count.
int hw_studio_oauth2_config_inspect_json(const char *path, hw_studio_oauth2_config *out, char *err, size_t err_cap);

// Parse AppSettings.xml and extract ContentFolder and BaseUrl elements.
int hw_studio_app_settings_inspect_xml(const char *path, hw_studio_app_settings *out, char *err, size_t err_cap);

// Parse ComponentTypes.d.luau (skipping Luau comments) and count export types, declare extern
// types, methods, and ComponentScriptSignal fields.
int hw_studio_component_types_inspect_luau(const char *path, hw_studio_component_types_stats *out, char *err,
                                           size_t err_cap);

// Look up a specific `declare extern type <type_name> with ... end` in ComponentTypes.d.luau and
// report whether it exists along with its method and signal counts.
int hw_studio_component_types_find_extern_luau(const char *path, const char *type_name,
                                               hw_studio_component_extern_info *out, char *err, size_t err_cap);

// Look up a specific `export type <type_name> = { ... }` in ComponentTypes.d.luau and report its
// total and optional (`?`) field counts.
int hw_studio_component_types_find_export_luau(const char *path, const char *type_name,
                                               hw_studio_component_export_info *out, char *err, size_t err_cap);

// Look up a method signature (`function <method_name>(...): ...`) inside `declare extern type
// <extern_type> with ... end` in ComponentTypes.d.luau.
int hw_studio_component_types_find_method_luau(const char *path, const char *extern_type, const char *method_name,
                                               char *out_sig, size_t sig_cap, int *out_found, char *err,
                                               size_t err_cap);

// Look up a signal payload type (`<signal_name>: ComponentScriptSignal<...>`) inside `declare
// extern type <extern_type> with ... end` in ComponentTypes.d.luau.
int hw_studio_component_types_find_signal_luau(const char *path, const char *extern_type, const char *signal_name,
                                               char *out_type, size_t type_cap, int *out_found, char *err,
                                               size_t err_cap);

// Parse ReflectionMetadata.xml and count ReflectionMetadataClass/Member/Enum/container Item entries,
// ExplorerImageIndex, and PreferredParent properties.
int hw_studio_reflection_metadata_inspect_xml(const char *path, hw_studio_reflection_stats *out, char *err,
                                              size_t err_cap);

// Look up a named ReflectionMetadataClass in ReflectionMetadata.xml and extract its direct
// Properties (ExplorerImageIndex, ExplorerOrder, ClassCategory, PreferredParent, PreferredParents,
// Browsable, Insertable, Deprecated).
int hw_studio_reflection_find_class_xml(const char *path, const char *class_name, hw_studio_reflection_class_info *out,
                                        char *err, size_t err_cap);

// Look up a named ReflectionMetadataEnum in ReflectionMetadata.xml and count its direct
// ReflectionMetadataEnumItem entries along with the first and last item names.
int hw_studio_reflection_find_enum_xml(const char *path, const char *enum_name, hw_studio_reflection_enum_info *out,
                                       char *err, size_t err_cap);

// Look up a named ReflectionMetadataMember inside a ReflectionMetadataClass and extract its
// PropertyOrder, Deprecated, Browsable, SliderScaling, Constraint, and FFlag properties.
int hw_studio_reflection_find_member_xml(const char *path, const char *class_name, const char *member_name,
                                         hw_studio_reflection_member_info *out, char *err, size_t err_cap);

#endif
