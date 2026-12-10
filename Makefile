#---------------------------------------------------------------------------------
# Browser 3DS
#
# Needs devkitPro with devkitARM, libctru, citro2d and the 3ds-curl portlibs:
#   pacman -S 3ds-dev 3ds-curl 3ds-mbedtls
#---------------------------------------------------------------------------------
ifeq ($(strip $(DEVKITARM)),)
$(error "Please set DEVKITARM in your environment. export DEVKITARM=<path to>devkitARM")
endif

TOPDIR ?= $(CURDIR)
include $(DEVKITARM)/3ds_rules

TARGET      := browser3ds
BUILD       := build
SOURCES     := source
INCLUDES    := source

APP_TITLE       := Browser 3DS
APP_DESCRIPTION := Small text web browser
APP_AUTHOR      := oliverdoesshid

ARCH    := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft

LIBS    := -lcurl -lmbedtls -lmbedx509 -lmbedcrypto -lz -lcitro2d -lcitro3d -lctru -lm
LIBDIRS := $(CTRULIB) $(PORTLIBS)
LIBPATHS := $(foreach dir,$(LIBDIRS),-L$(dir)/lib)
INCLUDEPATHS := $(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
                $(foreach dir,$(LIBDIRS),-I$(dir)/include)

CFLAGS  := -g -Wall -O2 -mword-relocations -fno-strict-aliasing \
           -ffunction-sections $(ARCH) $(INCLUDEPATHS) -D__3DS__
LDFLAGS := -specs=3dsx.specs -g $(ARCH) -Wl,-Map,$(TARGET).map

SRC := $(wildcard $(SOURCES)/*.c)
OBJ := $(patsubst $(SOURCES)/%.c,$(BUILD)/%.o,$(SRC))
ICON := $(firstword $(wildcard icon.png) $(CTRULIB)/default_icon.png)

.PHONY: all clean cia

all: $(TARGET).3dsx $(TARGET).cia

cia: $(TARGET).cia

$(BUILD):
	@mkdir -p $(BUILD)

$(BUILD)/%.o: $(SOURCES)/%.c $(wildcard $(SOURCES)/*.h) | $(BUILD)
	@echo $(notdir $<)
	@$(CC) $(CFLAGS) -c $< -o $@

$(TARGET).elf: $(OBJ)
	@echo linking $(notdir $@)
	@$(CC) $(LDFLAGS) $(OBJ) $(LIBPATHS) $(LIBS) -o $@

$(TARGET).smdh: $(ICON)
	smdhtool --create "$(APP_TITLE)" "$(APP_DESCRIPTION)" "$(APP_AUTHOR)" $(ICON) $@

$(TARGET).3dsx: $(TARGET).elf $(TARGET).smdh
	3dsxtool $< $@ --smdh=$(TARGET).smdh
	@echo built ... $(notdir $@)

# Banner art for the Home Menu tile. It needs bannertool on the PATH:
# https://github.com/diasurgical/bannertool/releases (put bannertool.exe in
# the same tools/bin folder as makerom). Without bannertool the .cia builds
# with no banner. The cia is unsigned, so the console needs a signature
# patch (Luma3DS) to install it.
BANNERTOOL := $(shell command -v bannertool 2>/dev/null)
BANNERBNR := $(BUILD)/banner.bnr
BANNERDEP :=
BANNERFLAG :=
ifdef BANNERTOOL
BANNERDEP := $(BANNERBNR)
BANNERFLAG := -banner $(BANNERBNR)
$(BANNERBNR): resources/banner.png resources/banner.wav | $(BUILD)
	@echo $(notdir $@)
	@bannertool makebanner -i resources/banner.png -a resources/banner.wav -o $@
endif

$(TARGET).cia: $(TARGET).elf $(TARGET).smdh resources/cia.rsf $(BANNERDEP)
	@if command -v makerom >/dev/null 2>&1; then \
		if [ -z "$(BANNERTOOL)" ]; then echo "bannertool not found: no banner in $(notdir $@)"; fi; \
		makerom -f cia -o $@ -rsf resources/cia.rsf -target t -exefslogo \
			-elf $(TARGET).elf -icon $(TARGET).smdh $(BANNERFLAG) && echo built ... $(notdir $@); \
	else \
		echo "makerom not found: skipped $(notdir $@) (see README)"; \
	fi

clean:
	@rm -rf $(BUILD) $(TARGET).elf $(TARGET).3dsx $(TARGET).smdh $(TARGET).cia $(TARGET).map
