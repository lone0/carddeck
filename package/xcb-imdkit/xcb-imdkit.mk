################################################################################
#
# xcb-imdkit
#
################################################################################

XCB_IMDKIT_VERSION = 1.0.11
XCB_IMDKIT_SOURCE = xcb-imdkit-$(XCB_IMDKIT_VERSION).tar.zst
XCB_IMDKIT_SITE = https://download.fcitx-im.org/fcitx5/xcb-imdkit
XCB_IMDKIT_LICENSE = LGPL-2.1-only
XCB_IMDKIT_LICENSE_FILES = LICENSES/LGPL-2.1-only.txt
XCB_IMDKIT_INSTALL_STAGING = YES
XCB_IMDKIT_DEPENDENCIES = carddeck-ecm libxcb xcb-util xcb-util-keysyms
XCB_IMDKIT_CONF_OPTS = -DENABLE_TEST=OFF

$(eval $(cmake-package))
