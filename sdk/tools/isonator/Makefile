# XODK isonator's launcher: built inside the SDK by XODK's make isonator into tools/isonator/isonator_launcher.xbe, the
# template `xodk isonator` stamps with each title's certificate and puts beside its image.
XODK_TITLE := XODK isonator launcher
XODK_TITLE_ID := FFFF0002
# No picture of its own: `xodk isonator` gives each launcher its title's.
XODK_TITLE_IMAGE := none
XODK_SOURCES := main.cpp
include ../../xodk.mk

# A launcher carries its title's ID, so the folders E:\UDATA\<ID> and E:\TDATA\<ID> it would get are the title's own:
# the launcher must never write there (the saves module would put the launcher's TitleMeta.xbx and pictures in place of
# the title's). The build fails when the saves module is linked into it.
all: launcher_without_saves
.PHONY: launcher_without_saves
launcher_without_saves: $(BUILD)/main.exe
	$(QUIET)if $(NM) $< | grep -q 'PrepareTitleFolder'; then \
	    echo "isonator launcher: the saves module is linked in; the launcher must not write into its title's saved data" >&2; exit 1; fi
