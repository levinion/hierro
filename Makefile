# hierro — common developer commands. Run `make` or `make help` for the list.

BUILD_TYPE ?= Release
BUILD_DIR  ?= build
JOBS       ?= $(shell nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)
EXAMPLES   := scene

# Use Ninja when available unless the caller explicitly picks a generator.
GENERATOR ?=
CMAKE_GENERATOR_ARG := $(if $(GENERATOR),-G $(GENERATOR),$(if $(shell command -v ninja 2>/dev/null),-G Ninja,))

# Share CPM downloads across build/ trees.
export CPM_SOURCE_CACHE ?= $(HOME)/.cache/CPM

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
.PHONY: all build init reconfigure debug rebuild
all: build

$(BUILD_DIR)/CMakeCache.txt: CMakeLists.txt cmake/CPM.cmake
	@if [ -f "$(BUILD_DIR)/CMakeCache.txt" ]; then \
		cmake -B $(BUILD_DIR) -DCMAKE_BUILD_TYPE=$(BUILD_TYPE); \
	else \
		cmake -B $(BUILD_DIR) $(CMAKE_GENERATOR_ARG) -DCMAKE_BUILD_TYPE=$(BUILD_TYPE); \
	fi

# Keep BUILD_TYPE and the existing cache in sync without re-running CMake on
# every invocation. The real configure step only happens when the cache is
# missing or a CMake input changed.
init: $(BUILD_DIR)/CMakeCache.txt
	@current=$$(sed -n 's/^CMAKE_BUILD_TYPE:STRING=//p' "$(BUILD_DIR)/CMakeCache.txt" | head -n 1); \
	if [ "$$current" != "$(BUILD_TYPE)" ]; then \
		echo "Configuring $(BUILD_DIR) with CMAKE_BUILD_TYPE=$(BUILD_TYPE)"; \
		cmake -B $(BUILD_DIR) -DCMAKE_BUILD_TYPE=$(BUILD_TYPE); \
	fi

reconfigure:
	@if [ -f "$(BUILD_DIR)/CMakeCache.txt" ]; then \
		cmake -B $(BUILD_DIR) -DCMAKE_BUILD_TYPE=$(BUILD_TYPE); \
	else \
		cmake -B $(BUILD_DIR) $(CMAKE_GENERATOR_ARG) -DCMAKE_BUILD_TYPE=$(BUILD_TYPE); \
	fi

build: init
	cmake --build $(BUILD_DIR) -j $(JOBS)

debug:
	$(MAKE) BUILD_TYPE=Debug build

rebuild: clean build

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

# ---- test ----------------------------------------------------------------
.PHONY: test check
test check: build
	ctest --test-dir $(BUILD_DIR) --output-on-failure

# ---- format / lint -------------------------------------------------------
.PHONY: format format-check tidy
format:
	clang-format -i $(FMT_FILES)

format-check:
	clang-format --dry-run --Werror $(FMT_FILES)

tidy: init
	@echo "clang-tidy ($(TIDY_CHECKS)) on $(words $(TIDY_FILES)) files with -P $(JOBS)..."
	@printf '%s\n' $(TIDY_FILES) | xargs -P $(JOBS) -n1 clang-tidy -p $(BUILD_DIR) -checks='$(TIDY_CHECKS)'

# ---- examples ------------------------------------------------------------
.PHONY: examples
examples: init
	cmake --build $(BUILD_DIR) --target hierro_examples -j $(JOBS)

# Build one example target, install it, then run from dist/.
.PHONY: run run-%
run: run-scene

run-%: assets init install-resources
	cmake --build $(BUILD_DIR) --target $* -j $(JOBS)
	mkdir -p dist
	install -m 755 $(BUILD_DIR)/examples/$*/$* dist/
	cd dist && ./$*

# ---- install -------------------------------------------------------------
# Shaders land in dist/shaders through shader compilation targets.
.PHONY: install install-resources
install: build examples install-resources
	mkdir -p dist
	install -m 755 $(BUILD_DIR)/examples/scene/scene dist/

install-resources:
	@mkdir -p dist

# ---- clean ---------------------------------------------------------------
.PHONY: clean
clean:
	rm -rf $(BUILD_DIR) dist examples/build

# ---- help ----------------------------------------------------------------
.PHONY: help
help:
	@echo "usage: make <target>  (BUILD_TYPE=$(BUILD_TYPE) BUILD_DIR=$(BUILD_DIR) JOBS=$(JOBS))"
	@echo
	@echo "  build            configure if needed, then build library and tests"
	@echo "  debug            same, with BUILD_TYPE=Debug"
	@echo "  rebuild          clean, then build"
	@echo "  reconfigure      force a CMake configure"
	@echo "  test             build, then run ctest (alias: check)"
	@echo "  assets           fetch Fox, Sponza, and the Venice sunset HDRI"
	@echo "  assets-clean     remove fetched example assets"
	@echo "  format           clang-format sources in place"
	@echo "  format-check     fail if sources are not clang-formatted"
	@echo "  tidy             clang-tidy the engine sources"
	@echo "  examples         build every example ($(EXAMPLES))"
	@echo "  run-<name>       fetch assets, build, then run one example: $(EXAMPLES)"
	@echo "  install          build lib + examples + shaders into dist/"
	@echo "  clean            remove $(BUILD_DIR)/, dist/, legacy examples/build/"
	@echo "  help             this message"
	@echo
	@echo "Override a variable: make BUILD_TYPE=Debug test"
	@echo "Force a generator:   make GENERATOR=Ninja build"

cmake/CPM.cmake:
	mkdir -p cmake
	curl -fsSL -o $@ https://github.com/cpm-cmake/CPM.cmake/releases/latest/download/get_cpm.cmake
