XCLIP_VERSION = 0.13
XCLIP_SITE = $(call github,astrand,xclip,$(XCLIP_VERSION))
XCLIP_LICENSE = GPL-2.0-or-later
XCLIP_LICENSE_FILES = COPYING
XCLIP_AUTORECONF = YES
XCLIP_DEPENDENCIES = xlib_libX11 xlib_libXmu

$(eval $(autotools-package))
