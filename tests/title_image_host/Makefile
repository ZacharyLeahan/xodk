# The title image and the save image of a title (XODK_TITLE_IMAGE, XODK_SAVE_IMAGE in xodk.mk), on the build machine:
# tools/title_image's file for known pictures, cxbe's two sections in an XBE made from a small EXE written here, and
# the title module's readers (src/title/xbe_images.cpp):
#     make -C tests/title_image_host        builds build/tests/title_image_host/ and runs title_image_host
# It compiles the test, the tool and cxbe with the host's clang++ (LLVM 21 from XODK_LLVM, as make/toolchain.mk finds
# it), with the public headers as the SDK ships them, and prints a PASS or FAIL line per check; the run fails when one
# fails.

XODK := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../..)
XODK_LLVM ?= /opt/llvm-21.1.8
HOST_CXX ?= $(if $(wildcard $(XODK_LLVM)/bin/clang++),$(XODK_LLVM)/bin/clang++,clang++)
BUILD := $(XODK)/build/tests/title_image_host
IMAGE := $(XODK)/src/graphics/image

COMPRESSOR_SOURCES := $(addprefix $(IMAGE)/,block_compression.cpp compressed_images.cpp)
SOURCES := $(XODK)/src/title/xbe_images.cpp $(XODK)/tests/title_image_host/main.cpp
TOOL_SOURCES := $(COMPRESSOR_SOURCES) $(XODK)/tools/title_image/main.cpp
CXBE_SOURCES := $(wildcard $(XODK)/tools/cxbe/*.cpp)
HEADERS := $(IMAGE)/image.hpp $(IMAGE)/image_private.h $(XODK)/src/title/title.hpp $(XODK)/src/title/image_file_format.h \
    $(XODK)/src/title/xbe_sections.h
# The public headers as the SDK ships them (staged by `make headers` in the source tree), the private ones from src.
STAGED_INCLUDE := $(XODK)/build/sdk/xodk/include
FLAGS := -std=c++23 -O1 -g -Wall -Wextra -Werror -I$(STAGED_INCLUDE) -I$(XODK)/src -isystem $(XODK)/third_party/stb \
    -isystem $(XODK)/third_party/stb/deprecated
DEFAULT_PICTURE := $(XODK)/sdk/share/images/default_title_image.png

.PHONY: all run clean
all: run

$(BUILD)/title_image_host: $(SOURCES) $(HEADERS) $(lastword $(MAKEFILE_LIST))
	$(MAKE) --no-print-directory -C $(XODK) headers
	@mkdir -p $(@D)
	$(HOST_CXX) $(FLAGS) $(SOURCES) -o $@

# The tool as tools/tools.mk builds it, with this test's warnings.
$(BUILD)/title_image: $(TOOL_SOURCES) $(HEADERS) $(lastword $(MAKEFILE_LIST))
	$(MAKE) --no-print-directory -C $(XODK) headers
	@mkdir -p $(@D)
	$(HOST_CXX) $(FLAGS) $(TOOL_SOURCES) -o $@

# cxbe as tools/tools.mk builds it.
$(BUILD)/cxbe: $(CXBE_SOURCES) $(wildcard $(XODK)/tools/cxbe/*.h) $(lastword $(MAKEFILE_LIST))
	@mkdir -p $(@D)
	$(HOST_CXX) -O2 $(CXBE_SOURCES) -o $@

run: $(BUILD)/title_image_host $(BUILD)/title_image $(BUILD)/cxbe
	timeout 120 $(BUILD)/title_image_host $(BUILD)/title_image $(BUILD)/cxbe $(DEFAULT_PICTURE)

clean:
	rm -rf $(BUILD)
