# Convenience wrapper around CMake.
#
#   make toolchain  install LLVM and download the PS5 SDK + SDL2 libs into .toolchain
#                   (skips what is already there)
#   make ps5        build build-ps5/disk-space-analyzer.elf
#   make package    dist/disk-space-analyzer.elf
#   make send       send it to elfldr: make send PS5_HOST=192.168.1.50
#   make desktop    build the same server for macOS/Linux (development; on Ubuntu
#                   it installs libcurl and zlib first: make desktop-deps)
#   make run        run it locally: http://localhost:8833/
#   make test       check the Clean Up rules on a fake console (tests/cleanup_test.py)
#   make clean

# Tool versions, pinned so a new release can't break the build. Local builds and
# CI both use these. To upgrade, change one and run `make toolchain package`.
PS5_PAYLOAD_SDK_VERSION ?= v0.41.1
LLVM_VERSION ?= 23
PS5_PAYLOAD_SDK_URL := https://github.com/ps5-payload-dev/pacbrew-repo/releases/download/$(PS5_PAYLOAD_SDK_VERSION)/ps5-payload-dev.tar.gz
# Prefer the project-local toolchain, then a system-wide install.
ifneq ($(wildcard .toolchain/opt/ps5-payload-sdk),)
  PS5_PAYLOAD_SDK ?= $(CURDIR)/.toolchain/opt/ps5-payload-sdk
else
  PS5_PAYLOAD_SDK ?= /opt/ps5-payload-sdk
endif
PS5_HOST ?= ps5
PS5_PORT ?= 9021

ifeq ($(shell uname -s),Darwin)
  # Homebrew LLVM (with the separate lld keg) works with the SDK.
  LLVM_CONFIG ?= $(shell brew --prefix llvm@$(LLVM_VERSION) 2>/dev/null)/bin/llvm-config
else
  # apt.llvm.org packages, unpacked (not installed) by `make toolchain`.
  LLVM_DIR := $(CURDIR)/.toolchain/llvm-$(LLVM_VERSION)
  ifneq ($(wildcard $(LLVM_DIR)/usr/lib/llvm-$(LLVM_VERSION)/bin/llvm-config),)
    LLVM_CONFIG ?= $(LLVM_DIR)/usr/lib/llvm-$(LLVM_VERSION)/bin/llvm-config
    # libLLVM and libclang-cpp sit in usr/lib/<arch>-linux-gnu, where the
    # loader only looks when told to.
    export LD_LIBRARY_PATH := $(firstword $(wildcard $(LLVM_DIR)/usr/lib/*-linux-gnu))$(if $(LD_LIBRARY_PATH),:$(LD_LIBRARY_PATH))
  endif
endif
export LLVM_CONFIG

ELF := build-ps5/disk-space-analyzer.elf

.PHONY: toolchain toolchain-versions llvm sdk ps5 package send desktop-deps desktop run test clean

toolchain: llvm sdk

# The pinned versions in one line. CI names its toolchain cache after it, so a
# version change saves a new cache.
toolchain-versions:
	@echo "llvm$(LLVM_VERSION)-sdk$(PS5_PAYLOAD_SDK_VERSION)"

llvm:
	scripts/install-llvm.sh $(LLVM_VERSION) $(CURDIR)/.toolchain/llvm-$(LLVM_VERSION)

# .toolchain/ps5-payload-sdk.version records the installed release, so a
# restored or existing .toolchain is only replaced when the version changes.
sdk:
	@if [ "$$(cat .toolchain/ps5-payload-sdk.version 2>/dev/null)" = "$(PS5_PAYLOAD_SDK_VERSION)" ]; then \
	  echo "PS5 payload SDK $(PS5_PAYLOAD_SDK_VERSION) already in .toolchain"; \
	else \
	  set -e; rm -rf .toolchain/opt; mkdir -p .toolchain; \
	  echo "Downloading PS5 payload SDK $(PS5_PAYLOAD_SDK_VERSION)"; \
	  curl -fL $(PS5_PAYLOAD_SDK_URL) | tar xz -C .toolchain; \
	  echo "$(PS5_PAYLOAD_SDK_VERSION)" > .toolchain/ps5-payload-sdk.version; \
	  echo "SDK installed in .toolchain/opt/ps5-payload-sdk"; \
	fi

ps5:
	$(PS5_PAYLOAD_SDK)/bin/prospero-cmake -S . -B build-ps5 -DCMAKE_BUILD_TYPE=Release -DCMAKE_VERBOSE_MAKEFILE=OFF
	cmake --build build-ps5 -j
	$(PS5_PAYLOAD_SDK)/bin/prospero-strip $(ELF)

package: ps5
	mkdir -p dist
	cp $(ELF) dist/disk-space-analyzer.elf
	@echo "dist/disk-space-analyzer.elf ready"

send: ps5
	socat -t 99999999 - TCP:$(PS5_HOST):$(PS5_PORT) < $(ELF)

# Ubuntu: libcurl and zlib from apt, their .deb files kept in .toolchain so CI
# can cache them. macOS has both.
desktop-deps:
ifneq ($(shell uname -s),Darwin)
	scripts/install-desktop-deps.sh $(CURDIR)/.toolchain/desktop-debs
endif

desktop: desktop-deps
	cmake -S . -B build-desktop -DCMAKE_BUILD_TYPE=RelWithDebInfo
	cmake --build build-desktop -j

# Serves the UI from web/ so edits show up on reload.
run: desktop
	./build-desktop/disk-space-analyzer --web web

test: desktop
	python3 tests/cleanup_test.py build-desktop/disk-space-analyzer

clean:
	rm -rf build-ps5 build-desktop dist
