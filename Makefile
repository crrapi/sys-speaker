# make / make dist / make preview / make clean

VERSION := 1.0.0
export VERSION

TID     := 4200000000005350
OUT     := out
STAGE   := $(OUT)/sd
ZIP     := $(OUT)/sys-speaker-$(VERSION).zip
FONT    ?= /System/Library/Fonts/SFNS.ttf

.PHONY: all sysmodule app dist preview clean

all: sysmodule app

sysmodule:
	@$(MAKE) -C sysmodule

app:
	@$(MAKE) -C app

dist: all
	@rm -rf $(STAGE) $(ZIP)
	@mkdir -p $(STAGE)/atmosphere/contents/$(TID)/flags $(STAGE)/config/sys-speaker $(STAGE)/switch/sys-speaker
	@cp sysmodule/sys-speaker.nsp $(STAGE)/atmosphere/contents/$(TID)/exefs.nsp
	@cp dist/atmosphere/contents/$(TID)/toolbox.json $(STAGE)/atmosphere/contents/$(TID)/
	@touch $(STAGE)/atmosphere/contents/$(TID)/flags/boot2.flag
	@cp dist/config/sys-speaker/config.ini $(STAGE)/config/sys-speaker/
	@cp app/sys-speaker.nro $(STAGE)/switch/sys-speaker/
	@cd $(STAGE) && zip -qrX ../$(notdir $(ZIP)) atmosphere config switch
	@echo "built $(ZIP)"

preview:
	@mkdir -p app/build-preview docs/screenshots
	@cc -O2 -std=gnu11 -Wall -Wextra -Iapp/source -Iapp/source/render -Icommon \
		-o app/build-preview/preview app/tools/preview.c app/source/ui.c common/config.c \
		app/source/render/gfx.c app/source/render/font.c app/source/render/stb_impl.c -lm
	@cd app && ./build-preview/preview $(FONT) ../docs/screenshots

clean:
	@$(MAKE) -C sysmodule clean
	@$(MAKE) -C app clean
	@rm -rf $(OUT) app/build-preview
