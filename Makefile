PROJECT := MacMonitorVolume
BUILD := build
DRIVER_BUNDLE := $(BUILD)/$(PROJECT).driver
DRIVER_BINARY := $(DRIVER_BUNDLE)/Contents/MacOS/$(PROJECT)
AGENT_BINARY := $(BUILD)/$(PROJECT)Agent
SDKROOT := $(shell xcrun --sdk macosx --show-sdk-path)
CFLAGS := -std=c17 -O2 -Wall -Wextra -Wpedantic -mmacosx-version-min=13.0 -isysroot $(SDKROOT)
DRIVER_CFLAGS := $(CFLAGS) -Wno-gnu-folding-constant -Wno-variadic-macro-arguments-omitted

.PHONY: all clean validate probe probe-write

all: $(DRIVER_BINARY) $(AGENT_BINARY) validate

$(DRIVER_BINARY): Driver/MacMonitorVolume.c Driver/Info.plist Shared/AudioBridge.h
	mkdir -p "$(DRIVER_BUNDLE)/Contents/MacOS"
	cp Driver/Info.plist "$(DRIVER_BUNDLE)/Contents/Info.plist"
	clang $(DRIVER_CFLAGS) -bundle -fPIC \
		-framework CoreAudio -framework CoreFoundation \
		-o "$@" Driver/MacMonitorVolume.c
	codesign --force --sign - --timestamp=none "$(DRIVER_BUNDLE)"

$(AGENT_BINARY): Agent/main.c Shared/AudioBridge.h
	mkdir -p "$(BUILD)"
	clang $(CFLAGS) -fblocks \
		-F/System/Library/PrivateFrameworks \
		-framework AudioToolbox -framework CoreAudio -framework CoreFoundation \
		-framework IOKit -framework CoreDisplay \
		-o "$@" Agent/main.c
	codesign --force --sign - --timestamp=none "$@"

validate:
	plutil -lint Driver/Info.plist Agent/org.macmonitorvolume.agent.plist
	zsh -n scripts/setup.sh scripts/install.sh scripts/uninstall.sh
	codesign --verify --strict "$(DRIVER_BUNDLE)"
	codesign --verify --strict "$(AGENT_BINARY)"

probe: $(AGENT_BINARY)
	"$(AGENT_BINARY)" --probe-ddc

probe-write: $(AGENT_BINARY)
	"$(AGENT_BINARY)" --probe-ddc-write

clean:
	mkdir -p "$(BUILD)"
	find "$(BUILD)" -mindepth 1 -delete
