################################################################################
#
# rime-data
#
################################################################################

RIME_DATA_VERSION = f84155789a78912f7b7dada7549618a7146345b7
RIME_DATA_SITE = $(call github,rime,rime-prelude,$(RIME_DATA_VERSION))
RIME_DATA_SOURCE = rime-prelude-$(RIME_DATA_VERSION).tar.gz
RIME_DATA_ESSAY_VERSION = 231c194e114d0cdd33cb8efb436d31faac55b8bc
RIME_DATA_PINYIN_VERSION = 615f87326eb3a03bc529c1e0c63b2f6bd30fa456
RIME_DATA_STROKE_VERSION = f82e1d854e8bed022a743e6bbdeb798b6193ce07
RIME_DATA_EXTRA_DOWNLOADS = \
	$(call github,rime,rime-essay,$(RIME_DATA_ESSAY_VERSION))/rime-essay-$(RIME_DATA_ESSAY_VERSION).tar.gz \
	$(call github,rime,rime-pinyin-simp,$(RIME_DATA_PINYIN_VERSION))/rime-pinyin-simp-$(RIME_DATA_PINYIN_VERSION).tar.gz \
	$(call github,rime,rime-stroke,$(RIME_DATA_STROKE_VERSION))/rime-stroke-$(RIME_DATA_STROKE_VERSION).tar.gz
RIME_DATA_LICENSE = LGPL-3.0, Apache-2.0
RIME_DATA_LICENSE_FILES = LICENSE essay/LICENSE pinyin/LICENSE stroke/LICENSE

define RIME_DATA_EXTRACT_EXTRA
	mkdir -p $(@D)/essay $(@D)/pinyin $(@D)/stroke
	$(TAR) -xf $(RIME_DATA_DL_DIR)/rime-essay-$(RIME_DATA_ESSAY_VERSION).tar.gz -C $(@D)/essay --strip-components=1
	$(TAR) -xf $(RIME_DATA_DL_DIR)/rime-pinyin-simp-$(RIME_DATA_PINYIN_VERSION).tar.gz -C $(@D)/pinyin --strip-components=1
	$(TAR) -xf $(RIME_DATA_DL_DIR)/rime-stroke-$(RIME_DATA_STROKE_VERSION).tar.gz -C $(@D)/stroke --strip-components=1
endef
RIME_DATA_POST_EXTRACT_HOOKS += RIME_DATA_EXTRACT_EXTRA

define RIME_DATA_INSTALL_TARGET_CMDS
	mkdir -p $(TARGET_DIR)/usr/share/rime-data
	cp $(@D)/*.yaml $(@D)/pinyin/*.yaml $(@D)/stroke/*.yaml $(TARGET_DIR)/usr/share/rime-data/
	$(INSTALL) -m 0644 $(@D)/essay/essay.txt $(TARGET_DIR)/usr/share/rime-data/
endef

$(eval $(generic-package))
