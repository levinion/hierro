BUILD_TYPE ?= Release
PROJECT_NAME = $(shell cat build/CMakeCache.txt | grep CMAKE_PROJECT_NAME | cut -d '=' -f 2)

SHADER_DIST_DIR = dist/shaders
SHADER_TARGET_FILES = $(SHADER_DIST_DIR)/shader.spv $(SHADER_DIST_DIR)/gbuffer.spv $(SHADER_DIST_DIR)/lighting.spv

run: install
	cd dist && ./single_pass

run-deferred: install
	cd dist && ./deferred

init: CMakeLists.txt cmake/CPM.cmake
	cmake -B build -DCMAKE_BUILD_TYPE=$(BUILD_TYPE)

build: init
	cmake --build build -j $(shell nproc)

clean:
	rm -rf build cache dist

debug:
	make BUILD_TYPE=Debug

install: build compile-shaders install-resources 
	install -Dm 755 -t dist $$(find build -maxdepth 3 -name single_pass -type f | head -n1)
	install -Dm 755 -t dist $$(find build -maxdepth 3 -name deferred -type f | head -n1)

compile-shaders: $(SHADER_TARGET_FILES) 

install-resources:
	@mkdir -p dist/models dist/textures
	@cp -r examples/assets/models/* dist/models/ 2>/dev/null || true
	@cp -r examples/assets/textures/* dist/textures/ 2>/dev/null || true
	@rsync -ar --delete examples/assets/models examples/assets/textures dist/ 2>/dev/null || true

$(SHADER_DIST_DIR)/shader.spv: examples/single_pass/shaders/shader.slang
	@mkdir -p $(SHADER_DIST_DIR)
	slangc $< -target spirv -profile spirv_1_6 -g -capability spvDescriptorHeapEXT -capability SPV_KHR_untyped_pointers -emit-spirv-directly -fvk-use-entrypoint-name -entry vertMain -entry fragMain -o $@

$(SHADER_DIST_DIR)/gbuffer.spv: examples/deferred/shaders/gbuffer.slang
	@mkdir -p $(SHADER_DIST_DIR)
	slangc $< -target spirv -profile spirv_1_6 -g -capability spvDescriptorHeapEXT -capability SPV_KHR_untyped_pointers -emit-spirv-directly -fvk-use-entrypoint-name -entry vertMain -entry fragMain -o $@

$(SHADER_DIST_DIR)/lighting.spv: examples/deferred/shaders/lighting.slang
	@mkdir -p $(SHADER_DIST_DIR)
	slangc $< -target spirv -profile spirv_1_6 -g -capability spvDescriptorHeapEXT -capability SPV_KHR_untyped_pointers -emit-spirv-directly -fvk-use-entrypoint-name -entry vertMain -entry fragMain -o $@

cmake/CPM.cmake:
	mkdir -p cmake
	wget -O $@ https://github.com/cpm-cmake/CPM.cmake/releases/latest/download/get_cpm.cmake

.PHONY: init build clean debug run compile-shaders install install-resources
