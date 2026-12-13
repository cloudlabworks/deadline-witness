# Build with the QNX SDP 8.0 toolchain:
#   source ~/qnx800/qnxsdp-env.sh
#   make                          # x86_64 (QEMU target)
#   make TARGET=gcc_ntoaarch64le  # ARM64 (for example Raspberry Pi 4)

QCC    ?= qcc
TARGET ?= gcc_ntox86_64
CFLAGS ?= -O2 -Wall -Wextra -std=gnu11
BUILD  := build/$(TARGET)

BINS := $(BUILD)/witness $(BUILD)/feed $(BUILD)/hog

all: $(BINS)

$(BUILD)/%: src/%.c
	@mkdir -p $(BUILD)
	$(QCC) -V$(TARGET) $(CFLAGS) -o $@ $<

clean:
	rm -rf build

.PHONY: all clean
