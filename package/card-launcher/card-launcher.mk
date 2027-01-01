################################################################################
#
# card-launcher
#
################################################################################

CARD_LAUNCHER_SITE = $(BR2_EXTERNAL_CARDDECK_PATH)/package/card-launcher/src
CARD_LAUNCHER_SITE_METHOD = local

define CARD_LAUNCHER_BUILD_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) $(TARGET_CONFIGURE_OPTS) -C $(@D)
endef

define CARD_LAUNCHER_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/card-launcher $(TARGET_DIR)/usr/bin/card-launcher
	$(INSTALL) -D -m 0755 $(@D)/card-run $(TARGET_DIR)/usr/bin/card-run
	$(INSTALL) -D -m 0755 $(@D)/carddeck-wifi $(TARGET_DIR)/usr/bin/carddeck-wifi
endef

$(eval $(generic-package))
