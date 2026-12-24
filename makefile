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

# TEST_BUILD=1 (this testing version): "New server" on the connect screen
# starts out as the test server below (10.0.2.2 is the emulator host).
# A release is built with TEST_BUILD=0 and has no server address at all:
# players type it in, and the last five are remembered in EXPSAVE.
#   make                                   test build, 10.0.2.2:7470
#   make EXPANCE_TEST_HOST=192.168.1.20    test build, another test server
#   make TEST_BUILD=0                      release build
TEST_BUILD ?= 1
EXPANCE_TEST_HOST ?= 10.0.2.2
EXPANCE_TEST_PORT ?= 7470

ifeq ($(TEST_BUILD),1)
TEST_FLAGS = -DEXPANCE_TEST_BUILD \
    -DEXPANCE_TEST_HOST=\"$(EXPANCE_TEST_HOST)\" \
    -DEXPANCE_TEST_PORT=$(EXPANCE_TEST_PORT)
endif

# C compiler: clang (CEdev's ez80-clang) or gcc (gcc-ez80, see README):
#   make COMPILER=gcc
COMPILER ?= clang
# ZX0 packs smaller than CEdev's default ZX7 (about 6 KB for GCC builds, and
# Clang's larger binary only fits one file with it) but takes longer to
# compress. For quick local builds: make COMPILER=gcc COMPRESSED_MODE=zx7
COMPRESSED_MODE ?= zx0

CFLAGS = -Wall -Wextra -Oz $(TEST_FLAGS)
LTOFLAGS = -Wall -Wextra -Oz
EXTRA_LDFLAGS += --no-warn-execstack
EXTRA_PRE_LDFLAGS += --no-warn-execstack

include $(shell cedev-config --makefile)
