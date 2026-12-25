# Cross-target build for reconstructed RobloxStudioBeta.exe C11 subsystems.
#
# Targets:
#   mingw  - Compile all non-ui subsystems as i386 COFF objects via i686-w64-mingw32-gcc.
#   wasm   - Compile all non-ui subsystems as wasm32-freestanding objects via zig cc
#            and link studio_decomp.wasm with --no-entry,--export-all,--allow-undefined.
#   verify - Build verify_match and compare compiled i386 objects against RobloxStudioBeta.exe.
#   clean  - Remove build directories and studio_decomp.wasm.

MINGW_CC   := i686-w64-mingw32-gcc
ZIG        := zig
HOST_CC    := gcc
CFLAGS     := -std=c11 -O2 -Wall -Wextra -Werror
WASM_FLAGS := -target wasm32-freestanding -Iwasm_include $(CFLAGS)
WASM_LD_FLAGS := --no-entry --export-all -z stack-size=2097152

PE_BINARY  ?= /home/dev/.cache/vibeos-roblox-studio/stage/RobloxStudioBeta.exe

SRCS := \
	serializer/serializer_header.c \
	serializer/serializer_chunk.c \
	serializer/serializer_binary.c \
	auth/app_init.c \
	auth/auth_login.c \
	plugins/plugin_gui.c \
	plugins/plugin_manager.c \
	plugins/plugin_security.c \
	client_bridge/network_replicator.c \
	client_bridge/play_session.c \
	client_bridge/task_scheduler.c \
	engine_surfaces/http_assets.c \
	engine_surfaces/luau_script_context.c \
	engine_surfaces/reflection_history.c \
	engine_surfaces/render_viewport.c \
	verbs/edit_verbs.c \
	world/camera_math.c \
	world/part_physics.c \
	ui/mainwindow_docks.c \
	ui/mainwindow_open.c \
	ui/ribbon_bar.c \
	ui/ribbon_dispatch.c \
	ui/ribbon_main_window.c

WASM_SRCS := $(SRCS) wasm_host_api.c wasm_runtime_shims.c wasm_ui_driver.c rbxm_insert.c

BUILD_DIR   := build
MINGW_DIR   := $(BUILD_DIR)/mingw
WASM_DIR    := $(BUILD_DIR)/wasm
MINGW_OBJS  := $(patsubst %.c,$(MINGW_DIR)/%.o,$(SRCS))
WASM_OBJS   := $(patsubst %.c,$(WASM_DIR)/%.o,$(WASM_SRCS))
WASM_ZIG_OBJ := $(WASM_DIR)/zstd_decompress.o
WASM_OUT    := studio_decomp.wasm
VERIFY_BIN  := $(BUILD_DIR)/verify_match

.PHONY: all mingw wasm verify clean

all: mingw wasm

$(MINGW_DIR)/%.o: %.c studio_abi.h
	@mkdir -p $(dir $@)
	$(MINGW_CC) $(CFLAGS) -c $< -o $@

$(WASM_DIR)/%.o: %.c studio_abi.h
	@mkdir -p $(dir $@)
	$(ZIG) cc $(WASM_FLAGS) -c $< -o $@

mingw: $(MINGW_OBJS)

wasm: $(WASM_OUT)

$(WASM_ZIG_OBJ): zstd_decompress_wasm.zig
	@mkdir -p $(dir $@)
	$(ZIG) build-obj -target wasm32-freestanding -O ReleaseSmall -femit-bin=$@ $<

$(WASM_OUT): $(WASM_OBJS) $(WASM_ZIG_OBJ)
	$(ZIG) wasm-ld $(WASM_LD_FLAGS) $(WASM_OBJS) $(WASM_ZIG_OBJ) -o $(WASM_OUT)

$(VERIFY_BIN): verify_match.c
	@mkdir -p $(dir $@)
	$(HOST_CC) $(CFLAGS) $< -o $@

VERB_MAPS := \
	--map rbx_copy_verb_do_it=0x00c9bb30:2656 \
	--map rbx_cut_verb_do_it=0x00c9c5a0:403 \
	--map rbx_insert_object_verb_do_it=0x00c9a250:1714 \
	--map rbx_color_verb_do_it=0x00c9df00:1082 \
	--map rbx_group_selection_under_model_verb_do_it=0x00c750d0:1198 \
	--map rbx_ungroup_selection_verb_do_it=0x00c75580:2556 \
	--map rbx_toggle_collision_check_verb_do_it=0x00c7bd70:219 \
	--map rbx_toggle_joint_creation_verb_do_it=0x00c7be50:184 \
	--map rbx_dragger_mode_changed_verb_do_it=0x00c7bb70:290 \
	--map rbx_start_team_test_verb_do_it=0x00c7a0f0:720

verify: $(VERIFY_BIN) $(MINGW_OBJS)
	./$(VERIFY_BIN) $(PE_BINARY) $(VERB_MAPS) $(MINGW_DIR)/verbs/edit_verbs.o

clean:
	rm -rf $(BUILD_DIR) $(WASM_OUT)

-include Makefile.lift
