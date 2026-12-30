APP_NAME := Lumen
VERSION ?= 1.0.0
ARCH := $(shell uname -m)
MACOS_MIN ?= 12.0
TARGET := $(ARCH)-apple-macos$(MACOS_MIN)

BUILD_DIR := .build
APP_DIR := build/$(APP_NAME).app
SRC := Sources/$(APP_NAME)/main.swift
PLIST := Resources/Info.plist

SWIFTC ?= swiftc
SWIFT_FLAGS := -O -target $(TARGET)
FRAMEWORKS := -framework AppKit -framework CoreGraphics -framework CoreLocation -framework Carbon -framework UserNotifications

.PHONY: all build test run package install clean

all: build

$(BUILD_DIR)/$(APP_NAME): $(SRC)
	@mkdir -p $(BUILD_DIR)
	$(SWIFTC) $(SWIFT_FLAGS) $(FRAMEWORKS) -o $@ $<

$(APP_DIR)/Contents/MacOS/$(APP_NAME): $(BUILD_DIR)/$(APP_NAME) $(PLIST)
	@mkdir -p $(APP_DIR)/Contents/MacOS $(APP_DIR)/Contents/Resources
	cp $(BUILD_DIR)/$(APP_NAME) $@
	cp $(PLIST) $(APP_DIR)/Contents/Info.plist
	codesign --force --sign - $(APP_DIR)

build: $(APP_DIR)/Contents/MacOS/$(APP_NAME)

# Pure math/preset checks + live display gamma round-trip + popover UI render.
# The display portion self-skips when no capturable display is available (CI).
test: $(BUILD_DIR)/$(APP_NAME)
	$(BUILD_DIR)/$(APP_NAME) --self-test

run: build
	open $(APP_DIR)

package: build
	@mkdir -p dist
	ditto -c -k --keepParent $(APP_DIR) dist/$(APP_NAME)-$(VERSION).zip

install: build
	@mkdir -p /Applications
	@rm -rf /Applications/$(APP_NAME).app
	cp -R $(APP_DIR) /Applications/$(APP_NAME).app

clean:
	rm -rf $(BUILD_DIR) build dist
