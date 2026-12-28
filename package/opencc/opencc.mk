################################################################################
#
# opencc
#
################################################################################

OPENCC_VERSION = 1.4.2
OPENCC_SITE = $(call github,BYVoid,OpenCC,ver.$(OPENCC_VERSION))
OPENCC_LICENSE = Apache-2.0, BSD-2-Clause, MIT
OPENCC_LICENSE_FILES = LICENSE deps/darts-clone-0.32h/COPYING.md
OPENCC_INSTALL_STAGING = YES
OPENCC_DEPENDENCIES = host-opencc marisa-trie
HOST_OPENCC_DEPENDENCIES = host-marisa-trie host-python3
OPENCC_CONF_OPTS = \
	-DUSE_SYSTEM_MARISA=ON \
	-DOPENCC_HOST_OPENCC=$(HOST_DIR)/bin/opencc \
	-DOPENCC_HOST_DICT=$(HOST_DIR)/bin/opencc_dict \
	-DPython3_EXECUTABLE=$(HOST_DIR)/bin/python3
HOST_OPENCC_CONF_OPTS = \
	-DUSE_SYSTEM_MARISA=ON \
	-DPython3_EXECUTABLE=$(HOST_DIR)/bin/python3

$(eval $(cmake-package))
$(eval $(host-cmake-package))
