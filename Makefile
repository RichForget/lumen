APP_NAME := Lumen
VERSION ?= 1.0.0
ARCHS ?= arm64 x86_64
MACOS_MIN ?= 12.0

BUILD_DIR := .build
APP_DIR := build/$(APP_NAME).app
SRC := Sources/$(APP_NAME)/main.swift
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
