# Compatibility shim: examples now build in the root CMake tree.
BUILD_TYPE ?= Release
.DEFAULT_GOAL := all
.PHONY: all clean help run-%
all:
	$(MAKE) -C .. BUILD_TYPE=$(BUILD_TYPE) examples
run-%:
	$(MAKE) -C .. BUILD_TYPE=$(BUILD_TYPE) run-$*
clean:
	@echo "examples are cleaned by the root Makefile"
help:
	@echo "Use the root Makefile: make examples / make run-scene / make run-render_graph"
