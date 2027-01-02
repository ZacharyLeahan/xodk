# The Xbox ADPCM encoder (tools/adpcm_encoder), built and run on the build machine:
#     make -C tests/adpcm_encoder_host        builds the encoder and the test in build/tests/adpcm_encoder_host and runs them
# It compiles them with the host's clang++ (LLVM 21 from XODK_LLVM, as make/toolchain.mk finds it) and prints a PASS or
# FAIL line per check; the run fails when one fails.

XODK := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../..)
XODK_LLVM ?= /opt/llvm-21.1.8
HOST_CXX ?= $(if $(wildcard $(XODK_LLVM)/bin/clang++),$(XODK_LLVM)/bin/clang++,clang++)
BUILD := $(XODK)/build/tests/adpcm_encoder_host
ENCODER := $(XODK)/tools/adpcm_encoder

HEADERS := $(ENCODER)/xbox_adpcm.h
FLAGS := -std=c++23 -O2 -g -Wall -Wextra -Werror -I$(ENCODER)

.PHONY: all run clean
all: run

$(BUILD)/adpcm_encoder_host: $(XODK)/tests/adpcm_encoder_host/main.cpp $(ENCODER)/xbox_adpcm.cpp $(HEADERS) $(lastword $(MAKEFILE_LIST))
	@mkdir -p $(@D)
	$(HOST_CXX) $(FLAGS) $(filter %.cpp,$^) -o $@

# The encoder as tools/tools.mk builds it, with this test's warnings.
$(BUILD)/adpcm_encoder: $(ENCODER)/main.cpp $(ENCODER)/xbox_adpcm.cpp $(HEADERS) $(lastword $(MAKEFILE_LIST))
	@mkdir -p $(@D)
	$(HOST_CXX) $(FLAGS) $(filter %.cpp,$^) -o $@

run: $(BUILD)/adpcm_encoder_host $(BUILD)/adpcm_encoder
	cd $(BUILD) && timeout 120 $(BUILD)/adpcm_encoder_host $(BUILD)/adpcm_encoder

clean:
	rm -rf $(BUILD)
