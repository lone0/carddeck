################################################################################
#
# carddeck-rime
#
################################################################################

CARDDECK_RIME_SITE = $(BR2_EXTERNAL_CARDDECK_PATH)/package/carddeck-rime
CARDDECK_RIME_SITE_METHOD = local
CARDDECK_RIME_DEPENDENCIES = fcitx5-rime rime-data

define CARDDECK_RIME_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0644 $(@D)/default.custom.yaml \
		$(TARGET_DIR)/usr/share/rime-data/default.custom.yaml
endef

$(eval $(generic-package))
