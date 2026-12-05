/* batch 18 (R13b PR 2): an i386 program (ELFCLASS32, EM_386, static, no
   libc) through int $0x80: prints "hello32" and exits with status 42. */
	.globl _start
	.text
_start:
	movl	$4, %eax		/* i386 write */
	movl	$1, %ebx		/* stdout */
	movl	$msg, %ecx
	movl	$8, %edx
	int	$0x80
	movl	$252, %eax		/* i386 exit_group */
	movl	$42, %ebx
	int	$0x80
	hlt
	.section .rodata
msg:	.ascii "hello32\n"
