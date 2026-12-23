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

.PHONY: all examples experiments clean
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

experiments: $(OUT)/crashlog.sprx $(OUT)/crashlog_selftest.sprx $(OUT)/crashlog_thread_selftest.sprx $(OUT)/crashlog_xo_selftest.sprx $(OUT)/dmread.sprx $(OUT)/hooktest.sprx

$(OUT)/crashlog.sprx: experiments/crashlog/crashlog.c $(OUT)/libps5mod.a
	$(CC) $(CFLAGS) $(PLUGIN_LDFLAGS) -o $@ $< $(OUT)/libps5mod.a -lkernel
	$(STRIP) --strip-all $@

# Executes ud2 from module_start on purpose: the game dies on load. Console experiment only.
$(OUT)/crashlog_selftest.sprx: experiments/crashlog/crashlog.c $(OUT)/libps5mod.a
	$(CC) $(CFLAGS) -DCRASHLOG_SELFTEST $(PLUGIN_LDFLAGS) -o $@ $< $(OUT)/libps5mod.a -lkernel
	$(STRIP) --strip-all $@

# A new game thread executes ud2: the game dies from its own thread (console experiment only).
$(OUT)/crashlog_thread_selftest.sprx: experiments/crashlog/crashlog.c $(OUT)/libps5mod.a
	$(CC) $(CFLAGS) -DCRASHLOG_SELFTEST_THREAD $(PLUGIN_LDFLAGS) -o $@ $< $(OUT)/libps5mod.a -lkernel
	$(STRIP) --strip-all $@

# A game thread reads libkernel's execute-only code: SYSTEM_XO_VIOLATION (console experiment only).
$(OUT)/crashlog_xo_selftest.sprx: experiments/crashlog/crashlog.c $(OUT)/libps5mod.a
	$(CC) $(CFLAGS) -DCRASHLOG_SELFTEST_XO $(PLUGIN_LDFLAGS) -o $@ $< $(OUT)/libps5mod.a -lkernel
	$(STRIP) --strip-all $@

# Reads <= 4096 bytes of the game'"'"'s own memory from inside the game (direct-memory pages the kernel copy refuses).
$(OUT)/dmread.sprx: experiments/dmread/dmread.c $(OUT)/libps5mod.a
	$(CC) $(CFLAGS) $(PLUGIN_LDFLAGS) -o $@ $< $(OUT)/libps5mod.a -lkernel
	$(STRIP) --strip-all $@

# Console experiment for daemon-mediated plugin hooks: runs install/remove commands from a file, in its own thread.
$(OUT)/hooktest.sprx: experiments/hooktest/hooktest.c $(OUT)/libps5mod.a
	$(CC) $(CFLAGS) $(PLUGIN_LDFLAGS) -o $@ $< $(OUT)/libps5mod.a -lkernel
	$(STRIP) --strip-all $@

clean:
	rm -rf $(OUT)
