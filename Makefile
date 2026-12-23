# FSR 4 engine module for MHGU Recomp (Windows x64 via MSYS2 UCRT64, or x86-64 Linux: run `git submodule update --init
# --recursive` first for the ffx-vk-linux submodule on Linux).
#   make            builds build/fsr4/ : fsr4.dll (Windows) or fsr4.so + libffx_vk_linux.so (Linux), AMD's FSR SDK
#                   DLLs + licence texts
#   make install MODULES=<the port's engine_modules folder>    copies it there and adds `fsr4` to enabled.txt
# AMD's DLLs are not in this repository: they are downloaded from AMD's tagged SDK release and checked against their SHA-256.
CC       := clang
SDK_VER  := 2.4.0
VERSION  := 0.1.0
SDK_URL  := https://raw.githubusercontent.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/v$(SDK_VER)/Kits/FidelityFX
DL       := build/download
OUT      := build/fsr4
FFX_VK_LINUX_DIR   := third_party/ffx-vk-linux
FFX_VK_LINUX_BUILD := build/ffx-vk-linux

ifeq ($(OS),Windows_NT)
PLATFORM := windows
else
UNAME_S  := $(shell uname -s 2>/dev/null)
ifeq ($(UNAME_S),Linux)
PLATFORM := linux
else
$(error unsupported platform '$(UNAME_S)': Windows x64 or x86-64 Linux only)
endif
endif

CFLAGS_BASE := -O2 -Wall -Wno-unused-function

ifeq ($(PLATFORM),linux)
ifeq ($(wildcard $(FFX_VK_LINUX_DIR)/CMakeLists.txt),)
$(error $(FFX_VK_LINUX_DIR) is empty: run `git submodule update --init --recursive` first)
endif
endif

ifeq ($(PLATFORM),windows)
CFLAGS   := $(CFLAGS_BASE) -Ithird_party/ffx-api -I.
LDFLAGS  := -shared -fuse-ld=lld -static-libgcc -lversion
PLATFORM_SRC := platform_win.c
TARGET   := $(OUT)/fsr4.dll
PLATFORM_OUT := $(TARGET)
else
CFLAGS   := $(CFLAGS_BASE) -fPIC -I$(FFX_VK_LINUX_DIR)/include \
            -I$(FFX_VK_LINUX_DIR)/third_party/ffx/api/include \
            -I$(FFX_VK_LINUX_DIR)/third_party/ffx/upscalers/include -I.
LDFLAGS  := -shared -fPIC -ldl
PLATFORM_SRC := platform_linux.c
TARGET   := $(OUT)/fsr4.so
FFX_VK_LINUX_SOURCES := $(wildcard $(FFX_VK_LINUX_DIR)/src/*.cpp $(FFX_VK_LINUX_DIR)/src/*.h \
                                   $(FFX_VK_LINUX_DIR)/include/*.h) \
                        $(FFX_VK_LINUX_DIR)/CMakeLists.txt $(FFX_VK_LINUX_DIR)/tools/gen_vk_thunks.py
FFX_VK_LINUX_HEADERS := $(shell find $(FFX_VK_LINUX_DIR)/third_party/ffx -type f 2>/dev/null)
TARGET_DEPS := $(FFX_VK_LINUX_HEADERS)
PLATFORM_OUT := $(TARGET) $(OUT)/libffx_vk_linux.so $(OUT)/LICENSE-ffx-vk-linux.txt
endif

COMMON_OUT := $(OUT)/amd_fidelityfx_loader_vk.dll $(OUT)/amd_fidelityfx_upscaler_vk.dll $(OUT)/AMD-FSR-SDK.txt $(OUT)/LICENSE.txt

all: $(PLATFORM_OUT) $(COMMON_OUT)
	@echo "built $(OUT)"

$(TARGET): fsr4_module.c platform.h $(PLATFORM_SRC) engine_module_api.h third_party/ffx_vk_portable.h $(TARGET_DEPS)
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) fsr4_module.c $(PLATFORM_SRC) $(LDFLAGS) -o $@

ifeq ($(PLATFORM),linux)
$(FFX_VK_LINUX_BUILD)/libffx_vk_linux.so: $(FFX_VK_LINUX_SOURCES)
	cmake -S $(FFX_VK_LINUX_DIR) -B $(FFX_VK_LINUX_BUILD) -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
	cmake --build $(FFX_VK_LINUX_BUILD) --target ffx_vk_linux -j

$(OUT)/libffx_vk_linux.so: $(FFX_VK_LINUX_BUILD)/libffx_vk_linux.so
	@mkdir -p $(OUT)
	cp $< $@

$(OUT)/LICENSE-ffx-vk-linux.txt: $(FFX_VK_LINUX_DIR)/LICENSE
	@mkdir -p $(OUT)
	cp $< $@
endif

# FETCH(file, url, sha256)
define FETCH
$(1):
	@mkdir -p $$(dir $$@)
	curl -fL --retry 3 -o $$@.part $(2)
	echo "$(3)  $$@.part" | sha256sum -c -
	mv -f $$@.part $$@
endef
$(eval $(call FETCH,$(DL)/amd_fidelityfx_loader_vk.dll,$(SDK_URL)/signedbin/amd_fidelityfx_loader_vk.dll,38a56a01fb3565c0757d9f5c1e4e69de4b65e5f2e5769b323b200dc1f142bab9))
$(eval $(call FETCH,$(DL)/amd_fidelityfx_upscaler_vk.dll,$(SDK_URL)/signedbin/amd_fidelityfx_upscaler_vk.dll,4a7e895af6e0b615d40a84d59eb8c2b1054ad91cdd0c739567940270d51bdab7))
$(eval $(call FETCH,$(DL)/license.md,$(SDK_URL)/docs/license.md,32357259b965d6a8001e9e508ba60eda6034027c5923a7d226ffbaff813c2bfb))

$(OUT)/amd_fidelityfx_%_vk.dll: $(DL)/amd_fidelityfx_%_vk.dll
	@mkdir -p $(OUT)
	cp $< $@

# AMD's licence text goes with the DLLs: its license.md lists the signed DLLs under the MIT licence, whose notice must stay with them.
$(OUT)/AMD-FSR-SDK.txt: $(DL)/license.md
	@mkdir -p $(OUT)
	@{ echo "This folder holds AMD's FSR SDK $(SDK_VER) DLLs, unmodified: amd_fidelityfx_loader_vk.dll and"; \
	   echo "amd_fidelityfx_upscaler_vk.dll (FSR 4 upscaling), from https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK"; \
	   echo "(tag v$(SDK_VER)). AMD's license file lists them under the MIT licence; it is reproduced below."; \
	   echo; cat $<; } > $@

$(OUT)/LICENSE.txt: LICENSE
	@mkdir -p $(OUT)
	cp $< $@

.PHONY: install package clean
install: all
	@test -n "$(MODULES)" || { echo "usage: make install MODULES=<the port's engine_modules folder>"; exit 1; }
	mkdir -p "$(MODULES)/fsr4"
	cp $(OUT)/* "$(MODULES)/fsr4/"
	@touch "$(MODULES)/enabled.txt"
	@grep -qx fsr4 "$(MODULES)/enabled.txt" || echo fsr4 >> "$(MODULES)/enabled.txt"
	@echo "installed: $(MODULES)/fsr4, listed in $(MODULES)/enabled.txt"

# a release zip: the fsr4 folder, with AMD's licence text (AMD-FSR-SDK.txt) beside the DLLs
package: all
	cd build && rm -f fsr4-module-$(VERSION).zip && zip -qr fsr4-module-$(VERSION).zip fsr4
	@echo "built build/fsr4-module-$(VERSION).zip"

clean:
	rm -rf build
