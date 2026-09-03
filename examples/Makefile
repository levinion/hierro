BUILD_TYPE ?= Release
BUILD_DIR  ?= build

# share CPM downloads across standalone build trees
export CPM_SOURCE_CACHE ?= $(HOME)/.cache/CPM
EXAMPLES   := forward deferred
JOBS       := $(shell nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)

.PHONY: all $(EXAMPLES) run run-% clean help

all: $(EXAMPLES)

# each example is standalone (no umbrella CMakeLists.txt)
$(EXAMPLES):
	cmake -B $(BUILD_DIR)/$@ -S $@ -DCMAKE_BUILD_TYPE=$(BUILD_TYPE)
	cmake --build $(BUILD_DIR)/$@ -j $(JOBS)

# run from its own build dir so relative paths (shaders/*, models/*) resolve
run: run-forward
run-%: %
	@cd $(BUILD_DIR)/$* && ./$*

clean:
	rm -rf $(BUILD_DIR)

help:
	@echo "Usage:"
	@echo "  make                # build all examples"
	@echo "  make forward    # build forward only"
	@echo "  make deferred       # build deferred only"
	@echo "  make run            # build & run forward"
	@echo "  make run-deferred   # build & run deferred"
	@echo "  make clean          # remove $(BUILD_DIR)"
	@echo ""
	@echo "Standalone cmake (without this Makefile):"
	@echo "  cmake -B forward/build -S forward && cmake --build forward/build"
	@echo "  cd forward/build && ./forward"
