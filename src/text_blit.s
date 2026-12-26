; ExpanCE text: 8x8 glyphs, one colour, no background.
;
; void text_blit(const char *s, uint8_t *dst, uint8_t color, const uint8_t *font);
;
; dst is the first glyph's top-left in a 320-pixel-wide buffer; font has 8
; bytes a character, the leftmost pixel in bit 7. No clipping. graphx's own
; text handles any width, scale and background a pixel at a time and was the
; largest part of a busy frame. Preserves ix and iy.

	.assume	adl=1

	.section	.text,"ax",@progbits
	.global	_text_blit
	.type	_text_blit,@function

_text_blit:
	push	ix
	push	iy
	ld	ix, 0
	add	ix, sp
	; args: ix+9 s, +12 dst, +15 color, +18 font
	ld	iy, (ix + 9)
	ld	c, (ix + 15)
	ld	de, (ix + 12)
.Lchar:
	ld	a, (iy)
	inc	iy
	or	a, a
	jr	z, .Ldone
	push	de				; this glyph's top-left
	or	a, a
	sbc	hl, hl
	ld	l, a
	add	hl, hl
	add	hl, hl
	add	hl, hl
	ld	de, (ix + 18)
	add	hl, de				; its 8 bytes
	pop	de
	push	de
	ld	b, 8
.Lrow:
	ld	a, (hl)
	inc	hl
	push	hl
	push	de
	or	a, a
	jr	z, .Lnext
	ex	de, hl
.Lpixel:
	add	a, a				; carry = this pixel, zero = none after it
	jr	nc, .Lskip
	ld	(hl), c
.Lskip:
	inc	hl
	or	a, a
	jr	nz, .Lpixel
.Lnext:
	pop	hl
	ld	de, 320
	add	hl, de
	ex	de, hl
	pop	hl
	djnz	.Lrow
	pop	hl
	ld	de, 8
	add	hl, de
	ex	de, hl
	jr	.Lchar
.Ldone:
	pop	iy
	pop	ix
	ret
