################################################################################
#
# noto-sans-mono
#
################################################################################

NOTO_SANS_MONO_VERSION = ffebf8c1ee449e544955a7e813c54f9b73848eac
NOTO_SANS_MONO_SITE = https://raw.githubusercontent.com/notofonts/noto-fonts/$(NOTO_SANS_MONO_VERSION)/hinted/ttf/NotoSansMono
NOTO_SANS_MONO_SOURCE = NotoSansMono-Regular.ttf
NOTO_SANS_MONO_EXTRA_DOWNLOADS = https://raw.githubusercontent.com/notofonts/noto-fonts/$(NOTO_SANS_MONO_VERSION)/LICENSE
NOTO_SANS_MONO_LICENSE = OFL-1.1
NOTO_SANS_MONO_LICENSE_FILES = LICENSE

define NOTO_SANS_MONO_EXTRACT_CMDS
	cp $(NOTO_SANS_MONO_DL_DIR)/$(NOTO_SANS_MONO_SOURCE) $(@D)/
	cp $(NOTO_SANS_MONO_DL_DIR)/LICENSE $(@D)/
endef

define NOTO_SANS_MONO_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0644 $(@D)/NotoSansMono-Regular.ttf \
		$(TARGET_DIR)/usr/share/fonts/noto/NotoSansMono-Regular.ttf
endef

$(eval $(generic-package))
