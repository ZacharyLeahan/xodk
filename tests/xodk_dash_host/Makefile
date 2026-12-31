# XODK Dash's settings-file editing, debugger line, title folders, Live services and title list
# (sdk/tools/xodk_dash/extension_settings.cpp, debugger_line.cpp, dash_settings_text.cpp, live_friends.cpp, live_messages.cpp,
# live_profiles.cpp, live_registration.cpp, live_services.cpp, profile_creation.cpp, profile_recovery.cpp, title_list.cpp, on XODK's INI documents from
# src/runtime/files), built and
# run on the build machine:
#     make -C tests/xodk_dash_host        builds build/tests/xodk_dash_host/xodk_dash_host and runs it
# It compiles the sources with the host's clang++ (LLVM 21 from XODK_LLVM, as make/toolchain.mk finds it) and prints a
# PASS or FAIL line per check; the run fails when one fails.

XODK := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../..)
XODK_LLVM ?= /opt/llvm-21.1.8
HOST_CXX ?= $(if $(wildcard $(XODK_LLVM)/bin/clang++),$(XODK_LLVM)/bin/clang++,clang++)
HOST_CC ?= $(if $(wildcard $(XODK_LLVM)/bin/clang),$(XODK_LLVM)/bin/clang,clang)
# The same switches as make/yyjson.mk.
YYJSON_FLAGS := -isystem $(XODK)/third_party/yyjson/src -DYYJSON_DISABLE_INCR_READER=1 -DYYJSON_DISABLE_FILE=1
BUILD := $(XODK)/build/tests/xodk_dash_host

FILES := $(XODK)/src/runtime/files
SOURCES := \
    $(FILES)/safe_save/safe_save.cpp \
    $(FILES)/ini/ini.cpp \
    $(FILES)/json/json.cpp \
    $(XODK)/sdk/tools/xodk_dash/console_registration.cpp \
    $(XODK)/sdk/tools/xodk_dash/extension_settings.cpp \
    $(XODK)/sdk/tools/xodk_dash/debugger_line.cpp \
    $(XODK)/sdk/tools/xodk_dash/extension_text.cpp \
    $(XODK)/sdk/tools/xodk_dash/dash_settings_text.cpp \
    $(XODK)/sdk/tools/xodk_dash/live_friends.cpp \
    $(XODK)/sdk/tools/xodk_dash/live_messages.cpp \
    $(XODK)/sdk/tools/xodk_dash/live_profiles.cpp \
    $(XODK)/sdk/tools/xodk_dash/live_registration.cpp \
    $(XODK)/sdk/tools/xodk_dash/live_services.cpp \
    $(XODK)/sdk/tools/xodk_dash/profile_creation.cpp \
    $(XODK)/sdk/tools/xodk_dash/profile_recovery.cpp \
    $(XODK)/sdk/tools/xodk_dash/title_list.cpp \
    $(XODK)/sdk/tools/xodk_dash/title_tree.cpp \
    $(XODK)/tests/xodk_dash_host/main.cpp
HEADERS := $(XODK)/sdk/tools/xodk_dash/extension_settings.hpp $(FILES)/ini/ini.hpp $(FILES)/safe_save/safe_save.hpp $(XODK)/sdk/tools/xodk_dash/debugger_line.hpp \
    $(XODK)/sdk/tools/xodk_dash/extension_text.hpp $(XODK)/sdk/tools/xodk_dash/extensions.hpp \
    $(XODK)/sdk/tools/xodk_dash/dash_settings.hpp $(XODK)/sdk/tools/xodk_dash/live_services.hpp \
    $(XODK)/sdk/tools/xodk_dash/live_friends.hpp $(XODK)/sdk/tools/xodk_dash/live_messages.hpp $(XODK)/sdk/tools/xodk_dash/live_profiles.hpp \
    $(XODK)/sdk/tools/xodk_dash/titles.hpp $(XODK)/sdk/tools/xodk_dash/title_tree.hpp $(XODK)/sdk/tools/xodk_dash/profile_creation.hpp $(XODK)/src/live/live.hpp \
    $(XODK)/src/live/registration.hpp $(XODK)/sdk/tools/xodk_dash/console_registration.hpp $(FILES)/json/json.hpp
FLAGS := -std=c++23 -O1 -g -Wall -Wextra -Werror -I$(XODK)/sdk/tools/xodk_dash -I$(XODK)/src -I$(BUILD)/include $(YYJSON_FLAGS)

.PHONY: all run clean
all: run

# The INI and safe save headers where the SDK puts them (<xodk/runtime/files/ini.hpp>, ...), and the Live headers whose
# results and credentials cases the dash's texts are made for (their types alone: nothing of Live is linked).
$(BUILD)/include.stamp: $(lastword $(MAKEFILE_LIST))
	@mkdir -p $(BUILD)/include/xodk/runtime/files
	ln -sf $(FILES)/ini/ini.hpp $(FILES)/safe_save/safe_save.hpp $(FILES)/json/json.hpp $(BUILD)/include/xodk/runtime/files/
	@mkdir -p $(BUILD)/include/xodk/live $(BUILD)/include/xodk/network
	ln -sf $(XODK)/src/live/live.hpp $(XODK)/src/live/registration.hpp $(BUILD)/include/xodk/live/
	ln -sf $(XODK)/src/network/network.hpp $(BUILD)/include/xodk/network/
	touch $@

$(BUILD)/yyjson.o: $(XODK)/third_party/yyjson/src/yyjson.c $(lastword $(MAKEFILE_LIST))
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O1 -g $(YYJSON_FLAGS) -c $< -o $@

$(BUILD)/xodk_dash_host: $(SOURCES) $(HEADERS) $(BUILD)/yyjson.o $(BUILD)/include.stamp $(lastword $(MAKEFILE_LIST))
	@mkdir -p $(@D)
	$(HOST_CXX) $(FLAGS) $(SOURCES) $(BUILD)/yyjson.o -o $@

run: $(BUILD)/xodk_dash_host
	timeout 60 $(BUILD)/xodk_dash_host

clean:
	rm -rf $(BUILD)
