################################################################################
#
# carddeck-zero
#
################################################################################

CARDDECK_ZERO_VERSION = 0.16.0
CARDDECK_ZERO_SITE = $(call github,Twigpine,zero,v$(CARDDECK_ZERO_VERSION))
CARDDECK_ZERO_LICENSE = MIT
CARDDECK_ZERO_LICENSE_FILES = LICENSE
CARDDECK_ZERO_GOMOD = github.com/Twigpine/zero
CARDDECK_ZERO_BUILD_TARGETS = cmd/zero
CARDDECK_ZERO_BIN_NAME = zero

$(eval $(golang-package))
