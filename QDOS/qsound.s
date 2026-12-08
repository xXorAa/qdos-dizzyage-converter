	.sect .text
	.align 2
	.globl _diz_qsound_write

; AY.WRALL takes a 14-byte register block in A1.
_diz_qsound_write:
	movem.l d3/d4/d5/d6/d7/a2/a3/a4/a5/a6,-(sp)
	move.l 44(sp),a0
	move.l 48(sp),a1
	moveq #3,d0
	jsr (a0)
	movem.l (sp)+,d3/d4/d5/d6/d7/a2/a3/a4/a5/a6
	rts
