XODK_TITLE := XODK Dash
XODK_TITLE_ID := XK-100
XODK_SOURCES := main.cpp activity.cpp address_settings.cpp console_status.cpp debugger_line.cpp extension_text.cpp extensions.cpp dash_settings.cpp \
    dash_settings_text.cpp disk_transfers.cpp file_system.cpp ftp_server.cpp live_friends.cpp live_inbox.cpp live_messages.cpp live_profiles.cpp live_registration.cpp \
    live_services.cpp profile_creation.cpp profile_recovery.cpp screen.cpp extension_settings.cpp title_list.cpp title_tree.cpp titles.cpp console_registration.cpp \
    console_registration_call.cpp
# Mozilla's certificate authorities inside the XBE, as its section ca_bundle, which the kernel never loads: a service's
# web registration is asked only over a connection whose certificate verifies against them, and the dash reads the
# list from its own XBE for the time of that call (console_registration_call.cpp). The dash stays one file.
XODK_XBE_FILES := ca_bundle=../../share/certificates/mozilla_ca_bundle.pem
# The logo (PNG files the source tree's make dash_logo draws) and the font (the SDK's share/fonts/vegur_regular.otf) are
# built into the XBE with #embed (C23, which clang takes in C++ as an extension).
XODK_CXXFLAGS_EXTRA := -Wno-c23-extensions --embed-dir=../../share/fonts
# The version the dash shows is the XODK release it is built from: XODK's make dash passes it (make package
# VERSION=X.Y.Z, else git describe of the tree), else "dev". It goes into build/generated/dash_version.hpp, written only
# when it changes, so a new version rebuilds what includes it.
XODK_DASH_VERSION ?= dev
DASH_GENERATED := $(abspath $(or $(XODK_BUILD_DIR),build))/generated
$(shell mkdir -p '$(DASH_GENERATED)' && printf '#define XODK_DASH_VERSION "%s"\n' '$(XODK_DASH_VERSION)' > '$(DASH_GENERATED)/dash_version.new' \
    && { cmp -s '$(DASH_GENERATED)/dash_version.new' '$(DASH_GENERATED)/dash_version.hpp' || cp '$(DASH_GENERATED)/dash_version.new' '$(DASH_GENERATED)/dash_version.hpp'; } \
    && rm -f '$(DASH_GENERATED)/dash_version.new')
XODK_CXXFLAGS_EXTRA += -I$(DASH_GENERATED)
# The settings file goes beside the XBE (D:\xodk_dash.ini).
XODK_DISC_FILES := xodk_dash.ini
include ../../xodk.mk
