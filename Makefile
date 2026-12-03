# hierro — common developer commands. Run `make` or `make help` for the list.

BUILD_TYPE ?= Release
BUILD_DIR  ?= build
JOBS       ?= $(shell nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)
EXAMPLES   := deferred life offscreen ray_query scene

# Share CPM downloads across build/ trees.
export CPM_SOURCE_CACHE ?= $(HOME)/.cache/CPM

# Sources clang-format/clang-tidy operate on.
FMT_FILES = $(shell find src tests examples -type f \( -name '*.cpp' -o -name '*.hpp' \) \
              -not -path '*/build/*' -not -path '*/_deps/*')

# Checks for `make tidy`; override with TIDY_CHECKS=... (there is no .clang-tidy).
TIDY_CHECKS ?= clang-analyzer-*
TIDY_FILES = $(shell find src -name '*.cpp')

.DEFAULT_GOAL := help

# ---- build ---------------------------------------------------------------
.PHONY: all build init debug rebuild
all: build

init: CMakeLists.txt cmake/CPM.cmake
	cmake -B $(BUILD_DIR) -DCMAKE_BUILD_TYPE=$(BUILD_TYPE)

build: init
	cmake --build $(BUILD_DIR) -j $(JOBS)

debug:
	$(MAKE) BUILD_TYPE=Debug build

rebuild: clean build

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

run-%: init install-resources
	cmake --build $(BUILD_DIR) --target $* -j $(JOBS)
	mkdir -p dist
	install -m 755 $(BUILD_DIR)/examples/$*/$* dist/
	cd dist && ./$*

# ---- install -------------------------------------------------------------
# Shaders land in dist/shaders through shader compilation targets.
.PHONY: install install-resources
install: build examples install-resources
	mkdir -p dist
	install -m 755 $(BUILD_DIR)/examples/deferred/deferred dist/
	@if [ -f $(BUILD_DIR)/examples/offscreen/offscreen ]; then install -m 755 $(BUILD_DIR)/examples/offscreen/offscreen dist/; fi
	install -m 755 $(BUILD_DIR)/examples/life/life dist/
	install -m 755 $(BUILD_DIR)/examples/ray_query/ray_query dist/
	install -m 755 $(BUILD_DIR)/examples/scene/scene dist/

install-resources:
	@mkdir -p dist
	@rsync -ar --delete examples/assets/models examples/assets/textures dist/ 2>/dev/null || true

# ---- clean ---------------------------------------------------------------
.PHONY: clean
clean:
	rm -rf $(BUILD_DIR) dist examples/build

# ---- help ----------------------------------------------------------------
.PHONY: help
help:
	@echo "usage: make <target>  (BUILD_TYPE=$(BUILD_TYPE) BUILD_DIR=$(BUILD_DIR) JOBS=$(JOBS))"
	@echo
	@echo "  build            configure + build library and tests"
	@echo "  debug            same, but Debug (validation + debug names)"
	@echo "  rebuild          clean, then build"
	@echo "  test             build, then run ctest (alias: check)"
	@echo "  format           clang-format sources in place"
	@echo "  format-check     fail if sources are not clang-formatted"
	@echo "  tidy             clang-tidy the engine sources"
	@echo "  examples         build every example ($(EXAMPLES))"
	@echo "  run-<name>       install, then run one example: $(EXAMPLES)"
	@echo "  install          build lib + examples + shaders + assets into dist/"
	@echo "  clean            remove $(BUILD_DIR)/, dist/, legacy examples/build/"
	@echo "  help             this message"
	@echo
	@echo "Override a variable: make BUILD_TYPE=Debug test"

cmake/CPM.cmake:
	mkdir -p cmake
	curl -fsSL -o $@ https://github.com/cpm-cmake/CPM.cmake/releases/latest/download/get_cpm.cmake
