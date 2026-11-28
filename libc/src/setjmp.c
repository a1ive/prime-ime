/* SPDX-License-Identifier: MPL-2.0 */
#include <setjmp.h>

#if defined(__x86_64__)

/* MS x64 ABI: env in rcx, val in edx. Layout matches the jmp_buf comment. */
__attribute__((naked, returns_twice)) int prime_setjmp(jmp_buf env)
{
    __asm__ volatile(
        "movq %rbx, 0x00(%rcx)\n\t"
        "movq %rbp, 0x08(%rcx)\n\t"
        "movq %rdi, 0x10(%rcx)\n\t"
        "movq %rsi, 0x18(%rcx)\n\t"
        "movq %r12, 0x20(%rcx)\n\t"
        "movq %r13, 0x28(%rcx)\n\t"
        "movq %r14, 0x30(%rcx)\n\t"
        "movq %r15, 0x38(%rcx)\n\t"
        "leaq 8(%rsp), %rdx\n\t"
        "movq %rdx, 0x40(%rcx)\n\t"
        "movq (%rsp), %rdx\n\t"
        "movq %rdx, 0x48(%rcx)\n\t"
        "movdqu %xmm6,  0x50(%rcx)\n\t"
        "movdqu %xmm7,  0x60(%rcx)\n\t"
        "movdqu %xmm8,  0x70(%rcx)\n\t"
        "movdqu %xmm9,  0x80(%rcx)\n\t"
        "movdqu %xmm10, 0x90(%rcx)\n\t"
        "movdqu %xmm11, 0xa0(%rcx)\n\t"
        "movdqu %xmm12, 0xb0(%rcx)\n\t"
        "movdqu %xmm13, 0xc0(%rcx)\n\t"
        "movdqu %xmm14, 0xd0(%rcx)\n\t"
        "movdqu %xmm15, 0xe0(%rcx)\n\t"
        "xorl %eax, %eax\n\t"
        "ret\n\t");
}

__attribute__((naked, noreturn)) void prime_longjmp(jmp_buf env, int val)
{
    __asm__ volatile(
        "movl %edx, %eax\n\t"
        "testl %eax, %eax\n\t"
        "jnz 1f\n\t"
        "incl %eax\n"
        "1:\n\t"
        "movq 0x00(%rcx), %rbx\n\t"
        "movq 0x08(%rcx), %rbp\n\t"
        "movq 0x10(%rcx), %rdi\n\t"
        "movq 0x18(%rcx), %rsi\n\t"
        "movq 0x20(%rcx), %r12\n\t"
        "movq 0x28(%rcx), %r13\n\t"
        "movq 0x30(%rcx), %r14\n\t"
        "movq 0x38(%rcx), %r15\n\t"
        "movdqu 0x50(%rcx), %xmm6\n\t"
        "movdqu 0x60(%rcx), %xmm7\n\t"
        "movdqu 0x70(%rcx), %xmm8\n\t"
        "movdqu 0x80(%rcx), %xmm9\n\t"
        "movdqu 0x90(%rcx), %xmm10\n\t"
        "movdqu 0xa0(%rcx), %xmm11\n\t"
        "movdqu 0xb0(%rcx), %xmm12\n\t"
        "movdqu 0xc0(%rcx), %xmm13\n\t"
        "movdqu 0xd0(%rcx), %xmm14\n\t"
        "movdqu 0xe0(%rcx), %xmm15\n\t"
        "movq 0x40(%rcx), %rsp\n\t"
        "jmpq *0x48(%rcx)\n\t");
}

#elif defined(__aarch64__)

/* AAPCS64: env in x0, val in w1. */
__attribute__((naked, returns_twice)) int prime_setjmp(jmp_buf env)
{
    __asm__ volatile(
        "stp x19, x20, [x0, #0]\n\t"
        "stp x21, x22, [x0, #16]\n\t"
        "stp x23, x24, [x0, #32]\n\t"
        "stp x25, x26, [x0, #48]\n\t"
        "stp x27, x28, [x0, #64]\n\t"
        "stp x29, x30, [x0, #80]\n\t"
        "mov x2, sp\n\t"
        "str x2, [x0, #96]\n\t"
        "stp d8, d9, [x0, #104]\n\t"
        "stp d10, d11, [x0, #120]\n\t"
        "stp d12, d13, [x0, #136]\n\t"
        "stp d14, d15, [x0, #152]\n\t"
        "mov w0, #0\n\t"
        "ret\n\t");
}

__attribute__((naked, noreturn)) void prime_longjmp(jmp_buf env, int val)
{
    __asm__ volatile(
        "ldp x19, x20, [x0, #0]\n\t"
        "ldp x21, x22, [x0, #16]\n\t"
        "ldp x23, x24, [x0, #32]\n\t"
        "ldp x25, x26, [x0, #48]\n\t"
        "ldp x27, x28, [x0, #64]\n\t"
        "ldp x29, x30, [x0, #80]\n\t"
        "ldr x2, [x0, #96]\n\t"
        "mov sp, x2\n\t"
        "ldp d8, d9, [x0, #104]\n\t"
        "ldp d10, d11, [x0, #120]\n\t"
        "ldp d12, d13, [x0, #136]\n\t"
        "ldp d14, d15, [x0, #152]\n\t"
        "cmp w1, #0\n\t"
        "csinc w0, w1, wzr, ne\n\t"
        "br x30\n\t");
}

#else
#error "setjmp/longjmp: unsupported architecture"
#endif
