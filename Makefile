# Convenience wrapper around CMake.
#
#   make toolchain  install the pinned PS5 payload SDK and LLVM into ~/.ps5-payload-sdk,
#                   shared by every project (skips what is already there)
#   make ps5        build build-ps5/disk-space-analyzer.elf
#   make package    dist/disk-space-analyzer.elf
#   make deploy     put it on the console through Payload Manager, unless the console
#                   already runs this build: make deploy PS5_HOST=192.168.1.50
#                   LEASE=<PhantomTester lease id> (see scripts/deploy.py)
#   make send       run it (not installed) and show its output: make send PS5_HOST=192.168.1.50
#                   LEASE=<PhantomTester lease id> (checked like make deploy; sent through
#                   PhantomTester's elf_run while it runs)
#   make build-id   the id of the build this tree makes (/api/info "build" on the console)
#   make version    the version this tree builds (RELEASE=1: the release version)
#   make desktop    build the same server for macOS/Linux (development; on Ubuntu
#                   it installs libcurl and zlib first: make desktop-deps)
#   make run        run it locally: http://localhost:8833/
#   make test       check the Clean Up rules on a fake console (tests/cleanup_test.py),
#                   the version (tests/version_test.py), the install and launch IDs
#                   (tests/app_identity_test.cpp), the styles against the oldest supported
#                   PS5 browser (tests/css_compat_test.mjs) and the web UI in Chrome
#                   (tests/web_test.mjs; needs Node.js and Google Chrome)
#   make clean
#
# RELEASE=1 builds a release (version X.Y.Z): only the Release workflow passes it.
# Every other build is a development build: X.Y.Z-dev+<build id> on CI (CI set),
# X.Y.Z-local+<build id> on a developer's machine.

# The PS5 payload SDK and LLVM, pinned in ps5-payload-dev-toolchain.properties and
# installed once per machine, for every project, into ~/.ps5-payload-sdk by
# ps5toolchainw (https://github.com/igorwojda/ps5-payload-dev-toolchain). Sets
# PS5_PAYLOAD_SDK and what the SDK needs; downloads them the first time. A
# PS5_PAYLOAD_SDK or LLVM_CONFIG set in the environment wins.
include $(shell ./ps5toolchainw makefile)

PS5_HOST ?= ps5
RELEASE ?=
APP_RELEASE := -DAPP_RELEASE=$(if $(RELEASE),ON,OFF)
BUILD_ID_ARGS := $(if $(RELEASE),--release)

ELF := build-ps5/disk-space-analyzer.elf
DEBUG_ELF := build-ps5/disk-space-analyzer.debug.elf

.PHONY: toolchain ps5 package deploy send build-id version desktop-deps desktop run test test-cleanup test-version test-identity test-web clean

# Installs the pinned SDK and LLVM unless they are there already.
toolchain:
	./ps5toolchainw install

ps5:
	$(PS5_PAYLOAD_SDK)/bin/prospero-cmake -S . -B build-ps5 -DCMAKE_BUILD_TYPE=Release -DCMAKE_VERBOSE_MAKEFILE=OFF $(APP_RELEASE)
	cmake --build build-ps5 -j
	@# Kept unstripped: maps a crash pc from the log to a function (README, Reporting a crash).
	cp $(ELF) $(DEBUG_ELF)
	$(PS5_PAYLOAD_SDK)/bin/prospero-strip $(ELF)

package: ps5
	mkdir -p dist
	cp $(ELF) dist/disk-space-analyzer.elf
	@echo "dist/disk-space-analyzer.elf ready"

# Skips the upload when the console already runs this build. The console is shared:
# LEASE is your PhantomTester lease id (console_lock); while PhantomTester runs, a
# deploy without it is refused. FORCE=1 uploads anyway (only when the user asks).
deploy: ps5
	python3 -I scripts/deploy.py $(PS5_HOST) $(ELF) "$$(python3 -I scripts/build_id.py)" \
	  "$$(python3 -I scripts/build_id.py --version --release)"

# Checks the lease like make deploy, then always runs the ELF (not installed) and shows its
# first output: through PhantomTester's elf_run under the lease, or straight to the ELF
# loader when PhantomTester is not running.
send: ps5
	python3 -I scripts/deploy.py --send $(PS5_HOST) $(ELF)

build-id:
	@python3 -I scripts/build_id.py

version:
	@python3 -I scripts/build_id.py --version $(BUILD_ID_ARGS)

# Ubuntu: libcurl and zlib from apt, their .deb files kept in .toolchain so CI
# can cache them. macOS has both.
desktop-deps:
ifneq ($(shell uname -s),Darwin)
	scripts/install-desktop-deps.sh $(CURDIR)/.toolchain/desktop-debs
endif

desktop: desktop-deps
	cmake -S . -B build-desktop -DCMAKE_BUILD_TYPE=RelWithDebInfo $(APP_RELEASE)
	cmake --build build-desktop -j

# Serves the UI from web/ so edits show up on reload.
run: desktop
	./build-desktop/disk-space-analyzer --web web

# The test files share nothing (each has its own temp dir and port), so they run at once.
test: desktop
	$(MAKE) -j4 test-cleanup test-version test-identity test-web

test-cleanup:
	python3 tests/cleanup_test.py build-desktop/disk-space-analyzer

test-version:
	python3 tests/version_test.py build-desktop/disk-space-analyzer

test-identity:
	build-desktop/app_identity_test

test-web:
	node tests/css_compat_test.mjs
	cd tests && npm ci --no-audit --no-fund --silent
	node tests/web_test.mjs build-desktop/disk-space-analyzer

clean:
	rm -rf build-ps5 build-desktop dist
