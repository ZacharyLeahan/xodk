# The names of titles by their IDs: the TitleMeta.xbx parser of the saves module (src/console/saves/title_names.cpp)
# and the XBE certificate's title ID and name (src/title/xbe_names.cpp), built and run on the build machine:
#     make -C tests/title_names_host        builds build/tests/title_names_host/title_names_host and runs it
# It compiles the sources with the host's clang++ (LLVM 21 from XODK_LLVM, as make/toolchain.mk finds it) and prints a
# PASS or FAIL line per check; the run fails when one fails.

XODK := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../..)
XODK_LLVM ?= /opt/llvm-21.1.8
HOST_CXX ?= $(if $(wildcard $(XODK_LLVM)/bin/clang++),$(XODK_LLVM)/bin/clang++,clang++)
BUILD := $(XODK)/build/tests/title_names_host

SOURCES := \
    $(XODK)/src/console/saves/title_names.cpp \
    $(XODK)/src/title/xbe_names.cpp \
    $(XODK)/tests/title_names_host/main.cpp
HEADERS := $(XODK)/src/console/saves/saves.hpp $(XODK)/src/title/title.hpp $(XODK)/src/graphics/image/image.hpp
FLAGS := -std=c++23 -O1 -g -Wall -Wextra -Werror -I$(BUILD)/include

.PHONY: all run clean
all: run

# The public headers where the SDK puts them (<xodk/console/saves.hpp>, <xodk/title/title.hpp> and the
# <xodk/graphics/image.hpp> it includes).
$(BUILD)/include.stamp: $(lastword $(MAKEFILE_LIST))
	@mkdir -p $(BUILD)/include/xodk/console $(BUILD)/include/xodk/title $(BUILD)/include/xodk/graphics
	ln -sf $(XODK)/src/console/saves/saves.hpp $(BUILD)/include/xodk/console/
	ln -sf $(XODK)/src/title/title.hpp $(BUILD)/include/xodk/title/
	ln -sf $(XODK)/src/graphics/image/image.hpp $(BUILD)/include/xodk/graphics/
	touch $@

$(BUILD)/title_names_host: $(SOURCES) $(HEADERS) $(BUILD)/include.stamp $(lastword $(MAKEFILE_LIST))
	@mkdir -p $(@D)
	$(HOST_CXX) $(FLAGS) $(SOURCES) -o $@

run: $(BUILD)/title_names_host
	timeout 60 $(BUILD)/title_names_host

clean:
	rm -rf $(BUILD)
