# ReflexOS — QNX SDP 8.0 Microkernel Runtime-Assurance Shield for Surgical AI
# Cross-compiles all 5 QNX microkernel processes using qcc (x86_64 QEMU or aarch64le RPi5)

QCC          ?= qcc
ARCH         ?= x86_64

ifeq ($(ARCH),aarch64)
  QCC_TARGET := gcc_ntoaarch64le
else
  QCC_TARGET := gcc_ntox86_64
endif

CFLAGS       := -V$(QCC_TARGET) -O2 -Wall -Wextra -std=gnu11 -Iinclude -D_QNX_SOURCE
BUILD_DIR    := build/$(ARCH)

BINS := \
	$(BUILD_DIR)/reflex-safety-core \
	$(BUILD_DIR)/dev-surgical-sensor \
	$(BUILD_DIR)/ai-surgical-planner \
	$(BUILD_DIR)/cpu-storm-hog \
	$(BUILD_DIR)/telemetry-bridge

.PHONY: all clean dirs info

all: dirs $(BINS)
	@echo "================================================================"
	@echo " Built 5 QNX SDP 8.0 binaries for target $(QCC_TARGET) in $(BUILD_DIR)/"
	@ls -lh $(BINS)
	@echo "================================================================"

dirs:
	@mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/reflex-safety-core: target/reflex_safety_core.c include/reflex_protocol.h
	$(QCC) $(CFLAGS) $< -lm -o $@

$(BUILD_DIR)/dev-surgical-sensor: target/dev_surgical_sensor.c include/reflex_protocol.h
	$(QCC) $(CFLAGS) $< -lm -o $@

$(BUILD_DIR)/ai-surgical-planner: target/ai_surgical_planner.c include/reflex_protocol.h
	$(QCC) $(CFLAGS) $< -lm -o $@

$(BUILD_DIR)/cpu-storm-hog: target/cpu_storm_hog.c include/reflex_protocol.h
	$(QCC) $(CFLAGS) $< -lm -o $@

$(BUILD_DIR)/telemetry-bridge: target/telemetry_bridge.c include/reflex_protocol.h
	$(QCC) $(CFLAGS) $< -lsocket -o $@

info:
	@echo "QNX_HOST   = $(QNX_HOST)"
	@echo "QNX_TARGET = $(QNX_TARGET)"
	@echo "QCC_TARGET = $(QCC_TARGET)"

clean:
	rm -rf build
