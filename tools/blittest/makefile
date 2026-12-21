# On-calculator self-test of the eZ80 sprite blitter (src/sprite_blit.s).
# Builds bin/EXPANCE.8xp (the client's program name) from the vectors in
# ../hosttest/blit_vectors.h (regenerate: ../hosttest/regen.sh):
#   make CC_DEBUG='-DDEBUG=1' LD_DEBUG='--defsym DEBUG=1'   (dbg_printf on)
# Run it on a calculator or emulator with the CE libraries installed; results
# go to the debug console (and "blittest n/22" on the LCD).
NAME        = EXPANCE
DESCRIPTION = "ExpanCE blitter self-test"
COMPRESSED  = NO
ARCHIVED    = NO
CFLAGS      = -Wall -Wextra -Oz
include $(shell cedev-config --makefile)
