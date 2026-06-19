# qr_gfx -- reusable QR encode + on-screen overlay (base-only, no libc)

SRC_CC  = overlay.cc
SRC_C   = qrcodegen.c
SRC_BIN = default.tff

# qrcodegen.c uses <assert.h>/<stdlib.h>/<string.h>; the lib dir ships stubs so
# we avoid a full libc.  INC_DIR also exposes qrcodegen.h to overlay.cc.
INC_DIR += $(REP_DIR)/src/lib/qr_gfx

vpath %.cc  $(REP_DIR)/src/lib/qr_gfx
vpath %.c   $(REP_DIR)/src/lib/qr_gfx
vpath %.tff $(REP_DIR)/src/lib/qr_gfx

LIBS += base
