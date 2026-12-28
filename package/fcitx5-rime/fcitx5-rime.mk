################################################################################
#
# fcitx5-rime
#
################################################################################

FCITX5_RIME_VERSION = 5.1.17
FCITX5_RIME_SOURCE = fcitx5-rime-$(FCITX5_RIME_VERSION).tar.zst
FCITX5_RIME_SITE = https://download.fcitx-im.org/fcitx5/fcitx5-rime
FCITX5_RIME_LICENSE = LGPL-2.1+
FCITX5_RIME_LICENSE_FILES = LICENSES/LGPL-2.1-or-later.txt
FCITX5_RIME_DEPENDENCIES = fcitx5 librime
FCITX5_RIME_CONF_OPTS = -DRIME_DATA_DIR=/usr/share/rime-data

$(eval $(cmake-package))
