EDBROWSE_VERSION = 3.8.19
EDBROWSE_SITE = $(call github,edbrowse,edbrowse,v$(EDBROWSE_VERSION))
EDBROWSE_LICENSE = GPL-3.0-or-later
EDBROWSE_LICENSE_FILES = LICENSE
EDBROWSE_DEPENDENCIES = \
	host-pkgconf \
	quickjs-ng \
	libcurl \
	openssl \
	pcre2 \
	readline \
	unixodbc

define EDBROWSE_BUILD_CMDS
	$(TARGET_MAKE_ENV) CFLAGS="$(TARGET_CFLAGS)" LDFLAGS="$(TARGET_LDFLAGS)" \
		$(MAKE) -C $(@D)/src \
		CC="$(TARGET_CC)" \
		PKG_CONFIG="$(PKG_CONFIG_HOST_BINARY)" \
		PREFIX=/usr \
		QUICKJS_INCLUDE="$(STAGING_DIR)/usr/include" \
		QUICKJS_LIB="$(STAGING_DIR)/usr/lib" \
		QUICKJS_LIB_NAME=qjs \
		QJS=true \
		STRIP= \
		edbrowse
endef

define EDBROWSE_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/src/edbrowse $(TARGET_DIR)/usr/bin/edbrowse
	$(INSTALL) -D -m 0644 $(@D)/src/emojis.txt $(TARGET_DIR)/usr/share/edbrowse/emojis.txt
endef

$(eval $(generic-package))
