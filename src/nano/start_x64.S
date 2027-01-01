/*
 * Freestanding x86-64 Linux entry point, raw syscall wrappers, and tiny memory
 * helpers for holywisp-nano. Zero libc and zero libgcc dependencies.
 */
.text

.global _start
.type _start, @function
_start:
	xorl %ebp, %ebp
	movq (%rsp), %rdi          /* argc */
	leaq 8(%rsp), %rsi         /* argv */
	leaq 8(%rsi, %rdi, 8), %rdx /* envp */
	andq $-16, %rsp
	call nano_main
	movq %rax, %rdi            /* exit code */
	movl $231, %eax            /* SYS_exit_group */
	syscall
	ud2
.size _start, . - _start

.global sys_syscall0
.type sys_syscall0, @function
sys_syscall0:
	movq %rdi, %rax
	syscall
	ret
.size sys_syscall0, . - sys_syscall0

.global sys_syscall1
.type sys_syscall1, @function
sys_syscall1:
	movq %rdi, %rax
	movq %rsi, %rdi
	syscall
	ret
.size sys_syscall1, . - sys_syscall1

.global sys_syscall2
.type sys_syscall2, @function
sys_syscall2:
	movq %rdi, %rax
	movq %rsi, %rdi
	movq %rdx, %rsi
	syscall
	ret
.size sys_syscall2, . - sys_syscall2

.global sys_syscall3
.type sys_syscall3, @function
sys_syscall3:
	movq %rdi, %rax
	movq %rsi, %rdi
	movq %rdx, %rsi
	movq %rcx, %rdx
	syscall
	ret
.size sys_syscall3, . - sys_syscall3

.global sys_syscall4
.type sys_syscall4, @function
sys_syscall4:
	movq %rdi, %rax
	movq %rsi, %rdi
	movq %rdx, %rsi
	movq %rcx, %rdx
	movq %r8, %r10
	syscall
	ret
.size sys_syscall4, . - sys_syscall4

.global sys_syscall5
.type sys_syscall5, @function
sys_syscall5:
	movq %rdi, %rax
	movq %rsi, %rdi
	movq %rdx, %rsi
	movq %rcx, %rdx
	movq %r8, %r10
	movq %r9, %r8
	syscall
	ret
.size sys_syscall5, . - sys_syscall5

.global sys_syscall6
.type sys_syscall6, @function
sys_syscall6:
	movq %rdi, %rax
	movq %rsi, %rdi
	movq %rdx, %rsi
	movq %rcx, %rdx
	movq %r8, %r10
	movq %r9, %r8
	movq 8(%rsp), %r9
	syscall
	ret
.size sys_syscall6, . - sys_syscall6

/*
 * Provide memcpy/memset/memmove aliases alongside nano_memcpy/nano_memset so
 * compiler-emitted block moves or zero-inits under -Os never pull in libc.
 */
.global nano_memcpy
.global memcpy
.type nano_memcpy, @function
.type memcpy, @function
nano_memcpy:
memcpy:
	movq %rdi, %rax
	movq %rdx, %rcx
	cld
	rep movsb
	ret
.size nano_memcpy, . - nano_memcpy

.global nano_memset
.global memset
.type nano_memset, @function
.type memset, @function
nano_memset:
memset:
	movq %rdi, %r8
	movl %esi, %eax
	movq %rdx, %rcx
	cld
	rep stosb
	movq %r8, %rax
	ret
.size nano_memset, . - nano_memset

.global nano_memmove
.global memmove
.type nano_memmove, @function
.type memmove, @function
nano_memmove:
memmove:
	movq %rdi, %rax
	testq %rdx, %rdx
	je 2f
	cmpq %rsi, %rdi
	jbe 1f
	leaq -1(%rsi, %rdx), %rsi
	leaq -1(%rdi, %rdx), %rdi
	movq %rdx, %rcx
	std
	rep movsb
	cld
	ret
1:
	movq %rdx, %rcx
	cld
	rep movsb
2:
	ret
.size nano_memmove, . - nano_memmove

.section .note.GNU-stack,"",@progbits
