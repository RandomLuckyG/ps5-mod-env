# Builds libps5mod.a and the example/probe plugins with the PS5 payload SDK (cross toolchain).
#   export PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk
#   make -C sdk            # library
#   make -C sdk examples   # hello.sprx, probe.sprx
# Host unit tests for the pure part (no SDK needed): python tests/run_all.py
PS5_PAYLOAD_SDK ?= /opt/ps5-payload-sdk
include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk

OUT    := build
CFLAGS := -std=c11 -Os -ffreestanding -fno-builtin -fno-stack-protector -fPIC -Wall -Wextra -Iinclude -Isrc
PLUGIN_LDFLAGS := -shared -nostdlib

.PHONY: all examples clean
all: $(OUT)/libps5mod.a

$(OUT)/ps5mod.o: src/ps5mod.c include/ps5mod.h src/ps5mod_core.h
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -c -o $@ $<

$(OUT)/libps5mod.a: $(OUT)/ps5mod.o
	$(AR) rcs $@ $^

examples: $(OUT)/hello.sprx $(OUT)/probe.sprx

$(OUT)/hello.sprx: examples/hello/hello.c $(OUT)/libps5mod.a
	$(CC) $(CFLAGS) $(PLUGIN_LDFLAGS) -o $@ $< $(OUT)/libps5mod.a -lkernel
	$(STRIP) --strip-all $@

$(OUT)/probe.sprx: experiments/probe/probe.c $(OUT)/libps5mod.a
	$(CC) $(CFLAGS) $(PLUGIN_LDFLAGS) -o $@ $< $(OUT)/libps5mod.a -lkernel
	$(STRIP) --strip-all $@

clean:
	rm -rf $(OUT)
