PROFILE ?= dev
OUT := target/$(PROFILE)
# On a clean build the UI takes most of the time. Give it the full budget first.
# Subsequent edits can use all three independent compiler slots with make -j3.
ifeq ($(wildcard $(OUT)/.actas-ui/actas),)
.NOTPARALLEL:
export BLOOD_JOBS ?= 6
else
export BLOOD_JOBS ?= 2
endif
export WGPU ?= $(HOME)/.local/wgpu-native
cc := target/cc/bin/wgpu-clang
override export BLOOD_CC := $(abspath $(cc))

.PHONY: all check test
.DELETE_ON_ERROR:
all: $(OUT)/.actas-ui/actas $(OUT)/actasd $(OUT)/actas

# Also watch the directories, so deleting a source file invalidates the target.
common := Makefile workspace.blood package.lock core core/c $(wildcard core/*.blood core/c/*) $(cc)
cli := commands $(wildcard commands/*.blood)
headers := target/cc/include/actas-shm.h target/cc/include/webgpu/webgpu.h target/cc/include/webgpu/wgpu.h

$(cc): tools/wgpu-clang
	install -Dm755 $< $@
# Blood checks that headers used by external packages belong to the toolchain.
target/cc/include/actas-shm.h: app/c/actas-shm.h
	install -Dm644 $< $@
target/cc/include/webgpu/%.h: $(WGPU)/include/webgpu/%.h
	install -Dm644 $< $@

$(OUT)/.actas-ui/actas: pkg = app
$(OUT)/.actas-ui/actas: $(cli) $(headers) $(WGPU)/lib/libwgpu_native.so app app/c $(wildcard app/*.blood app/c/*)
$(OUT)/actas: pkg = launcher
$(OUT)/actas: $(cli) launcher $(wildcard launcher/*.blood)
$(OUT)/actasd: pkg = daemon
$(OUT)/actasd: daemon daemon/c engine engine/c $(wildcard daemon/*.blood daemon/c/* engine/*.blood engine/c/*)

ifeq ($(PROFILE),release)
# Keep the audio pipeline optimized for throughput.
opt := --opt z
$(OUT)/actasd: opt := --opt 2
endif

$(OUT)/.actas-ui/actas $(OUT)/actas $(OUT)/actasd: $(common)
	@mkdir -p $(@D)
	blood build $(pkg).main --$(PROFILE) $(opt) --slot $(pkg)-$(PROFILE) --offline -o $@

check test: $(cc) $(headers)
	blood $@ $(if $(filter check,$@),daemon app launcher) --offline
