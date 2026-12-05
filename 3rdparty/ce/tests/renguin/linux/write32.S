/* batch 18 (R13b PR 2): an i386 program that writes "x" to stdout with
   int $0x80 and exits with the negated result when the write failed (1 for
   EPERM), 0 when it wrote. libc-seccomp-i386 runs it under a filter. */
	.globl _start
	.text
_start:
	movl	$4, %eax		/* i386 write */
	movl	$1, %ebx
	movl	$msg, %ecx
	movl	$1, %edx
	int	$0x80
	xorl	%ebx, %ebx
	cmpl	$0, %eax
	jge	1f
	negl	%eax
	movl	%eax, %ebx
1:	movl	$252, %eax		/* i386 exit_group */
	int	$0x80
	hlt
	.section .rodata
msg:	.ascii "x"
