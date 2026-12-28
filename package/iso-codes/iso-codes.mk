################################################################################
#
# iso-codes
#
################################################################################

ISO_CODES_VERSION = 4.20.1
ISO_CODES_SOURCE = iso-codes_$(ISO_CODES_VERSION).orig.tar.xz
ISO_CODES_SITE = https://deb.debian.org/debian/pool/main/i/iso-codes
ISO_CODES_LICENSE = LGPL-2.1+
ISO_CODES_LICENSE_FILES = LICENSES/LGPL-2.1-or-later.txt
ISO_CODES_INSTALL_STAGING = YES

define ISO_CODES_INSTALL_STAGING_CMDS
	$(INSTALL) -D -m 0644 $(@D)/data/iso_639-3.json \
		$(STAGING_DIR)/usr/share/iso-codes/json/iso_639-3.json
endef

define ISO_CODES_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0644 $(@D)/data/iso_639-3.json \
		$(TARGET_DIR)/usr/share/iso-codes/json/iso_639-3.json
endef

$(eval $(generic-package))
