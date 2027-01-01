PS5_PAYLOAD_SDK ?= /opt/ps5-payload-sdk
PS5_HOST        ?= ps5
PS5_PORT        ?= 9021

include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk

.DEFAULT_GOAL := all
TARGET_DIR := dist
TARGET     := $(TARGET_DIR)/ps5_mod_env.elf
TARGET_DBG := $(TARGET_DIR)/ps5_mod_env.debug.elf
OBJ_DIR    := build/obj

SRCS := \
	src/main.cpp \
	src/safety.cpp \
	src/log_hub.cpp \
	src/mem_engine.cpp \
	src/injector.cpp \
	src/vfs_save.cpp \
	src/vfs_apply.cpp \
	src/plugin_service.cpp \
	src/firmware_check.cpp \
	src/console_io.cpp \
	src/crash_logs.cpp \
	src/pad_macro.cpp \
	src/selftest.cpp \
	src/ftp_server.cpp \
	src/net_server.cpp \
	src/handlers/util.cpp \
	src/handlers/ai.cpp \
	src/handlers/fs.cpp \
	src/handlers/logs.cpp \
	src/handlers/proc.cpp \
	src/handlers/mem.cpp \
	src/handlers/scan.cpp \
	src/handlers/hooks.cpp \
	src/handlers/debug.cpp \
	src/handlers/watch.cpp \
	src/handlers/observe.cpp \
	src/handlers/macro.cpp \
	src/handlers/exec.cpp \
	src/handlers/sprx.cpp \
	src/handlers/patch.cpp \
	src/handlers/vfs_save.cpp \
	src/handlers/console.cpp \
	src/handlers/mods.cpp \
	src/handlers/selftest.cpp

OBJS := $(patsubst src/%.cpp,$(OBJ_DIR)/%.o,$(SRCS))

CXXFLAGS := -std=c++17 -Os -ffunction-sections -fdata-sections \
            -fno-exceptions -fno-rtti -Wall -Wextra -Wno-unused-parameter \
            -Isrc -DPS5_MOD_ENV_VERSION=\"1.3.3\" $(EXTRA_DEFS)
LDFLAGS  := -Wl,--gc-sections -lpthread -lScePad -lSceUserService -ldl

.PHONY: all clean deploy info tester check-sdk

# An SDK without the offsets of the newest firmwares builds fine and then fails on those consoles. ALLOW_OLD_SDK=1 skips this.
check-sdk:
ifneq ($(ALLOW_OLD_SDK),1)
	@LC_ALL=C grep -qaP '\x00\x00\x42\x14' "$(PS5_PAYLOAD_SDK)/target/lib/crt1.o" || \
	  { echo "error: $(PS5_PAYLOAD_SDK) has no offsets for firmware 14.42. Use a newer ps5-payload-sdk, or ALLOW_OLD_SDK=1 for a build of your own."; exit 1; }
endif

# Tester build: opt-in features default to ON; separate object directory and output file (dist/ps5_mod_env_tester.elf).
tester:
	$(MAKE) TARGET=$(TARGET_DIR)/ps5_mod_env_tester.elf TARGET_DBG=$(TARGET_DIR)/ps5_mod_env_tester.debug.elf OBJ_DIR=build/obj-tester EXTRA_DEFS=-DPS5_MOD_ENV_TESTER=1 all

all: $(TARGET)

$(TARGET_DIR) $(OBJ_DIR):
	@mkdir -p $@

$(OBJ_DIR)/%.o: src/%.cpp $(wildcard src/*.hpp) $(wildcard src/handlers/*.hpp) $(wildcard src/*.inc) | $(OBJ_DIR) check-sdk
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c -o $@ $<

$(TARGET_DBG): $(OBJS) | $(TARGET_DIR) check-sdk
	$(CXX) $(CXXFLAGS) -o $@ $(OBJS) $(LDFLAGS)

$(TARGET): $(TARGET_DBG)
	cp $< $@
	$(STRIP) --strip-all $@
	@ls -lh $@

clean:
	rm -rf build $(TARGET_DIR)

deploy: $(TARGET)
	$(PS5_DEPLOY) -h $(PS5_HOST) -p $(PS5_PORT) $(TARGET)

info:
	@echo "SDK: $(PS5_PAYLOAD_SDK)"
	@echo "CXX: $(CXX)"
	@echo "TARGET: $(TARGET)"
