ENJ_BASENAME := apds
ENJ_CFLAGS +=-fms-extensions
ENJ_INJECT_QFONT:=1
ifeq ($(ENJ_TARGET),pc-endjinn)
# pc-enDjinn (the Mac or Linux desktop): sh4zam's software back-end, built
# with cmake -S $(SHZ_HOST) -B $(SHZ_HOST)/build-host -DSHZ_BACKEND=SW, and
# AICAflow's real firmware on its software AICA (driver/host/host.mk). The
# intro needs a pc-enDjinn with the PVR's fog table and secondary
# accumulation buffer. APDS_DEFS=-DAPDS_INTRO_SHOTS adds the intro's frame
# dumps (APDS_SHOTS, see intro.c).
APDS_OBJDIR := build/pc-endjinn
SHZ_HOST ?= $(HOME)/projects/dreamcast/sh4zam-latest
ENJ_HOST_APP_CPPFLAGS += -fms-extensions -I$(SHZ_HOST)/include $(APDS_DEFS)
ENJ_LDFLAGS += $(SHZ_HOST)/build-host/libsh4zam.a
include $(CURDIR)/AICAflow/driver/host/host.mk
else
APDS_OBJDIR := $(ENJ_BUILDDIR)
# sh4zam: a newer build than the installed port when SHZ_HOME names one
# (its include/ and build/libsh4zam.a), else the port.
SHZ_HOME ?= $(HOME)/projects/dreamcast/sh4zam-latest
ifneq ($(wildcard $(SHZ_HOME)/build/libsh4zam.a),)
ENJ_CFLAGS += -I$(SHZ_HOME)/include
# Its memcpy, memset and memmove replace the C library's across the whole
# program (KOS, enDjinn and AICAflow too): -u pulls them from the archive,
# --defsym sends every call there.
ENJ_LDLIBS += -Wl,-u,_shz_memcpy,-u,_shz_memset,-u,_shz_memmove $(SHZ_HOME)/build/libsh4zam.a \
	-Wl,--defsym=_memcpy=_shz_memcpy,--defsym=_memset=_shz_memset,--defsym=_memmove=_shz_memmove
else
ENJ_LDLIBS +=-lsh4zam
endif
endif
ENJ_FSAA=1

# Sound runs on AICAflow, the submodule: enDjinn adds its headers and links
# its host library (base_link.mk). After updating the submodule, rebuild that
# with make -C AICAflow/driver/sh4.
ENJ_AICAFLOW_DIR := $(CURDIR)/AICAflow

# The effects, name:source:rate in Hz. ffmpeg makes each a 16-bit mono WAV in
# build/sfx, which code/sfx/sounds.c embeds. A one-shot holds at most 65535
# frames (the AICA's loop end is 16 bits): children_yay, 2.1 s, at 22050 Hz.
APDS_SFX := launch:launch.wav:44100 thudd:thudd.wav:44100 \
	children_yay:children_yay.wav:22050 yay_subdued:yay_subdued.mp3:44100 \
	sarcastic:sarcastic.mp3:44100
APDS_SFX_SRC_DIR := assets/aicaflow
APDS_SFX_FIELD = $(word $(2),$(subst :, ,$(1)))
APDS_SFX_WAVS := $(foreach s,$(APDS_SFX),$(ENJ_BUILDDIR)/sfx/$(call APDS_SFX_FIELD,$(s),1).wav)

define APDS_SFX_RULE
$(ENJ_BUILDDIR)/sfx/$(1).wav: $(APDS_SFX_SRC_DIR)/$(2)
	@mkdir -p $$(@D)
	ffmpeg -v error -y -i $$< -ac 1 -ar $(3) -c:a pcm_s16le -map_metadata -1 \
		-fflags +bitexact -flags:a +bitexact $$@
endef
$(foreach s,$(APDS_SFX),$(eval $(call APDS_SFX_RULE,$(call APDS_SFX_FIELD,$(s),1),$(call APDS_SFX_FIELD,$(s),2),$(call APDS_SFX_FIELD,$(s),3))))

$(APDS_OBJDIR)/code/sfx/sounds.o: $(APDS_SFX_WAVS) $(ENJ_AICAFLOW_DIR)/firmware/aicaflow.drv
$(ENJ_BINDIR)/$(ENJ_BASENAME).elf: $(ENJ_AICAFLOW_DIR)/driver/sh4/libaicaflow_host.a

$(ENJ_AICAFLOW_DIR)/driver/sh4/libaicaflow_host.a:
	$(MAKE) -C $(@D)

# The intro's music: AICAflow sunrise player files (AFB, AFX), copied into
# build/intro, which code/modes/intro.c embeds with its fine visualisation
# (build/intro/sunrise.afv, made by build/tools/afv_fine from the AFX).
# The final sunrise (the console-approved render, with the sunrise
# player's hall reverb, hall.h) lives in assets/intro; point
# APDS_INTRO_MUSIC at another folder of sunrise.afb + sunrise.afx (+ hall.h)
# to try another.
APDS_INTRO_MUSIC ?= assets/intro
# A folder with a hall.h brings its own reverb (sunrise_hall_program).
# The copies are refreshed whenever the folder's files differ, so pointing
# APDS_INTRO_MUSIC elsewhere takes effect even with older files. The fine
# visualisation is made from the folder's AFX.
APDS_INTRO_HALL := $(wildcard $(APDS_INTRO_MUSIC)/hall.h)
APDS_INTRO_FILES := $(ENJ_BUILDDIR)/intro/sunrise.afb $(ENJ_BUILDDIR)/intro/sunrise.afx \
	$(ENJ_BUILDDIR)/intro/sunrise.afv
ifneq ($(APDS_INTRO_HALL),)
APDS_INTRO_FILES += $(ENJ_BUILDDIR)/intro/hall.h
$(APDS_OBJDIR)/code/modes/intro.o: DEFINES += -DINTRO_DSP_HALL -I$(ENJ_BUILDDIR)/intro
endif
# A folder with a sunrise.swp holds a song in two parts (AICAflow bank
# slots, ABI 17): the AFB is the core bank, sunrise.a.afb serves slot 1 up to
# the swap (sunrise.swp: song ms), sunrise.b.afb slot 2 after it.
APDS_INTRO_SWAP := $(wildcard $(APDS_INTRO_MUSIC)/sunrise.swp)
ifneq ($(APDS_INTRO_SWAP),)
APDS_INTRO_FILES += $(ENJ_BUILDDIR)/intro/sunrise.a.afb $(ENJ_BUILDDIR)/intro/sunrise.b.afb
$(APDS_OBJDIR)/code/modes/intro.o: DEFINES += -DINTRO_SWAP_MS=$(strip $(shell cat $(APDS_INTRO_SWAP)))
endif
$(ENJ_BUILDDIR)/intro/sunrise.afb $(ENJ_BUILDDIR)/intro/sunrise.afx \
		$(ENJ_BUILDDIR)/intro/sunrise.a.afb $(ENJ_BUILDDIR)/intro/sunrise.b.afb: \
		$(ENJ_BUILDDIR)/intro/%: $(APDS_INTRO_MUSIC)/% FORCE
	@mkdir -p $(@D)
	@cmp -s $< $@ || cp $< $@
ifneq ($(APDS_INTRO_HALL),)
$(ENJ_BUILDDIR)/intro/hall.h: $(APDS_INTRO_HALL) FORCE
	@mkdir -p $(@D)
	@cmp -s $< $@ || cp $< $@
endif
$(ENJ_BUILDDIR)/intro/sunrise.afv: $(ENJ_BUILDDIR)/intro/sunrise.afx build/tools/afv_fine
	build/tools/afv_fine $< $@ 128
$(APDS_OBJDIR)/code/modes/intro.o: $(APDS_INTRO_FILES)
.PHONY: FORCE
FORCE:

# Developer switches: APDS_DEFS=-DAPDS_INTRO_EXIT ends the program after the
# intro (console runs), -DAPDS_NO_INTRO starts with the game.
ENJ_CFLAGS += $(APDS_DEFS)

build/tools/afv_fine: tools/afv_fine.c $(ENJ_AICAFLOW_DIR)/driver/format/src/codec.c
	@mkdir -p $(@D)
	gcc -O2 -std=gnu11 -Wall -I$(ENJ_AICAFLOW_DIR)/driver/format/include \
		-I$(ENJ_AICAFLOW_DIR)/driver/include $^ -lm -o $@

# The intro builds with -O2 whatever OPTLEVEL the rest has (it is after
# enDjinn's -O$(OPTLEVEL) in DEFINES, so it wins).
$(APDS_OBJDIR)/code/modes/intro.o: DEFINES += -O2 -DNDEBUG
