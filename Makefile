BUILD_TYPE ?= Release

# share CPM downloads across build/, examples/build/*/ trees
export CPM_SOURCE_CACHE ?= $(HOME)/.cache/CPM

SLANGC ?= $(shell which slangc 2>/dev/null || echo /opt/shader-slang-bin/bin/slangc)
SLANG_FLAGS = -target spirv -profile spirv_1_6 -g -capability spvDescriptorHeapEXT -capability SPV_KHR_untyped_pointers -capability SPV_KHR_physical_storage_buffer -emit-spirv-directly -fvk-use-entrypoint-name -entry vertMain -entry fragMain
SHADER_DIST_DIR = dist/shaders
SHADER_TARGET_FILES = $(SHADER_DIST_DIR)/shader.spv $(SHADER_DIST_DIR)/gbuffer.spv $(SHADER_DIST_DIR)/lighting.spv

run: install
	cd dist && ./forward

run-deferred: install
	cd dist && ./deferred

init: CMakeLists.txt cmake/CPM.cmake
	cmake -B build -DCMAKE_BUILD_TYPE=$(BUILD_TYPE)

build: init
	cmake --build build -j $(shell nproc)

clean:
	rm -rf build cache dist
	$(MAKE) -C examples clean

debug:
	make BUILD_TYPE=Debug

install: build build-examples compile-shaders install-resources
	install -Dm 755 -t dist $$(find examples/build -maxdepth 3 -name forward -type f | head -n1)
	install -Dm 755 -t dist $$(find examples/build -maxdepth 3 -name deferred -type f | head -n1)

build-examples:
	$(MAKE) -C examples BUILD_TYPE=$(BUILD_TYPE)

compile-shaders: $(SHADER_TARGET_FILES) 

install-resources:
	@rsync -ar --delete examples/assets/models examples/assets/textures dist/ 2>/dev/null || true

$(SHADER_DIST_DIR)/shader.spv: examples/forward/shaders/shader.slang
	@mkdir -p $(SHADER_DIST_DIR)
	$(SLANGC) $< $(SLANG_FLAGS) -o $@

$(SHADER_DIST_DIR)/gbuffer.spv: examples/deferred/shaders/gbuffer.slang
	@mkdir -p $(SHADER_DIST_DIR)
	$(SLANGC) $< $(SLANG_FLAGS) -o $@

$(SHADER_DIST_DIR)/lighting.spv: examples/deferred/shaders/lighting.slang
	@mkdir -p $(SHADER_DIST_DIR)
	$(SLANGC) $< $(SLANG_FLAGS) -o $@

cmake/CPM.cmake:
	mkdir -p cmake
	wget -O $@ https://github.com/cpm-cmake/CPM.cmake/releases/latest/download/get_cpm.cmake

.PHONY: init build build-examples clean debug run compile-shaders install install-resources
