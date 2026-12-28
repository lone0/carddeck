################################################################################
#
# librime
#
################################################################################

LIBRIME_VERSION = 1.19.0
LIBRIME_SITE = $(call github,rime,librime,$(LIBRIME_VERSION))
LIBRIME_LICENSE = BSD-3-Clause
LIBRIME_LICENSE_FILES = LICENSE
LIBRIME_INSTALL_STAGING = YES
LIBRIME_SUPPORTS_IN_SOURCE_BUILD = NO
LIBRIME_DEPENDENCIES = boost leveldb marisa-trie opencc yaml-cpp
LIBRIME_CONF_OPTS = -DBUILD_TEST=OFF -DBUILD_DATA=OFF

$(eval $(cmake-package))
