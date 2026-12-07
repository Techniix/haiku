/* batch 18 (R13b, review of #136): an i386 ET_DYN program (static-pie,
   no interpreter) whose lowest address, 0x70000000, lies above the base
   the loader starts from (0x56555000): the load bias is "negative" and
   must not be taken for a wrap. Position-independent, no relocations;
   writes "high" and exits with 0. */
	.globl _start
	.text
_start:
	call	1f
1:	popl	%ecx
	addl	$(msg - 1b), %ecx	/* write(1, msg, 5) */
	movl	$4, %eax
	movl	$1, %ebx
	movl	$5, %edx
	int	$0x80
	movl	$252, %eax		/* exit_group(0) */
	xorl	%ebx, %ebx
	int	$0x80
	hlt
msg:	.ascii "high\n"
