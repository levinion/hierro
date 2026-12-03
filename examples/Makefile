# Standalone example builds. Each example is its own CMake project so it can
# be built without the root Makefile; `make -C examples` builds them all.

BUILD_TYPE ?= Release
BUILD_DIR  ?= build
JOBS       ?= $(shell nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)
EXAMPLES   := forward deferred offscreen life ray_query scene

# Share CPM downloads across standalone build trees.
export CPM_SOURCE_CACHE ?= $(HOME)/.cache/CPM

.DEFAULT_GOAL := all

.PHONY: all $(EXAMPLES) run run-% clean help

all: $(EXAMPLES)

$(EXAMPLES):
	cmake -B $(BUILD_DIR)/$@ -S $@ -DCMAKE_BUILD_TYPE=$(BUILD_TYPE)
	cmake --build $(BUILD_DIR)/$@ -j $(JOBS)

# Run from the example's own build dir so shaders/*, models/* resolve.
run: run-forward
run-%: %
	@cd $(BUILD_DIR)/$* && ./$*

clean:
	rm -rf $(BUILD_DIR)

help:
	@echo "usage: make <target>  (BUILD_TYPE=$(BUILD_TYPE) BUILD_DIR=$(BUILD_DIR) JOBS=$(JOBS))"
	@echo
	@echo "  all              build every example ($(EXAMPLES))"
	@echo "  <name>           build one example: $(EXAMPLES)"
	@echo "  run-<name>       build, then run one example (run = run-forward)"
	@echo "  clean            remove $(BUILD_DIR)/"
	@echo "  help             this message"
	@echo
	@echo "Without this Makefile, per example:"
	@echo "  cmake -B forward/build -S forward && cmake --build forward/build"
	@echo "  cd forward/build && ./forward"
