################################################################################
#
# fcitx5
#
################################################################################

FCITX5_VERSION = 5.1.25
FCITX5_SOURCE = fcitx5-$(FCITX5_VERSION).tar.zst
FCITX5_SITE = https://download.fcitx-im.org/fcitx5/fcitx5
FCITX5_LICENSE = LGPL-2.1+, MIT, Unicode-DFS-2016
FCITX5_LICENSE_FILES = LICENSES/LGPL-2.1-or-later.txt third_party/yoga/LICENSE LICENSES/Unicode-DFS-2016.txt
FCITX5_INSTALL_STAGING = YES
FCITX5_DEPENDENCIES = \
	cairo carddeck-ecm dbus expat gdk-pixbuf host-gettext iso-codes \
	json-for-modern-cpp libglib2 libxkbcommon pango \
	xkeyboard-config
FCITX5_CONF_OPTS = \
	-DENABLE_DBUS=ON \
	-DENABLE_TEST=OFF \
	-DENABLE_TESTING_ADDONS=OFF \
	-DENABLE_ENCHANT=OFF \
	-DENABLE_LIBUUID=OFF \
	-DBUILD_SPELL_DICT=OFF \
	-DUSE_SYSTEM_PLASMA_WAYLAND_PROTOCOLS=OFF \
	-DISOCODES_ISO639_JSON=/usr/share/iso-codes/json/iso_639-3.json

ifeq ($(BR2_PACKAGE_SYSTEMD),y)
FCITX5_DEPENDENCIES += systemd
FCITX5_CONF_OPTS += -DEVENT_LOOP_BACKEND=systemd
else
FCITX5_DEPENDENCIES += libuv
FCITX5_CONF_OPTS += -DEVENT_LOOP_BACKEND=libuv -DUSE_SYSTEMD=OFF
endif

ifeq ($(BR2_PACKAGE_LIBRSVG),y)
FCITX5_DEPENDENCIES += librsvg
FCITX5_CONF_OPTS += -DENABLE_LIBRSVG=ON
else
FCITX5_CONF_OPTS += -DENABLE_LIBRSVG=OFF
endif

ifeq ($(BR2_PACKAGE_FCITX5_X11),y)
FCITX5_DEPENDENCIES += libxcb xcb-imdkit xcb-util xcb-util-keysyms \
	xcb-util-wm xlib_libxkbfile
FCITX5_CONF_OPTS += -DENABLE_X11=ON
else
FCITX5_CONF_OPTS += -DENABLE_X11=OFF
endif

ifeq ($(BR2_PACKAGE_FCITX5_WAYLAND),y)
FCITX5_DEPENDENCIES += wayland wayland-protocols
FCITX5_CONF_OPTS += -DENABLE_WAYLAND=ON
else
FCITX5_CONF_OPTS += -DENABLE_WAYLAND=OFF
endif

define FCITX5_FIX_STAGING_CMAKE_INCLUDES
	find $(STAGING_DIR)/usr/lib/cmake -path '*/Fcitx5*/*.cmake' -type f \
		-exec $(SED) 's|"/usr/include/Fcitx5|"$(STAGING_DIR)/usr/include/Fcitx5|g' {} +
endef
FCITX5_POST_INSTALL_STAGING_HOOKS += FCITX5_FIX_STAGING_CMAKE_INCLUDES

$(eval $(cmake-package))
