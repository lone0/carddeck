################################################################################
#
# card-monitor
#
################################################################################

CARD_MONITOR_SITE = $(BR2_EXTERNAL_CARDDECK_PATH)/package/card-monitor/src
CARD_MONITOR_SITE_METHOD = local

define CARD_MONITOR_BUILD_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) $(TARGET_CONFIGURE_OPTS) -C $(@D)
endef

define CARD_MONITOR_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/card-monitor $(TARGET_DIR)/usr/bin/card-monitor
endef

$(eval $(generic-package))
