# Gsync PS5 payload
#
# 在 PS5 上编译（需要 ps5-payload-sdk）：
#   export PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk
#   make                 # 产物 gsync-ps5.elf
#
# 在本机编译联调（macOS / Linux）：
#   make host            # 产物 gsync-ps5-host
#
# 本机自检：
#   GSYNC_DATA_DIR=/tmp/gsync ./gsync-ps5-host --check

PS5_HOST ?= ps5
PS5_PORT ?= 9021

.DEFAULT_GOAL := all

B3 := third_party/blake3
SRCS := src/main.c src/json.c src/jsonx.c src/util.c src/hash.c src/chunker.c \
        src/cas.c src/manifest.c src/store.c src/ctx.c src/sync.c src/discover.c \
        src/config.c src/httpd.c src/api.c \
        $(B3)/blake3.c $(B3)/blake3_dispatch.c $(B3)/blake3_portable.c
UI := ../../crates/core/assets/ui.html
UI_H := src/ui_html.h
HOSTBIN := gsync-ps5-host
PS5ELF := gsync-ps5.elf

# GCC 独有的截断告警在大量构造路径时噪声较大；clang 不认识这些开关
GCC_WARN := $(shell if $(CC) -dM -E -x c /dev/null 2>/dev/null | grep -q __clang__; then :; \
                else echo -Wno-format-truncation -Wno-stringop-truncation -Wno-format-overflow; fi)

# 只使用 BLAKE3 的 portable 实现，保持跨平台与构建简单
COMMON_CFLAGS := -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-variable -O2 -pthread \
                 -D_GNU_SOURCE $(GCC_WARN) \
                 -I$(B3) -Ithird_party/jsmn \
                 -DBLAKE3_NO_SSE2 -DBLAKE3_NO_SSE41 -DBLAKE3_NO_AVX2 \
                 -DBLAKE3_NO_AVX512 -DBLAKE3_USE_NEON=0

$(UI_H): $(UI) tools/embed.py
	python3 tools/embed.py $(UI) $(UI_H)

ifeq ($(PS5_PAYLOAD_SDK),)
CFLAGS := -std=c11 $(COMMON_CFLAGS)

.PHONY: all host clean

all: host

host: $(HOSTBIN)

$(HOSTBIN): $(SRCS) $(UI_H) Makefile
	$(CC) $(CFLAGS) -o $@ $(SRCS)

clean:
	rm -f $(HOSTBIN) $(PS5ELF) $(UI_H)
else
include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk

CFLAGS := $(COMMON_CFLAGS) -DGSYNC_PS5

.PHONY: all clean test

all: $(PS5ELF)

$(PS5ELF): $(SRCS) $(UI_H) Makefile
	$(CC) $(CFLAGS) -o $@ $(SRCS)

clean:
	rm -f $(HOSTBIN) $(PS5ELF) $(UI_H)

test: $(PS5ELF)
	$(PS5_DEPLOY) -h $(PS5_HOST) -p $(PS5_PORT) $^
endif
