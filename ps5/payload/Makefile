# Gsync PS5 payload（骨架）
#
# 依赖 ps5-payload-sdk：
#   export PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk
#   make
#
# 参考 samples/hello_world/Makefile。

PS5_HOST ?= ps5
PS5_PORT ?= 9021

ifdef PS5_PAYLOAD_SDK
    include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk
else
    $(error PS5_PAYLOAD_SDK is undefined)
endif

ELF := gsync-ps5.elf

CFLAGS := -Wall -Werror -O2 -g

all: $(ELF)

$(ELF): main.c
	$(CC) $(CFLAGS) -o $@ $^

clean:
	rm -f $(ELF)

test: $(ELF)
	$(PS5_DEPLOY) -h $(PS5_HOST) -p $(PS5_PORT) $^

.PHONY: all clean test
