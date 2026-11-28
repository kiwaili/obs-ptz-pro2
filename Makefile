# Build the OBS plugin and the ptzctl helper.
# The first build downloads OBS 33 headers and the Qt headers that match OBS.

CXX ?= clang++
# Match the OBS install. A universal OBS gets a universal plugin; an arm64-only OBS gets arm64.
OBS_ARCHS := $(shell lipo -archs "$(OBS_FW)/libobs.framework/libobs" 2>/dev/null)
ifeq ($(OBS_ARCHS),)
OBS_ARCHS := arm64
endif
ARCH := $(foreach arch,$(OBS_ARCHS),-arch $(arch))
MIN_OS ?= -mmacosx-version-min=13.0
OBS_APP ?= /Applications/OBS.app
OBS_FW := $(OBS_APP)/Contents/Frameworks
OBS_SRC := deps/obs-studio
QT_FW := deps/qt/lib
PREBUILT := deps/prebuilt
PLUGIN := build/obs-ptz-pro2.plugin
BINARY := $(PLUGIN)/Contents/MacOS/obs-ptz-pro2
INSTALL_DIR := $(HOME)/Library/Application Support/obs-studio/plugins

QT_URL := https://github.com/obsproject/obs-deps/releases/download/2026-10-23/macos-deps-qt6-2026-10-23-universal.tar.xz
QT_SHA := b216560cea8497207f9fc350c713716fb84aec6b973bb0ff8ac6add7734abad5

CXXFLAGS := -std=c++17 -O2 -Wall -Wextra -Wno-deprecated-declarations -fvisibility=hidden -fPIC \
	$(MIN_OS) $(ARCH) -DNDEBUG -DQT_NO_DEBUG -DQT_NO_KEYWORDS \
	-Ibuild/generated -Isrc -I$(OBS_SRC)/libobs -I$(OBS_SRC)/frontend/api \
	-I$(PREBUILT)/include -F$(QT_FW)

LDFLAGS := $(MIN_OS) $(ARCH) -bundle -F$(OBS_FW) \
	-framework libobs -framework QtCore -framework QtGui -framework QtWidgets \
	-framework IOKit -framework CoreFoundation -framework AppKit \
	$(OBS_FW)/obs-frontend-api.dylib

.PHONY: all plugin ptzctl install clean deps headers

all: plugin ptzctl

plugin: $(BINARY)

ptzctl: build/ptzctl

$(BINARY): build/obj/camera.o build/obj/ptz-dock.o build/obj/plugin-main.o data/Info.plist data/locale/en-US.ini | deps
	mkdir -p $(PLUGIN)/Contents/MacOS $(PLUGIN)/Contents/Resources/locale
	$(CXX) $(LDFLAGS) -o $(BINARY) build/obj/camera.o build/obj/ptz-dock.o build/obj/plugin-main.o
	cp data/Info.plist $(PLUGIN)/Contents/Info.plist
	cp data/locale/en-US.ini $(PLUGIN)/Contents/Resources/locale/en-US.ini
	codesign --force --sign - $(PLUGIN)

build/obj/%.o: src/%.cpp build/generated/obsconfig.h | deps
	mkdir -p build/obj
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/ptzctl: src/camera.cpp src/ptzctl.cpp src/camera.hpp
	mkdir -p build
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Wno-deprecated-declarations -Isrc \
		-framework IOKit -framework CoreFoundation -o $@ src/camera.cpp src/ptzctl.cpp

build/generated/obsconfig.h:
	mkdir -p build/generated
	printf '%s\n' '#pragma once' '#define OBS_RELEASE_CANDIDATE 0' '#define OBS_BETA 0' > $@

deps: headers $(QT_FW)/QtWidgets.framework/Headers/QPushButton $(PREBUILT)/include/simde/x86/sse2.h

headers: $(OBS_SRC)/libobs/obs-module.h $(OBS_SRC)/frontend/api/obs-frontend-api.h

$(OBS_SRC)/libobs/obs-module.h $(OBS_SRC)/frontend/api/obs-frontend-api.h:
	mkdir -p deps
	git clone --depth 1 --branch 33.0.3 --filter=blob:none --sparse \
		https://github.com/obsproject/obs-studio.git $(OBS_SRC)
	git -C $(OBS_SRC) sparse-checkout set libobs frontend/api

$(QT_FW)/QtWidgets.framework/Headers/QPushButton: deps/qt.stamp

deps/qt.stamp: deps/macos-deps-qt6-2026-10-23-universal.tar.xz
	mkdir -p deps/qt
	tar -xJf deps/macos-deps-qt6-2026-10-23-universal.tar.xz -C deps/qt
	touch $@

PREBUILT_URL := https://github.com/obsproject/obs-deps/releases/download/2026-10-23/macos-deps-2026-10-23-universal.tar.xz
PREBUILT_SHA := 6ded92c5d97f1d1b5effa07be13cc9f539826aa9c65013a15872328e39acffbf

$(PREBUILT)/include/simde/x86/sse2.h: deps/prebuilt.stamp

deps/prebuilt.stamp: deps/macos-deps-2026-10-23-universal.tar.xz
	mkdir -p $(PREBUILT)
	tar -xJf deps/macos-deps-2026-10-23-universal.tar.xz -C $(PREBUILT)
	touch $@

deps/macos-deps-2026-10-23-universal.tar.xz:
	mkdir -p deps
	curl -L --fail --retry 3 -o $@ $(PREBUILT_URL)
	echo "$(PREBUILT_SHA)  $@" | shasum -a 256 -c -

deps/macos-deps-qt6-2026-10-23-universal.tar.xz:
	mkdir -p deps
	curl -L --fail --retry 3 -o $@ $(QT_URL)
	echo "$(QT_SHA)  $@" | shasum -a 256 -c -

install: plugin
	mkdir -p "$(INSTALL_DIR)"
	rm -rf "$(INSTALL_DIR)/obs-ptz-pro2.plugin"
	cp -R $(PLUGIN) "$(INSTALL_DIR)/"

clean:
	rm -rf build
