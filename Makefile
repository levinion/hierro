BUILD_TYPE ?= Release
PROJECT_NAME := $(shell cat build/CMakeCache.txt | grep CMAKE_PROJECT_NAME | cut -d '=' -f 2) 

SHADER_SOURCE_DIR = assets/shaders
SHADER_DIST_DIR = dist/shaders
SHADER_SOURCE_FILES = rect
SHADER_TARGET_FILES = $(patsubst %, $(SHADER_DIST_DIR)/%.spv, $(SHADER_SOURCE_FILES))

run: install
	cd dist && ./hierro

init: CMakeLists.txt cmake/CPM.cmake
	cmake -B build -DCMAKE_BUILD_TYPE=$(BUILD_TYPE)

build: init
	cmake --build build -j $(shell nproc)

clean:
	rm -rf build cache dist

debug:
	make BUILD_TYPE=Debug

install: build compile-shaders install-resources 
	install -Dm 755 -t dist build/hierro

compile-shaders: $(SHADER_TARGET_FILES) 

install-resources:
	rsync -ar --delete assets/models assets/textures dist/

$(SHADER_DIST_DIR)/%.spv: $(SHADER_SOURCE_DIR)/%.slang 
	@mkdir -p $(SHADER_DIST_DIR)
	slangc $< -target spirv -profile spirv_1_4 -emit-spirv-directly -fvk-use-entrypoint-name -entry vertMain -entry fragMain -o $@

cmake/CPM.cmake:
	mkdir -p cmake
	wget -O $@ https://github.com/cpm-cmake/CPM.cmake/releases/latest/download/get_cpm.cmake

.PHONY: init build clean debug run compile-shaders install install-resources
