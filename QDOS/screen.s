	.sect .text
	.align 2
	.globl _diz_pack_screen_row
	.globl _diz_update_screen_row
	.globl _diz_blit_transparent

; Pack one row of RGB332 pixels into QL mode 8 screen words.
; Arguments are destination, source, four 256-word lookup tables, word count.
; The caller handles partial words and passes a count between 1 and 64.
_diz_pack_screen_row:
	movem.l a2/a3/a4/a5,-(sp)
	move.l 20(sp),a0
	move.l 24(sp),a1
	move.l 28(sp),a2
	move.w 34(sp),d2
	subq.w #1,d2
	lea 512(a2),a3
	lea 1024(a2),a4
	lea 1536(a2),a5
pack_word:
	moveq #0,d0
	move.b (a1)+,d0
	add.w d0,d0
	move.w 0(a2,d0.w),d1
	moveq #0,d0
	move.b (a1)+,d0
	add.w d0,d0
	or.w 0(a3,d0.w),d1
	moveq #0,d0
	move.b (a1)+,d0
	add.w d0,d0
	or.w 0(a4,d0.w),d1
	moveq #0,d0
	move.b (a1)+,d0
	add.w d0,d0
	or.w 0(a5,d0.w),d1
	move.w d1,(a0)+
	dbra d2,pack_word
	movem.l (sp)+,a2/a3/a4/a5
	rts

; Compare groups of four aligned pixels against the last displayed row.
; Only repack and write a screen word when at least one pixel changes.
_diz_update_screen_row:
	movem.l a2/a3/a4/a5/a6,-(sp)
	move.l 24(sp),a0
	move.l 28(sp),a1
	move.l 32(sp),a2
	move.w 38(sp),d2
	move.l 40(sp),a6
	subq.w #1,d2
	lea 512(a2),a3
	lea 1024(a2),a4
	lea 1536(a2),a5
update_word:
	cmpm.l (a6)+,(a1)+
	beq same_word
	subq.l #4,a1
	move.l (a1),-4(a6)
	moveq #0,d0
	move.b (a1)+,d0
	add.w d0,d0
	move.w 0(a2,d0.w),d1
	moveq #0,d0
	move.b (a1)+,d0
	add.w d0,d0
	or.w 0(a3,d0.w),d1
	moveq #0,d0
	move.b (a1)+,d0
	add.w d0,d0
	or.w 0(a4,d0.w),d1
	moveq #0,d0
	move.b (a1)+,d0
	add.w d0,d0
	or.w 0(a5,d0.w),d1
	move.w d1,(a0)+
	dbra d2,update_word
	bra update_done
same_word:
	addq.l #2,a0
	dbra d2,update_word
update_done:
	movem.l (sp)+,a2/a3/a4/a5/a6
	rts

; Copy a clipped rectangle of RGB332 pixels, skipping transparent index 254.
; The two strides are byte distances between the starts of consecutive rows.
_diz_blit_transparent:
	movem.l d3/a2/a3,-(sp)
	move.l 16(sp),a0
	move.l 20(sp),a1
	moveq #0,d1
	move.w 26(sp),d1
	move.w 30(sp),d2
	move.l 32(sp),a2
	move.l 36(sp),a3
	sub.l d1,a2
	sub.l d1,a3
	subq.w #1,d1
	subq.w #1,d2
blit_row:
	move.w d1,d3
blit_pixel:
	move.b (a1)+,d0
	cmp.b #254,d0
	beq transparent_pixel
	move.b d0,(a0)+
	dbra d3,blit_pixel
	bra next_row
transparent_pixel:
	addq.l #1,a0
	dbra d3,blit_pixel
next_row:
	add.l a2,a0
	add.l a3,a1
	dbra d2,blit_row
	movem.l (sp)+,d3/a2/a3
	rts

	.globl _diz_blit_masked_row
; Combine packed Mode 8 scene words with a HUD AND-mask and overlay.
_diz_blit_masked_row:
	move.l a2,-(sp)
	move.l 8(sp),a0
	move.l 12(sp),a1
	move.l 16(sp),a2
	move.w 22(sp),d2
	subq.w #1,d2
masked_word:
	move.w (a1)+,d0
	and.w (a2)+,d0
	or.w (a2)+,d0
	move.w d0,(a0)+
	dbra d2,masked_word
	move.l (sp)+,a2
	rts

	.globl _diz_blit_phase_row
; Reuse the prepacked animation phase for unchanged groups of four pixels.
; Pack only the groups in which a live object or sprite changes the phase.
_diz_blit_phase_row:
	movem.l a2/a3/a4/a5/a6,-(sp)
	move.l 24(sp),a0
	move.l 28(sp),a1
	move.l 32(sp),a2
	move.l 36(sp),a3
	move.l 40(sp),a4
	move.l 44(sp),a5
	move.w 50(sp),d2
	subq.w #1,d2
phase_word:
	move.w (a3)+,d1
	cmpm.l (a2)+,(a1)+
	beq phase_overlay
	subq.l #4,a1
	moveq #0,d0
	move.b (a1)+,d0
	add.w d0,d0
	move.w 0(a4,d0.w),d1
	moveq #0,d0
	move.b (a1)+,d0
	add.w d0,d0
	lea 512(a4),a6
	or.w 0(a6,d0.w),d1
	moveq #0,d0
	move.b (a1)+,d0
	add.w d0,d0
	lea 1024(a4),a6
	or.w 0(a6,d0.w),d1
	moveq #0,d0
	move.b (a1)+,d0
	add.w d0,d0
	lea 1536(a4),a6
	or.w 0(a6,d0.w),d1
phase_overlay:
	and.w (a5)+,d1
	or.w (a5)+,d1
	move.w d1,(a0)+
	dbra d2,phase_word
	movem.l (sp)+,a2/a3/a4/a5/a6
	rts
