# hierro — common developer commands. Run `make` or `make help` for the list.

BUILD_TYPE ?= Release
BUILD_DIR  ?= build/$(shell printf '%s' '$(BUILD_TYPE)' | tr '[:upper:]' '[:lower:]')
PREFIX     ?= $(HOME)/.local
JOBS       ?= $(shell nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)

# Keep Release, Debug and RelWithDebInfo trees independent unless BUILD_DIR is
# supplied by the caller. Targets explicitly select their build directory.
ifneq ($(filter command line environment,$(origin BUILD_DIR)),)
  RELEASE_BUILD_DIR        := $(BUILD_DIR)
  DEBUG_BUILD_DIR          := $(BUILD_DIR)
  RELWITHDEBINFO_BUILD_DIR := $(BUILD_DIR)
else
  RELEASE_BUILD_DIR        := build/release
  DEBUG_BUILD_DIR          := build/debug
  RELWITHDEBINFO_BUILD_DIR := build/relwithdebinfo
endif

# Use Ninja when available unless the caller explicitly picks a generator.
GENERATOR ?=
CMAKE_GENERATOR_ARG := $(if $(GENERATOR),-G $(GENERATOR),$(if $(shell command -v ninja 2>/dev/null),-G Ninja,))

# Share CPM downloads across build/ trees.
export CPM_SOURCE_CACHE ?= $(HOME)/.cache/CPM

# Homebrew Vulkan loaders on macOS do not always scan their own explicit layer
# directory. Export it when present, unless the caller already supplied it.
VULKAN_LAYER_DIR := $(firstword $(wildcard /opt/homebrew/share/vulkan/explicit_layer.d /usr/local/share/vulkan/explicit_layer.d))
ifneq ($(VULKAN_LAYER_DIR),)
  export VK_LAYER_PATH ?= $(VULKAN_LAYER_DIR)
endif

# Fetched example assets.
ASSET_DIR     := examples/assets
FOX_ASSET     := $(ASSET_DIR)/fox/Fox.glb
SPONZA_ASSET  := $(ASSET_DIR)/sponza/Sponza.gltf
HDRI_ASSET    := $(ASSET_DIR)/env/venice_sunset_1k.hdr
ASSETS        := $(FOX_ASSET) $(SPONZA_ASSET) $(HDRI_ASSET)

# Sources clang-format/clang-tidy operate on.
FMT_FILES = $(shell find src tests examples -type f \( -name '*.cpp' -o -name '*.hpp' \) \
              -not -path '*/build/*' -not -path '*/_deps/*')

# Checks for `make tidy`; override with TIDY_CHECKS=... (there is no .clang-tidy).
TIDY_CHECKS ?= clang-analyzer-*
TIDY_FILES = $(shell find src -name '*.cpp')

.DEFAULT_GOAL := help

# ---- configure / build ---------------------------------------------------
.PHONY: init build debug reconfigure rebuild clean help

$(BUILD_DIR)/CMakeCache.txt: CMakeLists.txt cmake/CPM.cmake
	@if [ -f "$(BUILD_DIR)/CMakeCache.txt" ]; then \
		cmake -B $(BUILD_DIR) -DCMAKE_BUILD_TYPE=$(BUILD_TYPE); \
	else \
		cmake -B $(BUILD_DIR) $(CMAKE_GENERATOR_ARG) -DCMAKE_BUILD_TYPE=$(BUILD_TYPE); \
	fi

# Keep BUILD_TYPE and the existing cache in sync without re-running CMake on
# every invocation. A configure only happens when the cache is missing or a
# CMake input changed.
init: $(BUILD_DIR)/CMakeCache.txt
	@current=$$(sed -n 's/^CMAKE_BUILD_TYPE:STRING=//p' "$(BUILD_DIR)/CMakeCache.txt" | head -n 1); \
	if [ "$$current" != "$(BUILD_TYPE)" ]; then \
		echo "Configuring $(BUILD_DIR) with CMAKE_BUILD_TYPE=$(BUILD_TYPE)"; \
		cmake -B $(BUILD_DIR) -DCMAKE_BUILD_TYPE=$(BUILD_TYPE); \
	fi

build: init
	cmake --build $(BUILD_DIR) -j $(JOBS)

debug:
	@$(MAKE) BUILD_TYPE=Debug BUILD_DIR=$(DEBUG_BUILD_DIR) build

reconfigure:
	@if [ -f "$(BUILD_DIR)/CMakeCache.txt" ]; then \
		cmake -B $(BUILD_DIR) -DCMAKE_BUILD_TYPE=$(BUILD_TYPE); \
	else \
		cmake -B $(BUILD_DIR) $(CMAKE_GENERATOR_ARG) -DCMAKE_BUILD_TYPE=$(BUILD_TYPE); \
	fi

rebuild:
	@$(MAKE) clean
	@$(MAKE) BUILD_TYPE=$(BUILD_TYPE) BUILD_DIR=$(BUILD_DIR) build

# ---- run -----------------------------------------------------------------
.PHONY: run run-debug
run: assets
	@$(MAKE) BUILD_TYPE=Release BUILD_DIR=$(RELEASE_BUILD_DIR) build
	mkdir -p dist
	install -m 755 $(RELEASE_BUILD_DIR)/examples/scene/scene dist/
	cd dist && ./scene

run-debug: assets
	@$(MAKE) BUILD_TYPE=RelWithDebInfo BUILD_DIR=$(RELWITHDEBINFO_BUILD_DIR) build
	mkdir -p dist
	install -m 755 $(RELWITHDEBINFO_BUILD_DIR)/examples/scene/scene dist/
	cd dist && ./scene

# ---- test ----------------------------------------------------------------
.PHONY: install-sdk
install-sdk: build
	cmake --install $(BUILD_DIR) --prefix $(PREFIX)

.PHONY: test test-debug
test: build
	ctest --test-dir $(BUILD_DIR) --output-on-failure

test-debug:
	@$(MAKE) BUILD_TYPE=Debug BUILD_DIR=$(DEBUG_BUILD_DIR) test

# ---- assets --------------------------------------------------------------
.PHONY: assets assets-clean
assets: $(ASSETS)

$(FOX_ASSET):
	@mkdir -p "$(dir $@)"
	@tmp="$@.tmp.$$$$"; trap 'rm -f "$$tmp"' EXIT; \
		echo "Fetching Khronos Fox glTF binary..."; \
		curl -fsSL "https://raw.githubusercontent.com/KhronosGroup/glTF-Sample-Assets/main/Models/Fox/glTF-Binary/Fox.glb" -o "$$tmp"; \
		mv "$$tmp" "$@"

$(SPONZA_ASSET):
	@set -e; \
		tmp="$$(mktemp -d)"; trap 'rm -rf "$$tmp"' EXIT; \
		echo "Fetching Khronos Sponza glTF assets..."; \
		git clone --filter=blob:none --sparse --depth 1 \
			https://github.com/KhronosGroup/glTF-Sample-Assets.git "$$tmp/source" >/dev/null; \
		git -C "$$tmp/source" sparse-checkout set Models/Sponza/glTF >/dev/null; \
		source="$$tmp/source/Models/Sponza/glTF"; \
		test -f "$$source/Sponza.gltf"; \
		rm -rf "$(ASSET_DIR)/sponza"; \
		mkdir -p "$(ASSET_DIR)/sponza"; \
		cp -R "$$source/." "$(ASSET_DIR)/sponza/"

$(HDRI_ASSET):
	@mkdir -p "$(dir $@)"
	@tmp="$@.tmp.$$$$"; trap 'rm -f "$$tmp"' EXIT; \
		echo "Fetching three.js Venice sunset HDRI..."; \
		curl -fsSL "https://raw.githubusercontent.com/mrdoob/three.js/dev/examples/textures/equirectangular/venice_sunset_1k.hdr" -o "$$tmp"; \
		mv "$$tmp" "$@"

assets-clean:
	rm -rf "$(ASSET_DIR)/fox" "$(ASSET_DIR)/sponza" "$(ASSET_DIR)/env"

# ---- format / lint -------------------------------------------------------
.PHONY: format format-check tidy
format:
	clang-format -i $(FMT_FILES)

format-check:
	clang-format --dry-run --Werror $(FMT_FILES)

tidy: init
	@echo "clang-tidy ($(TIDY_CHECKS)) on $(words $(TIDY_FILES)) files with -P $(JOBS)..."
	@printf '%s\n' $(TIDY_FILES) | xargs -P $(JOBS) -n1 clang-tidy -p $(BUILD_DIR) -checks='$(TIDY_CHECKS)'

# ---- clean ---------------------------------------------------------------
.PHONY: clean
clean:
	rm -rf build dist

# ---- help ----------------------------------------------------------------
.PHONY: help
help:
	@echo "usage: make <target>  (BUILD_TYPE=$(BUILD_TYPE) BUILD_DIR=$(BUILD_DIR) JOBS=$(JOBS))"
	@echo
	@echo "  build            configure if needed, then build Release library, tests, and scene"
	@echo "  debug            same, using build/debug (BUILD_TYPE=Debug)"
	@echo "  run              fetch assets, build Release scene, and launch ./scene"
	@echo "  run-debug        same, using build/relwithdebinfo (BUILD_TYPE=RelWithDebInfo)"
	@echo "  test             build Release, then run ctest"
	@echo "  install-sdk      install headers, libraries, shaders and pkg-config files"
	@echo "  test-debug       same, using build/debug (BUILD_TYPE=Debug)"
	@echo "  assets           fetch Fox, Sponza, and the Venice sunset HDRI"
	@echo "  assets-clean     remove fetched example assets"
	@echo "  format           clang-format sources in place"
	@echo "  format-check     fail if sources are not clang-formatted"
	@echo "  tidy             clang-tidy the engine sources"
	@echo "  reconfigure      force a CMake configure for the current build tree"
	@echo "  rebuild          clean all build trees, then rebuild the current build tree"
	@echo "  clean            remove build/ and dist/"
	@echo "  help             this message"
	@echo
	@echo "Override a variable: make BUILD_TYPE=Debug BUILD_DIR=build/custom build"
	@echo "Force a generator:   make GENERATOR=Ninja build"

cmake/CPM.cmake:
	mkdir -p cmake
	curl -fsSL -o $@ https://github.com/cpm-cmake/CPM.cmake/releases/latest/download/get_cpm.cmake
