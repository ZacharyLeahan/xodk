# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2027 XODK contributors

XODK := $(abspath ../..)
BUILD := $(XODK)/build/tests/$(notdir $(CURDIR))
HOST_CXX ?= clang++
XODK_PYTHON ?= python3

.PHONY: all run
all: run
run:
	@mkdir -p $(BUILD)
	$(XODK_PYTHON) -I extract.py $(BUILD)/methods.inc
	$(HOST_CXX) -std=c++23 -O2 -Wall -Wextra -Werror -I$(BUILD) main.cpp -o $(BUILD)/check
	timeout 30 $(BUILD)/check
