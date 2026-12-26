# ----------------------------
# ExpanCE client (TI-84 Plus CE)
# ----------------------------

NAME        = EXPANCE
ICON        = icon.png
DESCRIPTION = "ExpanCE"
COMPRESSED  = YES
ARCHIVED    = YES
# lwIP-CE owns the first 6 KiB of the default BSS window (same value as
# lwip-ce/examples). Program .bss + heap start above it.
BSSHEAP_LOW = 0xD06AC6

# The server "New server" on the connect screen starts out as. Players can
# type any other, and the last five they used are remembered in EXPSAVE.
#   make                                                   the public server
#   make EXPANCE_HOST=192.168.1.20 EXPANCE_PORT=7470       another one
#   make TEST_BUILD=1                                      a server on the
#       emulator's own host, 10.0.2.2:7470 (the harness needs this one)
TEST_BUILD ?= 0
ifeq ($(TEST_BUILD),1)
EXPANCE_HOST ?= 10.0.2.2
EXPANCE_PORT ?= 7470
else
EXPANCE_HOST ?= expance.apps.cagscalclabs.net
EXPANCE_PORT ?= 20002
endif
SERVER_FLAGS = -DEXPANCE_HOST=\"$(EXPANCE_HOST)\" -DEXPANCE_PORT=$(EXPANCE_PORT)

# C compiler: gcc (gcc-ez80, see README; the smaller and faster program) or
# clang (CEdev's own ez80-clang):
#   make COMPILER=clang
COMPILER ?= gcc
# ZX0 packs smaller than CEdev's default ZX7 (about 6 KB for GCC builds, and
# Clang's larger binary only fits one file with it) but takes longer to
# compress. For quick local builds: make COMPRESSED_MODE=zx7
COMPRESSED_MODE ?= zx0

CFLAGS = -Wall -Wextra -Oz $(SERVER_FLAGS)
LTOFLAGS = -Wall -Wextra -Oz
EXTRA_LDFLAGS += --no-warn-execstack
EXTRA_PRE_LDFLAGS += --no-warn-execstack

include $(shell cedev-config --makefile)
