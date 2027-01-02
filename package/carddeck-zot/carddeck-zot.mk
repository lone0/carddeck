################################################################################
#
# carddeck-zot
#
################################################################################

CARDDECK_ZOT_VERSION = 0.5.16
CARDDECK_ZOT_SITE = $(call github,patriceckhart,zot,v$(CARDDECK_ZOT_VERSION))
CARDDECK_ZOT_LICENSE = MIT
CARDDECK_ZOT_LICENSE_FILES = LICENSE
CARDDECK_ZOT_GOMOD = github.com/patriceckhart/zot
CARDDECK_ZOT_BUILD_TARGETS = cmd/zot
CARDDECK_ZOT_BIN_NAME = zot

$(eval $(golang-package))
