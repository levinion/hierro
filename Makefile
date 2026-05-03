BUILD_TYPE ?= Release
PROJECT_NAME := $(shell cat build/CMakeCache.txt | grep CMAKE_PROJECT_NAME | cut -d '=' -f 2) 

run: install
	cd dist && ./hierro

init: CMakeLists.txt
	cmake -B build -DCMAKE_BUILD_TYPE=$(BUILD_TYPE)

build: init
	cmake --build build -j

clean:
	rm -rf build cache dist

debug:
	make BUILD_TYPE=Debug

SHADER_CACHE_DIR = cache/shaders
SHADER_SOURCE_DIR = assets/shaders
SHADER_DIST_DIR = dist/shaders
SHADER_SOURCE_FILES = rect
SHADER_TARGET_FILES = $(patsubst %, $(SHADER_DIST_DIR)/%.spv, $(SHADER_SOURCE_FILES))

compile-shaders: $(SHADER_TARGET_FILES)

$(SHADER_DIST_DIR)/%.spv: $(SHADER_SOURCE_DIR)/%.vert $(SHADER_SOURCE_DIR)/%.frag 
	@mkdir -p $(SHADER_CACHE_DIR) $(SHADER_DIST_DIR)
	glslc $(SHADER_SOURCE_DIR)/$*.vert -fentry-point=vertexMain -o $(SHADER_CACHE_DIR)/$*_vert.spv
	glslc $(SHADER_SOURCE_DIR)/$*.frag -fentry-point=fragMain -o $(SHADER_CACHE_DIR)/$*_frag.spv
	spirv-link $(SHADER_CACHE_DIR)/$*_{vert,frag}.spv -o $(SHADER_DIST_DIR)/$*.spv 

install: build compile-shaders
	install -Dm 755 -t dist build/hierro

.PHONY: init build clean debug run compile-shaders
