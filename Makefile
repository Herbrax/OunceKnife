#---------------------------------------------------------------------------------
.SUFFIXES:
#---------------------------------------------------------------------------------
# OunceKnife — Switch 2 homebrew (libnx + libounce / ounce-devkit)
#---------------------------------------------------------------------------------

ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment. export DEVKITPRO=<path to>/devkitpro")
endif

TOPDIR ?= $(CURDIR)
include $(DEVKITPRO)/libounce/switch2_rules

TARGET      := OunceKnife
BUILD       := build
SOURCES     := source
DATA        := data
INCLUDES    := include vendor/stb

APP_TITLE   := OunceKnife
APP_AUTHOR  := Herbrax
APP_VERSION := 1.0.0

ARCH        := $(SWITCH2_CPU) -mtp=soft -fPIE

CFLAGS      := -g -Wall -Wextra -O2 -ffunction-sections -fdata-sections \
               -Wno-unused-parameter $(ARCH) $(DEFINES)
CFLAGS      += $(INCLUDE) -D__SWITCH__ -D__SWITCH2__

CXXFLAGS    := $(CFLAGS) -std=gnu++17 -fno-rtti -fno-exceptions

ASFLAGS     := -g $(ARCH)
LDFLAGS     = -specs=$(LIBNX)/switch.specs -g $(ARCH) -Wl,-Map,$(notdir $*.map)

LIBS        := -lnx
LIBDIRS     := $(PORTLIBS) $(LIBNX)

ifneq ($(BUILD),$(notdir $(CURDIR)))

export OUTPUT   := $(CURDIR)/$(TARGET)
export TOPDIR   := $(CURDIR)

export VPATH    := $(foreach dir,$(SOURCES),$(CURDIR)/$(dir)) \
                   $(foreach dir,$(DATA),$(CURDIR)/$(dir))

export DEPSDIR  := $(CURDIR)/$(BUILD)

CFILES      := $(sort $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c))) fonts_data.c preload_data.c titles_data.c logos_data.c)
CPPFILES    := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp)))
SFILES      := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.s)))
BINFILES    := $(foreach dir,$(DATA),$(notdir $(wildcard $(dir)/*.*)))

ifeq ($(strip $(CPPFILES)),)
    export LD := $(CC)
else
    export LD := $(CXX)
endif

export OFILES_BIN := $(addsuffix .o,$(BINFILES))
export OFILES_SRC := $(CPPFILES:.cpp=.o) $(CFILES:.c=.o) $(SFILES:.s=.o)
export OFILES     := $(OFILES_BIN) $(OFILES_SRC)
export HFILES_BIN := $(addsuffix .h,$(subst .,_,$(BINFILES)))

export INCLUDE  := $(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
                   $(foreach dir,$(LIBDIRS),-I$(dir)/include) \
                   -I$(CURDIR)/$(BUILD)

export LIBPATHS := $(foreach dir,$(LIBDIRS),-L$(dir)/lib)

ifeq ($(strip $(ICON)),)
    icons := $(wildcard *.jpg)
    ifneq (,$(findstring $(TARGET).jpg,$(icons)))
        export APP_ICON := $(TOPDIR)/$(TARGET).jpg
    else
        ifneq (,$(findstring icon.jpg,$(icons)))
            export APP_ICON := $(TOPDIR)/icon.jpg
        endif
    endif
else
    export APP_ICON := $(TOPDIR)/$(ICON)
endif

ifeq ($(strip $(NO_ICON)),)
    export NROFLAGS += --icon=$(APP_ICON)
endif

ifeq ($(strip $(NO_NACP)),)
    export NROFLAGS += --nacp=$(CURDIR)/$(TARGET).nacp
endif

.PHONY: $(BUILD) clean all deps

FONTS_DATA   := $(CURDIR)/source/fonts_data.c
PRELOAD_DATA := $(CURDIR)/source/preload_data.c
TITLES_DATA  := $(CURDIR)/source/titles_data.c
LOGOS_DATA   := $(CURDIR)/source/logos_data.c
ICON_JPG     := $(CURDIR)/OunceKnife.jpg
LOGOS_SRC    := $(wildcard $(CURDIR)/assets/logos/*.png)
TITLES_SRC   := $(CURDIR)/assets/titles.tsv
PRELOAD_SRC  := $(wildcard $(CURDIR)/payloads/*.md)

all: $(BUILD)

deps: $(FONTS_DATA) $(PRELOAD_DATA) $(TITLES_DATA) $(LOGOS_DATA) $(ICON_JPG)

$(FONTS_DATA): $(wildcard $(CURDIR)/assets/fonts/*.ttf) $(CURDIR)/tools/gen_fonts.py
	python3 $(CURDIR)/tools/gen_fonts.py

$(PRELOAD_DATA): $(PRELOAD_SRC) $(CURDIR)/tools/gen_preload.py
	python3 $(CURDIR)/tools/gen_preload.py

$(TITLES_DATA): $(TITLES_SRC) $(CURDIR)/tools/gen_titles.py
	python3 $(CURDIR)/tools/gen_titles.py

$(LOGOS_DATA): $(LOGOS_SRC) $(CURDIR)/tools/gen_logos.py
	python3 $(CURDIR)/tools/gen_logos.py

$(ICON_JPG): $(CURDIR)/assets/logos/ounceknife.jpg $(CURDIR)/tools/gen_icon.py
	python3 $(CURDIR)/tools/gen_icon.py

$(BUILD): deps
	@[ -d $@ ] || mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

dist: $(BUILD)
	@rm -rf dist/switch/OunceKnife
	@mkdir -p dist/switch/OunceKnife
	@cp $(TARGET).nro dist/switch/
	@cp payloads/*.md dist/switch/OunceKnife/ 2>/dev/null || true
	@echo "SD layout ready in dist/switch"

clean:
	@echo clean ...
	@rm -fr $(BUILD) $(TARGET).nro $(TARGET).nacp $(TARGET).elf source/fonts_data.c source/preload_data.c include/preload_data.h source/titles_data.c include/titles_data.h source/logos_data.c include/logos_data.h

else
.PHONY: all

DEPENDS := $(OFILES:.o=.d)

all: $(OUTPUT).nro

ifeq ($(strip $(NO_NACP)),)
$(OUTPUT).nro : $(OUTPUT).elf $(OUTPUT).nacp
else
$(OUTPUT).nro : $(OUTPUT).elf
endif
ifneq (,$(APP_ICON))
$(OUTPUT).nro : $(APP_ICON)
endif

$(OUTPUT).elf : $(OFILES)

$(OFILES_SRC) : $(HFILES_BIN)

-include $(DEPENDS)

endif
