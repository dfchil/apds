ENJ_BASENAME := apds
ENJ_CFLAGS +=-fms-extensions
ENJ_INJECT_QFONT:=1
ENJ_LDLIBS +=-lsh4zam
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

$(ENJ_BUILDDIR)/code/sfx/sounds.o: $(APDS_SFX_WAVS) $(ENJ_AICAFLOW_DIR)/firmware/aicaflow.drv
$(ENJ_BINDIR)/$(ENJ_BASENAME).elf: $(ENJ_AICAFLOW_DIR)/driver/sh4/libaicaflow_host.a

$(ENJ_AICAFLOW_DIR)/driver/sh4/libaicaflow_host.a:
	$(MAKE) -C $(@D)
