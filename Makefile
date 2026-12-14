PS5_PAYLOAD_SDK ?= /opt/ps5-payload-sdk
PS5_HOST        ?= ps5
PS5_PORT        ?= 9021

include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk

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
	src/console_io.cpp \
	src/selftest.cpp \
	src/ftp_server.cpp \
	src/net_server.cpp

OBJS := $(patsubst src/%.cpp,$(OBJ_DIR)/%.o,$(SRCS))

CXXFLAGS := -std=c++17 -Os -ffunction-sections -fdata-sections \
            -fno-exceptions -fno-rtti -Wall -Wextra -Wno-unused-parameter \
            -Isrc -DPS5_MOD_ENV_VERSION=\"1.2.0\"
LDFLAGS  := -Wl,--gc-sections -lpthread -lScePad -lSceUserService -ldl

.PHONY: all clean deploy info

all: $(TARGET)

$(TARGET_DIR) $(OBJ_DIR):
	@mkdir -p $@

$(OBJ_DIR)/%.o: src/%.cpp src/common.hpp src/webui.hpp | $(OBJ_DIR)
	$(CXX) $(CXXFLAGS) -c -o $@ $<

$(TARGET_DBG): $(OBJS) | $(TARGET_DIR)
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
