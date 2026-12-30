# The arithmetic of memory unit requests (src/console/memory_units/sector_requests.h), built and run on the build machine:
#     make -C tests/memory_units_host        builds build/tests/memory_units_host/memory_units_host and runs it
# It uses the host's clang++ (LLVM 21 from XODK_LLVM, as make/toolchain.mk finds it) and prints a PASS or FAIL line per
# check; the run fails when one fails.

XODK := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../..)
XODK_LLVM ?= /opt/llvm-21.1.8
HOST_CXX ?= $(if $(wildcard $(XODK_LLVM)/bin/clang++),$(XODK_LLVM)/bin/clang++,clang++)
BUILD := $(XODK)/build/tests/memory_units_host

SOURCES := $(XODK)/tests/memory_units_host/main.cpp
HEADERS := $(XODK)/src/console/memory_units/sector_requests.h
FLAGS := -O1 -g -Wall -Wextra -Werror -I$(XODK)/src

.PHONY: all run clean
all: run

$(BUILD)/memory_units_host: $(SOURCES) $(HEADERS) $(lastword $(MAKEFILE_LIST))
	@mkdir -p $(BUILD)
	$(HOST_CXX) -std=c++23 $(FLAGS) $(SOURCES) -o $@

run: $(BUILD)/memory_units_host
	timeout 60 $(BUILD)/memory_units_host

clean:
	rm -rf $(BUILD)
