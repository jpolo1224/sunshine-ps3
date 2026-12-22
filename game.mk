# Packs sunshine.elf (tools/build.sh) and pkgfiles/ into sunshine.pkg.
include $(PSL1GHT)/ppu_rules
TITLE		:=	Super Mario Sunshine
APPID		:=	SMSPS3001
CONTENTID	:=	UP0001-$(APPID)_00-0000000000000000
BUILDDIR	:=	$(CURDIR)/build-pkg
PKGFILES	:=	$(CURDIR)/pkgfiles
