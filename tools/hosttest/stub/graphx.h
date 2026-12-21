/* Host stub of graphx for tools/hosttest: just the draw buffer. */
#ifndef HOST_GRAPHX_H
#define HOST_GRAPHX_H
#include <stdint.h>
extern uint8_t host_vbuffer[240][320];
#define gfx_vbuffer host_vbuffer
#endif
