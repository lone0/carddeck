################################################################################
#
# gnu-unifont
#
################################################################################

GNU_UNIFONT_VERSION = 16.0.04
GNU_UNIFONT_SITE = https://ftp.gnu.org/gnu/unifont/unifont-$(GNU_UNIFONT_VERSION)
GNU_UNIFONT_SOURCE = unifont-$(GNU_UNIFONT_VERSION).tar.gz
GNU_UNIFONT_LICENSE = OFL-1.1 (font), GPL-2.0+ (non-font source)
GNU_UNIFONT_LICENSE_FILES = OFL-1.1.txt COPYING

define GNU_UNIFONT_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0644 \
		$(@D)/font/precompiled/unifont-$(GNU_UNIFONT_VERSION).pcf.gz \
		$(TARGET_DIR)/usr/share/fonts/unifont/unifont.pcf.gz
endef

$(eval $(generic-package))
