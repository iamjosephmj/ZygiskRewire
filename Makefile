BUILD_DIR := $(CURDIR)/build

# 'debug' stays the default goal; the identity: rule below must not become one.
.DEFAULT_GOAL := debug

include common.mk

OBJ_DIR = $(BUILD_DIR)/obj/$(BUILD_TYPE)
MODULE_OUT = $(BUILD_DIR)/module/$(BUILD_TYPE)
ZIP_DIR = $(BUILD_DIR)/out

ZKSU_VERSION = 1.0

ZIP_NAME = $(MODULE_NAME)-$(VER_NAME)-$(VER_CODE)-$(COMMIT_HASH)-$(BUILD_TYPE).zip
ZIP_FILE = $(ZIP_DIR)/$(ZIP_NAME)

# Payload export (Phase 4): the manager app's assets carry the built binaries.
# The asset names are keyed by bitness (32/64 suffixes, lib/ + lib64/ loader
# subdirs), so exactly one ABI per bitness is exported — the arm pair by
# default; override for an x86-family payload: make app-payload
# PAYLOAD_ABIS="x86_64 x86".
PAYLOAD_ABIS ?= arm64-v8a armeabi-v7a
PAYLOAD_PROPS = $(ROOT_DIR)/app/src/main/assets/payload/identity.props

# Payload wiring applies only to the primary build dir: gate runs (and any
# other BUILD_DIR override) build throwaway identities and must not clobber
# the committed payload assets.
PAYLOAD_GOAL = $(if $(filter $(CURDIR)/build,$(BUILD_DIR)),$(PAYLOAD_PROPS))

# The carrier APK is chained onto `make release` so ONE command always yields
# a PAIRED zip+APK: a separate gradlew run would otherwise leave the APK's
# embedded payload under a previous identity, and the boot stub's id
# verification would (correctly) refuse the mismatched pair.
# It runs as a SERIAL recipe line of `release:` — deliberately NOT a parallel
# goal — because a `carrier-apk` goal in the same $(MAKE) invocation races the
# module build under `make -j` (gradle could embed the OLD identity against a
# NEW zip). A recipe line after the inner $(MAKE) is guaranteed to start only
# after the payload export has completed, serial or parallel. Gate runs and
# any BUILD_DIR override skip it — they must not touch the shared app outputs.
CARRIER_APK = $(if $(filter $(CURDIR)/build,$(BUILD_DIR)),yes,no)

ifeq ($(TERMUX_VERSION),)
	ADB_CMD := adb push $(ZIP_FILE) /data/local/tmp && adb shell 
	INSTALL_PATH := /data/local/tmp/$(ZIP_NAME)
	REBOOT_CMD := adb reboot
else
	INSTALL_PATH := $(ZIP_FILE)
	REBOOT_CMD := su -c reboot
endif

LOADER_DONE = $(OBJ_DIR)/loader/.done
ZYGISKD_DONE = $(OBJ_DIR)/zygiskd/.done
MODULE_DONE = $(BUILD_DIR)/module-$(BUILD_TYPE).done

LOADER_INPUTS = common.mk $(IDENTITY_MK) loader/Makefile \
        $(shell find loader/src -type f | sort)

ZYGISKD_INPUTS = common.mk $(IDENTITY_MK) zygiskd/Makefile \
        $(shell find zygiskd/src -type f | sort)

MODULE_INPUTS = scripts/sign.py \
        $(shell find module/src -type f | sort) \
        $(shell find webroot -type f | sort) \
        $(wildcard module/private_key module/public_key)

.PHONY: debug release build clean                                         \
        identity app-payload                                              \
        installKsu installMagisk installAPatch                            \
        installKsuAndReboot installMagiskAndReboot installAPatchAndReboot \
        analyzer

identity:
	$(ROOT_DIR)/scripts/gen_identity.sh $(BUILD_DIR)

$(BUILD_DIR)/identity.mk: scripts/gen_identity.sh
	$(ROOT_DIR)/scripts/gen_identity.sh $(BUILD_DIR)

debug release build: $(BUILD_DIR)/identity.mk

debug:
	$(ROOT_DIR)/scripts/gen_identity.sh $(BUILD_DIR)
	$(MAKE) BUILD_TYPE=debug BUILD_DIR=$(BUILD_DIR) build

release:
	$(ROOT_DIR)/scripts/gen_identity.sh $(BUILD_DIR)
	$(MAKE) BUILD_TYPE=release BUILD_DIR=$(BUILD_DIR) build $(PAYLOAD_GOAL)
# INFO: Serial tail (see the CARRIER_APK note): gradle must see the FRESH
#         payload, so it may only start after the inner $(MAKE) — and thus the
#         payload export — has fully returned. Gradle failure is tolerated:
#         the module zip stays complete and usable, but the APK is then STALE
#         — print a loud neutral warning instead of failing the build.
	@if [ "$(CARRIER_APK)" = "yes" ]; then \
	  if ./gradlew assembleDebug assembleRelease; then \
	    echo "Paired carrier APK built: app/build/outputs/apk/debug/app-debug.apk + app/build/outputs/apk/release/app-release.apk (same identity as $(ZIP_DIR)/$(MODULE_NAME)-$(VER_NAME)-$(VER_CODE)-$(COMMIT_HASH)-release.zip)"; \
	  else \
	    echo "WARNING: carrier APK build FAILED — any APK under app/build/outputs/ is STALE and its payload identity does NOT match $(ZIP_DIR)/$(MODULE_NAME)-$(VER_NAME)-$(VER_CODE)-$(COMMIT_HASH)-release.zip; rebuild with ./gradlew assembleDebug assembleRelease before installing the pair"; \
	  fi; \
	fi

# Export the release module build into the app's payload assets on demand.
app-payload:
	$(MAKE) BUILD_TYPE=release BUILD_DIR=$(BUILD_DIR) $(PAYLOAD_GOAL)

# Runs after the module staging is complete; the exporter rewrites the whole
# payload tree (including this props file) under the current identity.
ifeq ($(CURDIR)/build,$(BUILD_DIR))
$(PAYLOAD_PROPS): $(MODULE_DONE) scripts/export_payload.sh
	@bash scripts/export_payload.sh $(BUILD_DIR) $(PAYLOAD_ABIS)
endif

all: debug release

build: $(ZIP_FILE)

$(LOADER_DONE): $(LOADER_INPUTS)
	$(MAKE) -C loader BUILD_TYPE=$(BUILD_TYPE) BUILD_DIR=$(BUILD_DIR) ZKSU_VERSION=$(ZKSU_VERSION)
	@mkdir -p $(dir $@)
	@touch $@

$(ZYGISKD_DONE): $(ZYGISKD_INPUTS)
	$(MAKE) -C zygiskd BUILD_TYPE=$(BUILD_TYPE) BUILD_DIR=$(BUILD_DIR) ZKSU_VERSION=$(ZKSU_VERSION)
	@mkdir -p $(dir $@)
	@touch $@

$(MODULE_DONE): $(LOADER_DONE) $(ZYGISKD_DONE) $(BUILD_DIR)/identity.mk $(MODULE_INPUTS)

	@rm -rf $(MODULE_OUT)
	@mkdir -p $(MODULE_OUT)/META-INF/com/google/android

	@echo "Copying META-INF files..."
	@cp module/src/META-INF/com/google/android/update-binary  \
	   module/src/META-INF/com/google/android/updater-script \
	   $(MODULE_OUT)/META-INF/com/google/android/


	@echo "Copying module files..."
	@cp module/src/verify.sh module/src/sepolicy.rule $(MODULE_OUT)/
	@cp module/src/rezygisk.sh $(MODULE_OUT)/$$(sed -n 's/^ID_MOD_ID := //p' $(BUILD_DIR)/identity.mk).sh

	@echo "Customizing module.prop..."
	@sed -e 's/$${versionName}/$(VER_NAME) ($(VER_CODE)-$(COMMIT_HASH)-$(BUILD_TYPE))/g' \
	    -e 's/$${versionCode}/$(VER_CODE)/g'                                            \
	    module/src/module.prop > $(MODULE_OUT)/module.prop

	@echo "Customizing scripts..."
	@for script in customize.sh post-fs-data.sh service.sh uninstall.sh; do \
		sed -e 's/@DEBUG@/$(if $(filter debug,$(BUILD_TYPE)),true,false)/g' \
		    -e 's/@MIN_APATCH_VERSION@/$(MIN_APATCH_VERSION)/g'             \
		    -e 's/@MIN_KSU_VERSION@/$(MIN_KSU_VERSION)/g'                   \
		    -e 's/@MIN_KSUD_VERSION@/$(MIN_KSUD_VERSION)/g'                 \
		    -e 's/@MIN_MAGISK_VERSION@/$(MIN_MAGISK_VERSION)/g'             \
		    module/src/$$script > $(MODULE_OUT)/$$script;                   \
	done

	@echo "Rendering module files from per-build identity..."
	@IDENTITY_MK="$(BUILD_DIR)/identity.mk" bash scripts/render_module.sh \
		$(MODULE_OUT)/module.prop                                           \
		$(MODULE_OUT)/sepolicy.rule                                         \
		$(MODULE_OUT)/$$(sed -n 's/^ID_MOD_ID := //p' $(BUILD_DIR)/identity.mk).sh \
		$(MODULE_OUT)/customize.sh $(MODULE_OUT)/post-fs-data.sh            \
		$(MODULE_OUT)/service.sh $(MODULE_OUT)/uninstall.sh
	@cp module/identity.env $(MODULE_OUT)/identity.env

	@echo "Copying binaries..."
# INFO: The staged bin/ + lib/ trees are kept for export_payload.sh and the
#         machikado signatures (scripts/sign.py read them from the staging
#         dir); the distributed zip EXCLUDES them — Phase 4 carries the
#         runtime payload in the manager app's APK assets instead.
	@ID_DAEMON_BIN=$$(sed -n 's/^ID_DAEMON_BIN := //p' $(BUILD_DIR)/identity.mk);  \
		ID_PTRACER_BIN=$$(sed -n 's/^ID_PTRACER_BIN := //p' $(BUILD_DIR)/identity.mk); \
		ID_LIB_NAME=$$(sed -n 's/^ID_LIB_NAME := //p' $(BUILD_DIR)/identity.mk);       \
		for arch in $(ARCHS); do                                                       \
			case $$arch in arm64-v8a|x86_64) bits=64;; *) bits=32;; esac;                \
			mkdir -p $(MODULE_OUT)/bin/$$arch $(MODULE_OUT)/lib/$$arch;                  \
			cp $(OBJ_DIR)/zygiskd/$$arch/zygiskd $(MODULE_OUT)/bin/$$arch/$${ID_DAEMON_BIN}$${bits};                  \
			cp $(OBJ_DIR)/loader/$$arch/stripped/libzygisk.so $(MODULE_OUT)/lib/$$arch/$${ID_LIB_NAME};               \
			cp $(OBJ_DIR)/loader/$$arch/stripped/libzygisk_ptrace.so $(MODULE_OUT)/bin/$$arch/$${ID_PTRACER_BIN}$${bits}; \
		done

	@echo "Staging payload..."
	@IDENTITY_MK="$(IDENTITY_MK)" bash scripts/stage_payload.sh $(MODULE_OUT) $(PAYLOAD_ABIS)

	@echo "Copying webroot..."
	@cp -r webroot $(MODULE_OUT)/webroot
	@IDENTITY_MK="$(BUILD_DIR)/identity.mk" bash scripts/render_module.sh $$(grep -rl -- '@@' $(MODULE_OUT)/webroot 2>/dev/null || true)

	@if [ -f module/private_key ]; then                                                  \
		echo "Signing module...";                                                        \
		ID_MOD_ID=$$(sed -n 's/^ID_MOD_ID := //p' $(BUILD_DIR)/identity.mk)              \
		ID_LIB_NAME=$$(sed -n 's/^ID_LIB_NAME := //p' $(BUILD_DIR)/identity.mk)          \
		ID_DAEMON_BIN=$$(sed -n 's/^ID_DAEMON_BIN := //p' $(BUILD_DIR)/identity.mk)      \
		ID_PTRACER_BIN=$$(sed -n 's/^ID_PTRACER_BIN := //p' $(BUILD_DIR)/identity.mk)    \
		python3 scripts/sign.py $(MODULE_OUT) module/private_key module/public_key;      \
	else                                                                                 \
	    echo "No private key found, skipping signing...";                                \
		python3 scripts/sign.py --no-sign $(MODULE_OUT);                                 \
	fi

	@mkdir -p $(dir $@)
	@touch $@

$(ZIP_FILE): $(MODULE_DONE)
	@mkdir -p $(ZIP_DIR)
	@rm -f $@

	@echo "Creating ZIP file..."
	@cd $(MODULE_OUT) && zip -r9 $@ . -x '*.DS_Store' 'bin/*' 'lib/*' 'machikado.*' > /dev/null

installKsu: build
	$(ADB_CMD)su -c '/data/adb/ksu/bin/ksud module install $(INSTALL_PATH)'

installMagisk: build
	$(ADB_CMD)su -M -c "magisk --install-module $(INSTALL_PATH)"

installAPatch: build
	$(ADB_CMD)su -c "/data/adb/apd module install $(INSTALL_PATH)"

installKsuAndReboot: installKsu
	$(REBOOT_CMD)

installMagiskAndReboot: installMagisk
	$(REBOOT_CMD)

installAPatchAndReboot: installAPatch
	$(REBOOT_CMD)

analyzer:
	$(MAKE) -C loader clean BUILD_TYPE=debug BUILD_DIR=$(BUILD_DIR)
	$(MAKE) -C zygiskd clean BUILD_TYPE=debug BUILD_DIR=$(BUILD_DIR)
	@rm -f $(BUILD_DIR)/module-debug.done $(BUILD_DIR)/obj/debug/loader/.done $(BUILD_DIR)/obj/debug/zygiskd/.done
	@$(MAKE) -k BUILD_TYPE=debug ARCH=arm64-v8a ARCHS="arm64-v8a" build \
		CC='$(TOOLCHAIN)/bin/clang --analyze -Wno-unused-command-line-argument -Xanalyzer -analyzer-output=text'

clean:
	rm -rf $(BUILD_DIR)
	$(MAKE) -C loader clean BUILD_DIR=$(BUILD_DIR)
	$(MAKE) -C zygiskd clean BUILD_DIR=$(BUILD_DIR)
