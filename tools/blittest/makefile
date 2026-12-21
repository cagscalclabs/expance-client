# On-calculator self-test of the eZ80 sprite blitter (src/sprite_blit.s).
# Builds bin/EXPANCE.8xp (same name, so the emulator harness can run it):
#   python3 ../hosttest/gen_blit_vectors.py
#   make CC_DEBUG='-DDEBUG=1' LD_DEBUG='--defsym DEBUG=1'   (dbg_printf on)
#   cp bin/EXPANCE.8xp ../../bin/ && ../emu.sh run --offline --no-assets --seconds 45
# then rebuild the real client. Results go to the emulator console (and
# "blittest n/22" on the LCD).
NAME        = EXPANCE
DESCRIPTION = "ExpanCE blitter self-test"
COMPRESSED  = NO
ARCHIVED    = NO
CFLAGS      = -Wall -Wextra -Oz
include $(shell cedev-config --makefile)
