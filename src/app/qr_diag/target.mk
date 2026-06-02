TARGET  = qr_diag
SRC_CC  = main.cc
SRC_C   = qrcodegen.c
SRC_BIN = default.tff
LIBS    = base

# qrcodegen.c uses <assert.h>, <stdlib.h>, <string.h> -- provide stubs from
# the component directory so we don't need the full libc.
INC_DIR += $(PRG_DIR)
