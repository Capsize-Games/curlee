// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Issue #314 float-kernel qemu boot stub (float_crt0.S)
//
// This is a TEST-ONLY copy of runtime/crt0.S (the real boot stub) with one
// addition that makes a float kernel's result observable in a real boot,
// mirroring what tests/freestanding/handoff_crt0.S does for the extern-static
// handoff:
//
//   1. The stub is identical to crt0.S through `call curlee_main`, including
//      the issue-#314 SSE enable (CR0.EM clear, CR0.MP / CR4.OSFXSR /
//      CR4.OSXMMEXCPT set). Everything (multiboot2 header, PVH note, 32->64
//      mode switch, .bss zeroing, GDT, identity page tables) is copied
//      verbatim so the stub boots through the same QEMU paths as a real
//      `curlee build --link` kernel.
//   2. After curlee_main returns, the stub reports the RETURN VALUE through
//      the serial port and QEMU's isa-debug-exit. The fixture
//      (tests/codegen/float_link_boot.curlee) returns the computed F32, so
//      on the x86_64 SysV ABI its bits arrive in %xmm0; the stub prints them
//      as 8 lowercase hex digits over COM1 (captured via `-serial file:`)
//      and then writes 1 to isa-debug-exit (iobase 0xf4), so qemu exits with
//      status (1 << 1) | 1 = 3. scripts/freestanding_ci.sh asserts the serial
//      log holds `e254d850` (the verified VM's bits) AND the exit status is 3:
//      any other bits mean the kernel diverged from the VM (the x87 failure
//      mode from the issue), and any other status means it never returned.

.code32
// Optional multiboot2 header (magic 0xE85250D6) for GRUB / QEMU -kernel.
.section .multiboot2, "a"
.align 8
multiboot2_header:
    .long 0xE85250D6              // magic: multiboot2
    .long 0                       // architecture: i386 (protected mode, 32-bit)
    .long multiboot2_header_end - multiboot2_header
    .long -(0xE85250D6 + 0 + (multiboot2_header_end - multiboot2_header)) // checksum
    // End tag.
    .word 0                       // type: end
    .word 0                       // flags
    .long 8                       // size
multiboot2_header_end:

// PVH ELF note: XEN_ELFNOTE_PHYS32_ENTRY (type 18), entry = _start.
.section .note.Xen, "a", @note
.balign 4
.long 2f - 1f                  // namesz
.long 4f - 3f                  // descsz
.long 18                       // XEN_ELFNOTE_PHYS32_ENTRY
1:
.asciz "Xen"
2:
.balign 4
3:
.long _start                   // physical entry point (< 4 GiB)
4:
.balign 4

.section .text
.global _start
.type _start, @function
_start:
    // Detect entry mode: EFER.LMA (MSR 0xC0000080, bit 10).
    mov $0xC0000080, %ecx
    rdmsr
    test $0x400, %eax
    jnz .Lentry_long_mode

    // ---- 32-bit protected-mode entry (multiboot2) ----
    // 1. Zero .bss (no paging yet; 32-bit addressing).
    movl $__bss_start, %edi
    movl $__bss_end, %ecx
    subl %edi, %ecx
    xorl %eax, %eax
1:
    testl %ecx, %ecx
    jz 2f
    movb %al, (%edi)
    incl %edi
    decl %ecx
    jmp 1b
2:
    // 2. Build identity page tables: PML4[0] -> PDPT -> pd0..pd3 with 2 MiB
    //    identity entries covering the first 4 GiB.
    movl $pdpt, %eax
    orl $0x3, %eax
    movl %eax, pml4
    movl $pd0, %eax
    orl $0x3, %eax
    movl %eax, pdpt
    movl $pd1, %eax
    orl $0x3, %eax
    movl %eax, pdpt + 8
    movl $pd2, %eax
    orl $0x3, %eax
    movl %eax, pdpt + 16
    movl $pd3, %eax
    orl $0x3, %eax
    movl %eax, pdpt + 24
    movl $pd0, %edi
    movl $0, %ecx
3:
    movl %ecx, %eax
    shll $21, %eax
    orl $0x83, %eax            // P | RW | PS (2 MiB page)
    movl %eax, (%edi)          // low 4 bytes
    movl $0, 4(%edi)           // high 4 bytes
    addl $8, %edi
    incl %ecx
    cmpl $2048, %ecx
    jb 3b
    // 3. Enable PAE, EFER.LME, load CR3, enable paging.
    movl %cr4, %eax
    orl $0x20, %eax            // CR4.PAE
    movl %eax, %cr4
    movl $0xC0000080, %ecx
    rdmsr
    orl $0x100, %eax           // EFER.LME
    wrmsr
    movl $pml4, %eax
    movl %eax, %cr3
    movl %cr0, %eax
    orl $0x80000000, %eax      // CR0.PG
    movl %eax, %cr0
    // 4. Load our GDT (64-bit code segment) and far-jump into long mode.
    lgdt gdt_ptr
    ljmp $0x08, $.L64

.code64
.Lentry_long_mode:
    // ---- 64-bit long-mode entry (PVH loader) ----
    // Zero .bss.
    movabs $__bss_start, %rax
    movabs $__bss_end, %rcx
    sub %rax, %rcx
    xor %al, %al
1:
    test %rcx, %rcx
    jz 2f
    movb %al, (%rax)
    inc %rax
    dec %rcx
    jmp 1b
2:
.L64:
    // Common 64-bit path: enable SSE (issue #314; verbatim from crt0.S),
    // set stack, call the entry point, report the F32 result, halt forever.
    mov %cr0, %rax
    and $-5, %rax                 // clear CR0.EM (~4 sign-extended to 64 bits)
    or $0x2, %rax                 // set CR0.MP
    mov %rax, %cr0
    mov %cr4, %rax
    or $0x600, %rax               // CR4.OSFXSR | CR4.OSXMMEXCPT
    mov %rax, %cr4
    movabs $__stack_top, %rsp
    xor %rbp, %rbp

    call curlee_main

    // The fixture returns its F32 result, so the bits arrive in %xmm0
    // (x86_64 SysV ABI). Print them as 8 lowercase hex digits over COM1,
    // most-significant nibble first.
    movd %xmm0, %esi
    movb $0x03, %al               // COM1 LCR: 8N1
    movw $0x3FB, %dx
    outb %al, %dx
    mov $8, %ecx
.Lfloat_hex:
    rol $4, %esi                  // top nibble to the bottom
    mov %sil, %al
    and $0x0F, %al
    cmp $10, %al
    jb .Lfloat_digit
    add $87, %al                  // 10..15 -> 'a'..'f'
    jmp .Lfloat_emit
.Lfloat_digit:
    add $48, %al                  // 0..9 -> '0'..'9'
.Lfloat_emit:
    mov %al, %ah                  // save the char across port switches
    movw $0x3FD, %dx              // COM1 LSR: wait for THR empty
.Lfloat_wait:
    inb %dx, %al
    test $0x20, %al
    jz .Lfloat_wait
    mov %ah, %al
    movw $0x3F8, %dx              // COM1 THR: emit the digit
    outb %al, %dx
    dec %ecx
    jnz .Lfloat_hex

    // Report a clean return through isa-debug-exit: writing value 1 makes
    // qemu exit with status (1 << 1) | 1 = 3, proving the kernel returned.
    mov $1, %eax
    movw $0xF4, %dx
    outl %eax, %dx
    cli
.Lfloat_halt:
    hlt
    jmp .Lfloat_halt

.size _start, . - _start

// GDT for the 32->64 far jump: null, 64-bit code, data.
.section .rodata
.balign 8
gdt:
    .quad 0x0000000000000000
    .quad 0x00AF9A000000FFFF     // 64-bit code (L=1, G=1, base 0, limit 4G)
    .quad 0x00CF92000000FFFF     // data (D=1, G=1, base 0, limit 4G)
gdt_end:
gdt_ptr:
    .word gdt_end - gdt - 1
    .long gdt

// Identity page tables for the 32->64 transition. Zeroed with .bss, then
// populated by the trampoline; unused by the PVH path.
.section .bss
.balign 4096
pml4: .space 4096
pdpt: .space 4096
pd0:  .space 4096
pd1:  .space 4096
pd2:  .space 4096
pd3:  .space 4096

.section .note.GNU-stack, "", @progbits
