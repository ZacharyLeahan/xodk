XODK_TITLE := Sound Effects
XODK_TITLE_ID := XK-121
XODK_SOURCES := main.cpp
include ../../../xodk.mk

# The sounds: make_sounds.py synthesises each as a 16-bit PCM WAV file, and the SDK's encoder makes the Xbox ADPCM file from
# it. Both go into the title's sounds folder so that the title can play one against the other; a title of your own ships
# the ADPCM files only. The looping sounds are encoded with --loop, so that no silence is added at the loop point.
ONE_SHOT_SOUNDS := laser coin explosion bell
LOOPING_SOUNDS := engine rain
SOUNDS := $(ONE_SHOT_SOUNDS) $(LOOPING_SOUNDS)
PCM_SOUNDS := $(SOUNDS:%=$(XBOX_DIR)/sounds/pcm/%.wav)
ADPCM_SOUNDS := $(SOUNDS:%=$(XBOX_DIR)/sounds/adpcm/%.wav)
ADPCM_ENCODER := $(XODK)/bin/adpcm_encoder$(XODK_EXE)

all: $(PCM_SOUNDS) $(ADPCM_SOUNDS)
$(ISO): $(PCM_SOUNDS) $(ADPCM_SOUNDS)

$(PCM_SOUNDS): $(XBOX_DIR)/sounds/pcm/%.wav: make_sounds.py
	@mkdir -p $(@D)
	@echo "[ WAV  ] $(@F)"
	$(QUIET)$(XODK_PYTHON) -I make_sounds.py $* $@

$(ADPCM_SOUNDS): $(XBOX_DIR)/sounds/adpcm/%.wav: $(XBOX_DIR)/sounds/pcm/%.wav $(ADPCM_ENCODER) Makefile
	@mkdir -p $(@D)
	@echo "[ ADPCM] $(@F)"
	$(QUIET)$(ADPCM_ENCODER) $(if $(filter $*,$(LOOPING_SOUNDS)),--loop) $< $@
