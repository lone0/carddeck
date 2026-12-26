################################################################################
#
# iosevka-term
#
################################################################################

IOSEVKA_TERM_VERSION = 34.9.2
IOSEVKA_TERM_SITE = https://github.com/be5invis/Iosevka/releases/download/v$(IOSEVKA_TERM_VERSION)
IOSEVKA_TERM_SOURCE = PkgTTF-IosevkaTerm-$(IOSEVKA_TERM_VERSION).zip
IOSEVKA_TERM_EXTRA_DOWNLOADS = https://raw.githubusercontent.com/be5invis/Iosevka/v$(IOSEVKA_TERM_VERSION)/LICENSE.md
IOSEVKA_TERM_LICENSE = OFL-1.1
IOSEVKA_TERM_LICENSE_FILES = LICENSE.md

define IOSEVKA_TERM_EXTRACT_CMDS
	$(UNZIP) -d $(@D) $(IOSEVKA_TERM_DL_DIR)/$(IOSEVKA_TERM_SOURCE) \
		IosevkaTerm-Regular.ttf IosevkaTerm-Bold.ttf \
		IosevkaTerm-Italic.ttf IosevkaTerm-BoldItalic.ttf
	cp $(IOSEVKA_TERM_DL_DIR)/LICENSE.md $(@D)/LICENSE.md
endef

define IOSEVKA_TERM_INSTALL_TARGET_CMDS
	$(INSTALL) -d $(TARGET_DIR)/usr/share/fonts/iosevka-term
	$(INSTALL) -m 0644 $(@D)/IosevkaTerm-*.ttf \
		$(TARGET_DIR)/usr/share/fonts/iosevka-term/
endef

$(eval $(generic-package))
