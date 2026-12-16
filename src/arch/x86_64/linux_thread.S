.text
.globl webp_linux_clone_worker
.type webp_linux_clone_worker, @function
webp_linux_clone_worker:
	# args: flags, aligned child stack top, tid, entry, context
	sub $16, %rsi
	mov %rcx, (%rsi)
	mov %r8, 8(%rsi)
	mov %rdx, %r10
	xor %r8d, %r8d
	mov $56, %eax
	syscall
	test %rax, %rax
	jne .Lclone_return
	mov 8(%rsp), %rdi
	call *(%rsp)
	xor %edi, %edi
	mov $60, %eax
	syscall
	ud2
.Lclone_return:
	ret
.size webp_linux_clone_worker, .-webp_linux_clone_worker
.section .note.GNU-stack,"",@progbits
