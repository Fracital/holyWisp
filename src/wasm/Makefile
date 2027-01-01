CLANG   ?= clang
WASM_LD ?= $(shell command -v wasm-ld 2>/dev/null || echo /home/dev/emsdk/upstream/bin/wasm-ld)

CFLAGS  := --target=wasm32 -std=c11 -O3 -msimd128 -mbulk-memory -nostdlib -ffreestanding \
           -fno-stack-protector -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes \
           -Wmissing-prototypes -Werror
LDFLAGS := --no-entry --initial-memory=262144 --global-base=8192 -z stack-size=8192 \
           --export-dynamic --strip-debug

SRCS := hw_wasm_proto.c hw_wasm_crypto.c hw_wasm_tls.c
OBJS := $(SRCS:.c=.o)
OUT  := holywisp-client.wasm

.PHONY: all clean

all: $(OUT)

%.o: %.c hw_wasm_mem.h
	$(CLANG) $(CFLAGS) -c $< -o $@

$(OUT): $(OBJS)
	$(WASM_LD) $(LDFLAGS) $(OBJS) -o $@

clean:
	rm -f $(OBJS) $(OUT)
