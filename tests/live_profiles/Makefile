# The Live profiles test's title: on a console or in xemu, deploy build/xbox/ and read the debug output. It uses the
# public API alone, against the online service the console's network settings lead to.
# It creates an account at that service and writes to the console: the machine's account in the configuration sector,
# a user's account slot (freed again at the end), the ticket files under E:\CACHE and the console's clock may change.
# Use a console whose accounts and clock may change, and a service on which test accounts may be made.
#
# What it creates and recovers is read from live_profiles.ini beside the XBE, which is not in the repository: copy
# live_profiles.ini.example to live_profiles.ini and fill it in before building.
XODK_TITLE := Live profiles test
XODK_TITLE_ID := XO-987
XODK_TITLE_VERSION := 3
XODK_SOURCES := main.cpp
# The file with a service's public key that live_profiles.ini names goes along too: neither is in the repository.
XODK_DISC_FILES := $(wildcard live_profiles.ini) $(wildcard *.pem) $(wildcard *.der)

# The DNS server that answers the names of the service's servers, when it is not one the console's network settings
# name: the network is then started with the console's settings and this server. xemu's guest sees the PC as 10.0.2.2.
# Empty: the console's own DNS servers, as a title signs in.
LIVE_PROFILES_DNS ?=
XODK_CXXFLAGS_EXTRA += -DLIVE_PROFILES_DNS='"$(LIVE_PROFILES_DNS)"'

include ../console_test.mk
