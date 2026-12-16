all: build
ifeq ($(OS),Windows_NT)
PYTHON ?= python
else
PYTHON ?= python3
endif
TARGET := ble_keyboard
TARGET_MCU ?= CH592
ifeq ($(filter CH570 CH572 CH592,$(TARGET_MCU)),)
$(error Specify TARGET_MCU=CH570, CH572 or CH592)
endif
CH32FUN := ../../ch32fun
CACHE := runs/p256
ADDITIONAL_C_FILES := $(CACHE)/p256-m.c
EXTRA_CFLAGS += -I$(CACHE) -Werror=implicit-function-declaration
ifeq ($(TARGET_MCU),CH570)
TARGET_MCU_PACKAGE := CH570D
EXTRA_CFLAGS += -DFUNCONF_ISLER_CH570_BLE=1
endif
ifeq ($(RF20_CALIBRATION),1)
EXTRA_CFLAGS += -DISLER_RF20_CALIBRATION
endif
ifeq ($(DEVICE_TEST),1)
EXTRA_CFLAGS += -DDEVICE_TEST=1
endif
ifeq ($(TARGET),wake_probe)
# The standalone timer check needs the port helpers but neither P-256 nor radio traffic.
ADDITIONAL_C_FILES :=
EXTRA_CFLAGS += -Wno-unused-function
endif
include $(CH32FUN)/ch32fun.mk

# Switching DEVICE_TEST can relink within one timestamp tick. Always convert
# the new ELF, even when the previous binary has the same modification time.
.PHONY: $(TARGET).bin deps test discover key-window
key-window: runs/key-window
runs/key-window: key_window.swift
	mkdir -p runs
	swiftc -module-cache-path runs/swift-cache key_window.swift -o $@
discover:
	mkdir -p runs
	swiftc -module-cache-path runs/swift-cache discover.swift -o runs/discover -Xlinker -sectcreate -Xlinker __TEXT -Xlinker __info_plist -Xlinker discover.plist
deps:
	$(PYTHON) -B prepare.py
$(CACHE)/p256-m.c: deps
$(TARGET).elf: deps
test: deps
	$(PYTHON) -B test_filter.py
	cc -std=c11 -Wall -Wextra -Werror -O2 test_window.c -o runs/test_window
	runs/test_window
	cc -std=c11 -Wall -Wextra -Werror -O2 -I../../extralibs test_channels.c -o runs/test_channels
	runs/test_channels
	cc -std=c11 -Wall -Wextra -Werror -O2 -DBOND_STORE_BASE=0x6e000 -DBOND_REFUSE_DAMAGED test_keyboard.c -o runs/open_store_test
	runs/open_store_test
	cc -std=c11 -Wall -Wextra -Werror -O2 -DBOND_STORE_BASE=0x3a000 -DBOND_REFUSE_DAMAGED test_keyboard.c -o runs/572_store_test
	runs/572_store_test
	cc -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -I$(CACHE) -I../../extralibs test.c $(CACHE)/p256-m.c -o runs/open_test
	runs/open_test
	$(PYTHON) -B -m unittest test_hid_check
