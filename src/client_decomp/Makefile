# Cross-target build for reconstructed RobloxPlayerBeta.exe C11 subsystems.
#
# Targets:
#   mingw  - Compile all client subsystems as x86-64 COFF objects via x86_64-w64-mingw32-gcc.
#   wasm   - Compile all client subsystems as wasm32-freestanding objects via zig cc
#            and link client_decomp.wasm with --no-entry --export-all --allow-undefined.
#   test   - Build and run host unit test binary (build/test_client_decomp).
#   clean  - Remove build directories and client_decomp.wasm.

MINGW_CC      := x86_64-w64-mingw32-gcc
ZIG           := zig
HOST_CC       := gcc
CFLAGS        := -std=c11 -O2 -Wall -Wextra -Werror
WASM_FLAGS    := -target wasm32-freestanding -Iwasm_include $(CFLAGS)
WASM_LD_FLAGS := --no-entry --export-all --allow-undefined

SRCS := \
	voice/voice_chat_service.c \
	audio/audio_graph.c \
	net/raknet_client.c \
	engine/data_model.c \
	engine/task_scheduler.c

BUILD_DIR  := build
MINGW_DIR  := $(BUILD_DIR)/mingw
WASM_DIR   := $(BUILD_DIR)/wasm
MINGW_OBJS := $(patsubst %.c,$(MINGW_DIR)/%.o,$(SRCS))
WASM_OBJS  := $(patsubst %.c,$(WASM_DIR)/%.o,$(SRCS))
WASM_OUT   := client_decomp.wasm
TEST_BIN   := $(BUILD_DIR)/test_client_decomp

.PHONY: all mingw wasm test clean

all: mingw wasm

$(MINGW_DIR)/%.o: %.c client_abi.h
	@mkdir -p $(dir $@)
	$(MINGW_CC) $(CFLAGS) -c $< -o $@

$(WASM_DIR)/%.o: %.c client_abi.h
	@mkdir -p $(dir $@)
	$(ZIG) cc $(WASM_FLAGS) -c $< -o $@

mingw: $(MINGW_OBJS)

wasm: $(WASM_OUT)

$(WASM_OUT): $(WASM_OBJS)
	$(ZIG) wasm-ld $(WASM_LD_FLAGS) $(WASM_OBJS) -o $(WASM_OUT)

$(TEST_BIN): $(SRCS) test_client_decomp.c client_abi.h
	@mkdir -p $(dir $@)
	$(HOST_CC) $(CFLAGS) $(SRCS) test_client_decomp.c -o $(TEST_BIN)

test: $(TEST_BIN)
	./$(TEST_BIN)

clean:
	rm -rf $(BUILD_DIR) $(WASM_OUT)
