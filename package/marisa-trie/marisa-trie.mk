################################################################################
#
# marisa-trie
#
################################################################################

MARISA_TRIE_VERSION = 0.3.1
MARISA_TRIE_SITE = $(call github,s-yata,marisa-trie,v$(MARISA_TRIE_VERSION))
MARISA_TRIE_LICENSE = BSD-2-Clause or LGPL-2.1+
MARISA_TRIE_LICENSE_FILES = COPYING.md
MARISA_TRIE_INSTALL_STAGING = YES
MARISA_TRIE_CONF_OPTS = -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DENABLE_TOOLS=OFF
HOST_MARISA_TRIE_CONF_OPTS = -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DENABLE_TOOLS=OFF

$(eval $(cmake-package))
$(eval $(host-cmake-package))
