; ExpanCE sprite blitter (PROTOCOL.md "SPRITE").
;
; void sprite_blit(const uint8_t *data, uint8_t h, int x, int y,
;                  uint8_t shift, uint8_t *dst, uint8_t clip_h);
;
; Draws a 4-bit run-length sprite with its top-left at (x, y) in the
; 320-pixel-wide buffer dst. Each sprite pixel covers a (1 << shift)-square.
; Output is clipped to x 0..319 and y 0..clip_h-1. Data:
;   u8 ncolors, ncolors x u8 palette index    (the colour table)
;   h rows of: u8 nseg, nseg x { u8 skip, u8 code, data }
;   code 1..127: that many literal pixels follow, two per byte, high
;                nibble first ((code + 1) / 2 bytes)
;   code 0x80 | n: n pixels of the colour in the low nibble of the next byte
; The data must be well formed: sprites.c checks it on arrival.
;
; The colour table is copied into a 256-aligned page so a nibble becomes a
; palette index with one "ld l, a". Literal runs are expanded through it
; into v_tmp and copied with one clipped ldir; at scale 2/4/8 each pixel is
; first widened to s bytes (an unrolled store, entered part-way). Fills copy
; their first byte forward with ldir. A source row is decoded once, onto
; the first of its s screen rows that is visible; the spans it drew are then
; copied down to the other rows with ldir (gaps stay transparent). Rows
; above the viewport are only parsed. Preserves ix and iy.

	.assume	adl=1

	.section	.text,"ax",@progbits
	.global	_sprite_blit
	.type	_sprite_blit,@function

VIEW_STRIDE = 320
SPAN_MAX = 48				; spans remembered per row (more: decode again)
WIDE = 256				; widen literal runs in chunks of this many bytes

_sprite_blit:
	push	ix
	push	iy
	ld	ix, 0
	add	ix, sp
	; args: ix+9 data, +12 h, +15 x, +18 y, +21 shift, +24 dst, +27 clip_h
	ld	hl, (ix + 15)
	ld	(v_x), hl
	ld	a, (ix + 21)
	and	a, 3
	ld	(v_shift), a
	ld	b, a
	ld	a, 1
	inc	b
	jr	.Ls_start
.Ls_loop:
	add	a, a
.Ls_start:
	djnz	.Ls_loop
	ld	(v_s), a			; scale = 1 << shift
	; widening chunk: WIDE >> shift source pixels (128 / 64 / 32)
	ld	a, (v_shift)
	cp	a, 2
	ld	a, WIDE / 2			; (ld keeps the flags)
	jr	c, .Lc_done			; shift 0 (unused) or 1
	jr	z, .Lc_four
	ld	a, WIDE / 8
	jr	.Lc_done
.Lc_four:
	ld	a, WIDE / 4
.Lc_done:
	ld	(v_chunk), a

	; row pointer = dst + y * 320 (y may be negative)
	ld	hl, (ix + 18)
	ld	(v_y), hl
	add	hl, hl
	add	hl, hl
	add	hl, hl
	add	hl, hl
	add	hl, hl
	add	hl, hl			; y * 64
	push	hl
	add	hl, hl
	add	hl, hl			; y * 256
	pop	de
	add	hl, de			; y * 320
	ld	de, (ix + 24)
	add	hl, de
	ld	(v_row), hl

	; colour table -> the aligned lookup page
	ld	hl, v_lutbuf + 255
	ld	l, 0
	ld	(v_lutp), hl
	ex	de, hl			; de = page
	ld	iy, (ix + 9)		; source
	ld	bc, 0
	ld	c, (iy + 0)		; ncolors, 1..16
	inc	iy
	lea	hl, iy + 0
	ldir
	push	hl				; first row
	; pair pages: H[b] = colour of b's high nibble, L[b] (= H + 256) of its
	; low nibble, so a packed byte becomes two palette indices with "ld l, a"
	; and "inc h" (no shifts or masks). 256-aligned, and H's middle byte is
	; not 0xFF, so "inc h" never carries.
	ld	hl, v_pairbuf + 255
	ld	l, 0
	ld	a, h
	inc	a
	jr	nz, .Lpp_ok
	ld	de, 256			; h = 0xFF: use the next page
	add	hl, de
.Lpp_ok:
	ld	(v_pairp), hl
	ex	de, hl			; de = H page
	ld	iy, (v_lutp)
	ld	c, 16
.Lph:
	ld	a, (iy + 0)
	inc	iy
	ld	b, 16
.Lph1:
	ld	(de), a
	inc	de
	djnz	.Lph1
	dec	c
	jr	nz, .Lph
	ld	a, 16				; de = L page: 16 copies of the table
.Lpl:
	ld	hl, (v_lutp)
	ld	bc, 16
	ldir
	dec	a
	jr	nz, .Lpl
	pop	iy				; iy = first row
	ld	a, (ix + 12)
	ld	(v_h), a

.Lrow:
	ld	a, (v_h)
	or	a, a
	jp	z, .Ldone
	dec	a
	ld	(v_h), a
	ld	a, (v_s)
	ld	(v_rep), a
.Lfind:					; screen rows of this source row above the view
	ld	a, (v_y + 2)
	bit	7, a
	jr	z, .Lvis
	call	adv_row
	ld	hl, v_rep
	dec	(hl)
	jr	nz, .Lfind
	call	skip_row			; all of them above: iy -> the next row
	jr	.Lrow
.Lvis:
	call	below			; y >= clip_h: nothing more to draw
	jr	nc, .Ldone
	xor	a, a
	ld	(v_nspan), a
	ld	(v_spanovf), a
	ld	hl, v_spans
	ld	(v_spanp), hl
	ld	(v_rowsrc), iy
	call	draw_row			; iy -> the next row; spans recorded (s > 1)
	ld	hl, (v_row)
	ld	(v_row0), hl
	call	adv_row
	ld	hl, v_rep
	dec	(hl)
	jr	z, .Lrow
.Lcopy:					; the rest of the s rows: copies of the first
	call	below
	jr	nc, .Ldone
	ld	a, (v_spanovf)
	or	a, a
	jr	nz, .Lredo
	call	copy_spans
	jr	.Lcopied
.Lredo:					; too many spans to remember: decode again
	ld	iy, (v_rowsrc)
	call	draw_row
.Lcopied:
	call	adv_row
	ld	hl, v_rep
	dec	(hl)
	jr	nz, .Lcopy
	jp	.Lrow

.Ldone:
	pop	iy
	pop	ix
	ret

; ---- carry set while y < clip_h (needs ix) -----------------------------------
below:
	ld	hl, (v_y)
	ld	de, 0
	ld	e, (ix + 27)		; clip_h
	or	a, a
	sbc	hl, de
	ret

; ---- y += 1, row += 320 -----------------------------------------------------
adv_row:
	ld	hl, (v_y)
	inc	hl
	ld	(v_y), hl
	ld	hl, (v_row)
	ld	de, VIEW_STRIDE
	add	hl, de
	ld	(v_row), hl
	ret

; ---- copy the spans drawn on row v_row0 to row v_row ------------------------
copy_spans:
	ld	a, (v_nspan)
	or	a, a
	ret	z
	ld	(v_k), a
	ld	hl, (v_row)
	ld	de, (v_row0)
	or	a, a
	sbc	hl, de
	ld	(v_off), hl
	push	iy
	ld	iy, v_spans
.Lcs:
	ld	hl, (iy + 0)		; where it was drawn
	ld	bc, (iy + 3)		; how many pixels
	ld	de, (v_off)
	ex	de, hl
	add	hl, de
	ex	de, hl			; de = the same span on this row
	ldir
	lea	iy, iy + 6
	ld	hl, v_k
	dec	(hl)
	jr	nz, .Lcs
	pop	iy
	ret

; ---- remember a drawn span (de = destination, bc = count) for copy_spans ----
; preserves bc, de, hl
rec_span:
	push	hl
	ld	hl, v_nspan
	ld	a, (hl)
	cp	a, SPAN_MAX
	jr	c, .Lrs_room
	ld	a, 1
	ld	(v_spanovf), a
	pop	hl
	ret
.Lrs_room:
	ld	hl, (v_spanp)
	ld	(hl), de
	inc	hl
	inc	hl
	inc	hl
	ld	(hl), bc
	inc	hl
	inc	hl
	inc	hl
	ld	(v_spanp), hl
	ld	hl, v_nspan
	inc	(hl)
	pop	hl
	ret

; ---- skip one row: iy -> past it -------------------------------------------
skip_row:
	ld	b, (iy + 0)
	inc	iy
	ld	a, b
	or	a, a
	ret	z
.Lsk:
	ld	a, (iy + 1)			; code
	lea	iy, iy + 2
	bit	7, a
	jr	nz, .Lsk_fill
	inc	a
	srl	a				; (n + 1) / 2 packed bytes
	ld	de, 0
	ld	e, a
	add	iy, de
	djnz	.Lsk
	ret
.Lsk_fill:
	inc	iy				; the colour byte
	djnz	.Lsk
	ret

; ---- draw one row from iy into (v_row); iy -> past it ----------------------
draw_row:
	ld	a, (iy + 0)
	inc	iy
	or	a, a
	ret	z
	ld	(v_nseg), a
	ld	hl, (v_x)
	ld	(v_cx), hl
.Lseg:
	ld	a, (iy + 0)			; skip
	call	mul_s
	ld	de, (v_cx)
	add	hl, de
	ld	(v_cx), hl
	ld	a, (iy + 1)			; code
	lea	iy, iy + 2
	bit	7, a
	jp	nz, .Lfill
	ld	(v_n), a
	; a run wholly inside 0..319 is decoded straight onto the row
	call	mul_s			; hl = its length on screen
	ld	(v_span), hl
	ex	de, hl
	ld	a, (v_cx + 2)
	bit	7, a
	jr	nz, .Llit_clip		; starts left of the view
	ld	hl, (v_cx)
	add	hl, de
	ld	bc, VIEW_STRIDE + 1
	or	a, a
	sbc	hl, bc
	jr	nc, .Llit_clip		; ends right of it
	ld	hl, (v_row)
	ld	bc, (v_cx)
	add	hl, bc
	ex	de, hl			; de = destination, hl = length
	push	hl
	pop	bc
	ld	a, (v_shift)
	or	a, a
	call	nz, rec_span		; (keeps bc, de, hl)
	call	lit_direct		; iy -> past the run
	ld	hl, (v_cx)
	ld	de, (v_span)
	add	hl, de
	ld	(v_cx), hl
	jp	.Lnextseg
.Llit_clip:
	ld	a, (v_n)
	inc	a
	srl	a
	ld	b, a			; packed bytes
	ld	de, v_tmp
	call	expand			; iy -> past them, v_tmp = palette indices
	ld	a, (v_shift)
	or	a, a
	jr	nz, .Llit_scaled

	; literal at scale 1: one clipped ldir from v_tmp
	ld	de, 0
	ld	a, (v_n)
	ld	e, a
	ld	hl, (v_cx)
	call	clip
	jr	z, .Llit1_next
	push	de
	ld	de, v_tmp
	add	hl, de			; v_tmp + left clip
	pop	de
	ldir
.Llit1_next:
	ld	de, 0
	ld	a, (v_n)
	ld	e, a
	ld	hl, (v_cx)
	add	hl, de
	ld	(v_cx), hl
	jp	.Lnextseg

	; literal at scale 2/4/8: in chunks, widen to m * s pixels, then one
	; clipped ldir
.Llit_scaled:
	ld	hl, v_tmp
	ld	(v_tp), hl
	ld	a, (v_n)
	ld	(v_k), a			; pixels left
.Lch:
	ld	hl, v_chunk
	cp	a, (hl)
	jr	c, .Lch_m
	ld	a, (hl)
.Lch_m:
	ld	(v_m), a
	call	widen
	ld	a, (v_m)
	call	mul_s
	ld	(v_span), hl
	ex	de, hl			; de = length
	ld	hl, (v_cx)
	call	clip
	jr	z, .Llsp_next
	call	rec_span
	push	de
	ld	de, v_wide
	add	hl, de			; v_wide + left clip
	pop	de
	ldir
.Llsp_next:
	ld	hl, (v_cx)
	ld	de, (v_span)
	add	hl, de
	ld	(v_cx), hl
	ld	hl, (v_tp)
	ld	de, 0
	ld	a, (v_m)
	ld	e, a
	add	hl, de
	ld	(v_tp), hl
	ld	a, (v_k)
	ld	hl, v_m
	sub	a, (hl)
	ld	(v_k), a
	jr	nz, .Lch
	jp	.Lnextseg

	; fill: n * s pixels of one colour
.Lfill:
	and	a, 0x7F
	call	mul_s
	ld	(v_span), hl
	ld	a, (iy + 0)
	inc	iy
	ld	hl, (v_lutp)
	ld	l, a			; low nibble (the high one is 0)
	ld	a, (hl)
	ld	(v_col), a
	ld	de, (v_span)		; de = length
	ld	hl, (v_cx)
	call	clip
	jr	z, .Lfill_next
	ld	a, (v_shift)
	or	a, a
	call	nz, rec_span
	ld	a, (v_col)
	call	fillmem
.Lfill_next:
	ld	hl, (v_cx)
	ld	de, (v_span)
	add	hl, de
	ld	(v_cx), hl

.Lnextseg:
	ld	hl, v_nseg
	dec	(hl)
	jp	nz, .Lseg
	ret

; ---- v_n pixels packed at iy -> de, each s times (no clipping) -------------
; iy -> past the packed bytes; de -> past the pixels; clobbers a, bc, hl
lit_direct:
	ld	a, (v_n)
	ld	c, a
	srl	a
	ld	b, a			; pairs
	ld	hl, (v_pairp)
	ld	a, (v_shift)
	or	a, a
	jr	z, .Ld1
	dec	a
	jr	z, .Ld2
	dec	a
	jp	z, .Ld4
	jp	.Ld8
.Ld1:
	ld	a, b
	or	a, a
	jr	z, .Ld1_odd
.Ld1_loop:
	ld	a, (iy + 0)
	inc	iy
	ld	l, a
	ld	a, (hl)
	ld	(de), a
	inc	de
	inc	h
	ld	a, (hl)
	dec	h
	ld	(de), a
	inc	de
	djnz	.Ld1_loop
.Ld1_odd:
	bit	0, c
	ret	z
	ld	a, (iy + 0)
	inc	iy
	ld	l, a
	ld	a, (hl)
	ld	(de), a
	inc	de
	ret
.Ld2:
	ld	a, b
	or	a, a
	jr	z, .Ld2_odd
.Ld2_loop:
	ld	a, (iy + 0)
	inc	iy
	ld	l, a
	ld	a, (hl)
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	inc	h
	ld	a, (hl)
	dec	h
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	djnz	.Ld2_loop
.Ld2_odd:
	bit	0, c
	ret	z
	ld	a, (iy + 0)
	inc	iy
	ld	l, a
	ld	a, (hl)
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ret
.Ld4:
	ld	a, b
	or	a, a
	jr	z, .Ld4_odd
.Ld4_loop:
	ld	a, (iy + 0)
	inc	iy
	ld	l, a
	ld	a, (hl)
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	inc	h
	ld	a, (hl)
	dec	h
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	djnz	.Ld4_loop
.Ld4_odd:
	bit	0, c
	ret	z
	ld	a, (iy + 0)
	inc	iy
	ld	l, a
	ld	a, (hl)
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ret
.Ld8:
	ld	a, b
	or	a, a
	jr	z, .Ld8_odd
.Ld8_loop:
	ld	a, (iy + 0)
	inc	iy
	ld	l, a
	ld	a, (hl)
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	inc	h
	ld	a, (hl)
	dec	h
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	djnz	.Ld8_loop
.Ld8_odd:
	bit	0, c
	ret	z
	ld	a, (iy + 0)
	inc	iy
	ld	l, a
	ld	a, (hl)
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ret

; ---- expand b (>= 1) packed bytes at iy into palette indices at de ---------
; iy -> past them; clobbers a, c, hl, de
expand:
	ld	hl, (v_lutp)
.Lex:
	ld	a, (iy + 0)
	inc	iy
	ld	c, a
	rrca
	rrca
	rrca
	rrca
	and	a, 0x0F
	ld	l, a
	ld	a, (hl)
	ld	(de), a
	inc	de
	ld	a, c
	and	a, 0x0F
	ld	l, a
	ld	a, (hl)
	ld	(de), a
	inc	de
	djnz	.Lex
	ret

; ---- v_m pixels at (v_tp) -> v_wide, each s (2, 4 or 8) times --------------
; preserves iy; clobbers a, b, de, hl
widen:
	push	ix
	ld	a, (v_s)
	add	a, a
	neg
	add	a, 16			; skip (8 - s) of the 8 stores
	ld	de, 0
	ld	e, a
	ld	ix, .Lw_unroll
	add	ix, de
	ld	hl, (v_tp)
	ld	de, v_wide
	ld	a, (v_m)
	ld	b, a
.Lw_loop:
	ld	a, (hl)
	inc	hl
	jp	(ix)
.Lw_unroll:
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	ld	(de), a
	inc	de
	djnz	.Lw_loop
	pop	ix
	ret

; ---- hl = a << shift --------------------------------------------------------
mul_s:
	ld	hl, 0
	ld	l, a
	ld	a, (v_shift)
	or	a, a
	ret	z
.Lms:
	add	hl, hl
	dec	a
	jr	nz, .Lms
	ret

; ---- clip the span [hl, hl + de) to 0..319 of the current row ---------------
; out: z = nothing visible; else de = destination, bc = count,
;      hl = pixels cut off on the left
clip:
	ld	(v_a), hl
	add	hl, de
	ld	(v_b), hl			; x1
	ld	a, (v_b + 2)
	bit	7, a
	jr	nz, .Lc_empty		; x1 < 0
	ld	de, 0
	or	a, a
	sbc	hl, de
	jr	z, .Lc_empty		; x1 == 0
	ld	hl, (v_b)
	ld	de, VIEW_STRIDE
	or	a, a
	sbc	hl, de
	jr	c, .Lc_b_ok
	ld	(v_b), de			; x1 = min(x1, 320)
.Lc_b_ok:
	ld	hl, (v_a)
	ld	a, (v_a + 2)
	bit	7, a
	ld	de, 0
	jr	z, .Lc_a_pos
	ex	de, hl			; x0 < 0: cut -x0, start at 0
	or	a, a
	sbc	hl, de
	ld	(v_lclip), hl
	ld	hl, 0
	ld	(v_a), hl
	jr	.Lc_count
.Lc_a_pos:
	ld	(v_lclip), de
	ld	de, VIEW_STRIDE
	or	a, a
	sbc	hl, de
	jr	nc, .Lc_empty		; x0 >= 320
.Lc_count:
	ld	hl, (v_b)
	ld	de, (v_a)
	or	a, a
	sbc	hl, de
	jr	z, .Lc_empty
	jr	c, .Lc_empty
	push	hl
	pop	bc				; count
	ld	hl, (v_row)
	add	hl, de
	ex	de, hl			; de = row + x0
	ld	hl, (v_lclip)
	or	a, 1			; nz: visible
	ret
.Lc_empty:
	xor	a, a			; z
	ret

; ---- fill bc (>= 1, < 65536) bytes at de with a ----------------------------
fillmem:
	ld	(de), a
	dec	bc
	ld	a, b
	or	a, c
	ret	z
	push	de
	pop	hl
	inc	de
	ldir				; copy the first byte forward
	ret

	.section	.bss,"aw",@nobits
v_x:	.space	3
v_y:	.space	3
v_row:	.space	3
v_cx:	.space	3
v_span:	.space	3
v_a:	.space	3
v_b:	.space	3
v_lclip:	.space	3
v_lutp:	.space	3
v_row0:	.space	3			; the row a source row was decoded onto
v_off:	.space	3
v_spanp:	.space	3
v_rowsrc:	.space	3
v_tp:	.space	3
v_spans:	.space	SPAN_MAX * 6	; per span: u24 destination, u24 count
v_tmp:	.space	128			; one literal run, expanded (n <= 127, rounded up)
v_wide:	.space	WIDE		; a chunk of it widened (scale 2/4/8)
v_lutbuf:	.space	256 + 16		; holds a 256-aligned 16-byte page
v_pairbuf:	.space	256 + 256 + 512	; holds the two 256-aligned pair pages
v_pairp:	.space	3
v_h:	.space	1
v_rep:	.space	1
v_s:	.space	1
v_shift:	.space	1
v_nseg:	.space	1
v_n:	.space	1
v_k:	.space	1
v_col:	.space	1
v_nspan:	.space	1
v_spanovf:	.space	1
v_chunk:	.space	1
v_m:	.space	1
