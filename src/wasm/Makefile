CLANG   ?= clang
WASM_LD ?= $(shell command -v wasm-ld 2>/dev/null || echo /home/dev/emsdk/upstream/bin/wasm-ld)

CFLAGS  := --target=wasm32 -std=c11 -O3 -msimd128 -mbulk-memory -nostdlib -ffreestanding \
           -fno-stack-protector -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes \
           -Wmissing-prototypes -Werror
CSIZEFLAGS := --target=wasm32 -std=c11 -Oz -msimd128 -mbulk-memory -nostdlib -ffreestanding \
           -fno-stack-protector -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes \
           -Wmissing-prototypes -Werror
LDFLAGS := --no-entry --initial-memory=655360 --global-base=8192 --no-stack-first -z stack-size=24576 \
           --export-dynamic --strip-all --gc-sections

SRCS := hw_wasm_proto.c hw_wasm_crypto.c hw_wasm_inflate.c hw_wasm_zstd.c hw_wasm_tls.c hw_wasm_roots.c hw_wasm_sig.c hw_wasm_x509.c
OBJS := $(SRCS:.c=.o)
OUT  := holywisp-client.wasm

.PHONY: all clean

all: $(OUT)

hw_wasm_proto.o: hw_wasm_proto.c hw_wasm_mem.h
	$(CLANG) $(CFLAGS) -c $< -o $@

hw_wasm_crypto.o: hw_wasm_crypto.c hw_wasm_mem.h
	$(CLANG) $(CFLAGS) -c $< -o $@

hw_wasm_inflate.o: hw_wasm_inflate.c hw_wasm_inflate.h hw_wasm_zstd.h hw_wasm_mem.h
	$(CLANG) $(CSIZEFLAGS) -c $< -o $@

hw_wasm_zstd.o: hw_wasm_zstd.c hw_wasm_zstd.h hw_wasm_mem.h
	$(CLANG) $(CSIZEFLAGS) -c $< -o $@

hw_wasm_roots.o: hw_wasm_roots.c hw_wasm_roots.h
	$(CLANG) $(CSIZEFLAGS) -c $< -o $@

hw_wasm_sig.o: hw_wasm_sig.c hw_wasm_sig.h hw_wasm_mem.h
	$(CLANG) $(CSIZEFLAGS) -c $< -o $@

hw_wasm_x509.o: hw_wasm_x509.c hw_wasm_x509.h hw_wasm_sig.h hw_wasm_roots.h
	$(CLANG) $(CSIZEFLAGS) -c $< -o $@

hw_wasm_tls.o: hw_wasm_tls.c hw_wasm_mem.h hw_wasm_inflate.h hw_wasm_zstd.h hw_wasm_x509.h hw_wasm_sig.h
	$(CLANG) $(CSIZEFLAGS) -c $< -o $@

$(OUT): $(OBJS)
	$(WASM_LD) $(LDFLAGS) $(OBJS) -o $@

clean:
	rm -f $(OBJS) $(OUT)
