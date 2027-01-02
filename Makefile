APP_NAME := Lumen
VERSION ?= 1.0.0
UNAME_S := $(shell uname -s)

ifeq ($(UNAME_S),Darwin)

ARCHS ?= arm64 x86_64
MACOS_MIN ?= 12.0

BUILD_DIR := .build
APP_DIR := build/$(APP_NAME).app
SRC := Sources/Lumen/main.swift
PLIST := Resources/Info.plist
ICON := Resources/AppIcon.icns

SWIFTC ?= swiftc
SWIFT_FLAGS := -O
FRAMEWORKS := -framework AppKit -framework CoreGraphics -framework CoreLocation -framework Carbon -framework UserNotifications

.PHONY: all build icon test run package install clean

all: build

$(BUILD_DIR)/$(APP_NAME)-%: $(SRC)
	@mkdir -p $(BUILD_DIR)
	$(SWIFTC) $(SWIFT_FLAGS) -target $*-apple-macos$(MACOS_MIN) $(FRAMEWORKS) -o $@ $<

$(BUILD_DIR)/$(APP_NAME): $(foreach arch,$(ARCHS),$(BUILD_DIR)/$(APP_NAME)-$(arch))
	lipo -create $^ -output $@

$(APP_DIR)/Contents/MacOS/$(APP_NAME): $(BUILD_DIR)/$(APP_NAME) $(PLIST) $(ICON)
	@mkdir -p $(APP_DIR)/Contents/MacOS $(APP_DIR)/Contents/Resources
	cp $(BUILD_DIR)/$(APP_NAME) $@
	cp $(PLIST) $(APP_DIR)/Contents/Info.plist
	cp $(ICON) $(APP_DIR)/Contents/Resources/AppIcon.icns
	codesign --force --deep --sign - $(APP_DIR)

icon:
	swift scripts/make_icon.swift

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
	@rm -rf /Applications/$(APP_NAME).app
	ditto $(APP_DIR) /Applications/$(APP_NAME).app

clean:
	rm -rf $(BUILD_DIR) build dist

else

# Linux / BSD-style Unix build using Qt 6 and CMake.
PREFIX ?= /usr/local
BUILD_DIR ?= .build/linux
CMAKE_BUILD_TYPE ?= Release
CMAKE ?= cmake
NPROC ?= $(shell nproc 2>/dev/null || echo 2)
LUMEN_BIN := $(BUILD_DIR)/$(APP_NAME)
PACKAGE_STAGE := build/linux/package
PACKAGE_BUILD_DIR := build/linux/portable-build
PACKAGE_CMAKE_FLAGS ?= -DLUMEN_USE_LAYERSHELLQT=OFF
PACKAGE_ARCH := $(shell uname -m)

.PHONY: all build test run package install clean

all: build

build:
	$(CMAKE) -S . -B $(BUILD_DIR) -DCMAKE_BUILD_TYPE=$(CMAKE_BUILD_TYPE) -DLUMEN_VERSION=$(VERSION)
	$(CMAKE) --build $(BUILD_DIR) -j$(NPROC)

test: build
	$(LUMEN_BIN) --self-test

run: build
	$(LUMEN_BIN)

package:
	@rm -rf $(PACKAGE_STAGE) $(PACKAGE_BUILD_DIR)
	$(CMAKE) -S . -B $(PACKAGE_BUILD_DIR) -DCMAKE_BUILD_TYPE=Release -DLUMEN_VERSION=$(VERSION) $(PACKAGE_CMAKE_FLAGS)
	$(CMAKE) --build $(PACKAGE_BUILD_DIR) -j$(NPROC)
	$(CMAKE) --install $(PACKAGE_BUILD_DIR) --prefix $(abspath $(PACKAGE_STAGE))/usr/local --strip
	@mkdir -p dist
	tar --owner=0 --group=0 --numeric-owner -C $(PACKAGE_STAGE) \
		-czf dist/$(APP_NAME)-$(VERSION)-linux-$(PACKAGE_ARCH).tar.gz usr
	@echo "Created dist/$(APP_NAME)-$(VERSION)-linux-$(PACKAGE_ARCH).tar.gz"

install: build
	$(CMAKE) --install $(BUILD_DIR) --prefix $(PREFIX) --strip
	@echo "Installed to $(PREFIX) (set PREFIX=$$HOME/.local for a per-user install)"

clean:
	rm -rf $(BUILD_DIR) build dist

endif
