# Gsync PS5 payload
#
# 在 PS5 上编译（需要 ps5-payload-sdk）：
#   export PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk
#   make                 # 产物 gsync-ps5.elf
#
# 在本机编译联调（macOS / Linux）：
#   make host            # 产物 gsync-ps5-host

PS5_HOST ?= ps5
PS5_PORT ?= 9021

.DEFAULT_GOAL := all

SRCS := src/main.c src/json.c src/config.c src/httpd.c src/api.c
UI := ../../crates/core/assets/ui.html
UI_H := src/ui_html.h
HOSTBIN := gsync-ps5-host
PS5ELF := gsync-ps5.elf

$(UI_H): $(UI) tools/embed.py
	python3 tools/embed.py $(UI) $(UI_H)

ifeq ($(PS5_PAYLOAD_SDK),)
CFLAGS := -std=c11 -Wall -Wextra -Werror -O2

.PHONY: all host clean

all: host

host: $(HOSTBIN)

$(HOSTBIN): $(SRCS) $(UI_H)
	$(CC) $(CFLAGS) -o $@ $(SRCS)

clean:
	rm -f $(HOSTBIN) $(PS5ELF) $(UI_H)
else
include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk

CFLAGS := -Wall -Wextra -Werror -O2 -g -DGSYNC_PS5

.PHONY: all clean test

all: $(PS5ELF)

$(PS5ELF): $(SRCS) $(UI_H)
	$(CC) $(CFLAGS) -o $@ $(SRCS)

clean:
	rm -f $(HOSTBIN) $(PS5ELF) $(UI_H)

test: $(PS5ELF)
	$(PS5_DEPLOY) -h $(PS5_HOST) -p $(PS5_PORT) $^
endif
