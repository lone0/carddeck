################################################################################
#
# carddeck-ecm
#
################################################################################

CARDDECK_ECM_VERSION = 5.116.0
CARDDECK_ECM_SOURCE = extra-cmake-modules-$(CARDDECK_ECM_VERSION).tar.xz
CARDDECK_ECM_SITE = https://download.kde.org/stable/frameworks/5.116
CARDDECK_ECM_LICENSE = BSD-3-Clause
CARDDECK_ECM_LICENSE_FILES = COPYING-CMAKE-SCRIPTS
CARDDECK_ECM_INSTALL_STAGING = YES
CARDDECK_ECM_INSTALL_TARGET = NO
CARDDECK_ECM_DEPENDENCIES = host-pkgconf
CARDDECK_ECM_CONF_OPTS = \
	-DBUILD_HTML_DOCS=OFF \
	-DBUILD_MAN_DOCS=OFF \
	-DBUILD_QTHELP_DOCS=OFF

$(eval $(cmake-package))
