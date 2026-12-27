################################################################################
#
# terminus-font
#
################################################################################

TERMINUS_FONT_VERSION = 4.49.1
TERMINUS_FONT_SITE = https://downloads.sourceforge.net/project/terminus-font/terminus-font-4.49
TERMINUS_FONT_LICENSE = OFL-1.1
TERMINUS_FONT_LICENSE_FILES = OFL.TXT

define TERMINUS_FONT_INSTALL_TARGET_CMDS
	$(INSTALL) -d $(TARGET_DIR)/usr/share/fonts/terminus
	$(INSTALL) -m 0644 $(@D)/ter-u16n.bdf $(@D)/ter-u16b.bdf \
		$(TARGET_DIR)/usr/share/fonts/terminus/
endef

$(eval $(generic-package))
