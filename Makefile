CC ?= cc
PKG_CONFIG ?= pkg-config
CFLAGS ?= -O2 -Wall -Wextra -Wpedantic
BUILD_DIR ?= $(CURDIR)/build

.PHONY: all clean
all:
	test -f "$(BUILD_DIR)/include/llama.h" && test -f "$(BUILD_DIR)/lib/libllama.so" || { echo 'Missing pinned dependencies. Run ./install.sh.' >&2; exit 1; }
	mkdir -p "$(BUILD_DIR)/bin"
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -I"$(BUILD_DIR)/include" \
		$$($(PKG_CONFIG) --cflags json-c readline) src/gogo.c src/llm.c \
		-L"$(BUILD_DIR)/lib" -Wl,--disable-new-dtags,-rpath,'$$ORIGIN/../lib' \
		-Wl,-rpath-link,"$(BUILD_DIR)/lib" -lllama -lggml \
		$$($(PKG_CONFIG) --libs json-c readline) $(LDFLAGS) -o "$(BUILD_DIR)/bin/gogo"

clean:
	rm -rf -- build
