################################################################################
#
# mips64r1-emu
#
################################################################################

MIPS64R1_EMU_SITE = $(BR2_EXTERNAL_CARDDECK_PATH)/package/mips64r1-emu/src
MIPS64R1_EMU_SITE_METHOD = local
MIPS64R1_EMU_LICENSE = GPL-2.0-only

define MIPS64R1_EMU_INSTALL_INIT_SYSV
	$(INSTALL) -D -m 0755 \
		$(BR2_EXTERNAL_CARDDECK_PATH)/package/mips64r1-emu/S15mips64r1-emu \
		$(TARGET_DIR)/etc/init.d/S15mips64r1-emu
endef

$(eval $(kernel-module))
$(eval $(generic-package))
