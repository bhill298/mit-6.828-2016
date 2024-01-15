/* See COPYRIGHT for copyright information. */

#include <inc/mmu.h>
#include <inc/memlayout.h>
#include <inc/trap.h>

#include <kern/picirq.h>


###################################################################
# exceptions/interrupts
###################################################################

/* TRAPHANDLER defines a globally-visible function for handling a trap.
 * It pushes a trap number onto the stack, then jumps to _alltraps.
 * Use TRAPHANDLER for traps where the CPU automatically pushes an error code.
 *
 * You shouldn't call a TRAPHANDLER function from C, but you may
 * need to _declare_ one in C (for instance, to get a function pointer
 * during IDT setup).  You can declare the function with
 *   void NAME();
 * where NAME is the argument passed to TRAPHANDLER.
 */
#define TRAPHANDLER(name, num)						\
	.globl name;		/* define global symbol for 'name' */	\
	.type name, @function;	/* symbol type is function */		\
	.align 2;		/* align function definition */		\
	name:			/* function starts here */		\
	pushl $(num);							\
	jmp _alltraps

/* Use TRAPHANDLER_NOEC for traps where the CPU doesn't push an error code.
 * It pushes a 0 in place of the error code, so the trap frame has the same
 * format in either case.
 */
#define TRAPHANDLER_NOEC(name, num)					\
	.globl name;							\
	.type name, @function;						\
	.align 2;							\
	name:								\
	pushl $0;							\
	pushl $(num);							\
	jmp _alltraps

.text

TRAPHANDLER_NOEC(vector0, T_DIVIDE)
TRAPHANDLER_NOEC(vector1, T_DEBUG)
TRAPHANDLER_NOEC(vector2, T_NMI)
TRAPHANDLER_NOEC(vector3, T_BRKPT)
TRAPHANDLER_NOEC(vector4, T_OFLOW)
TRAPHANDLER_NOEC(vector5, T_BOUND)
TRAPHANDLER_NOEC(vector6, T_ILLOP)
TRAPHANDLER_NOEC(vector7, T_DEVICE)
TRAPHANDLER(vector8, T_DBLFLT)
TRAPHANDLER(vector9, 9)
TRAPHANDLER(vector10, T_TSS)
TRAPHANDLER(vector11, T_SEGNP)
TRAPHANDLER(vector12, T_STACK)
TRAPHANDLER(vector13, T_GPFLT)
TRAPHANDLER(vector14, T_PGFLT)
TRAPHANDLER(vector15, 15)
TRAPHANDLER_NOEC(vector16, T_FPERR)
TRAPHANDLER_NOEC(vector17, T_ALIGN)
TRAPHANDLER_NOEC(vector18, T_MCHK)
TRAPHANDLER_NOEC(vector19, 19)
TRAPHANDLER_NOEC(vector20, 20)
TRAPHANDLER_NOEC(vector21, 21)
TRAPHANDLER_NOEC(vector22, 22)
TRAPHANDLER_NOEC(vector23, 23)
TRAPHANDLER_NOEC(vector24, 24)
TRAPHANDLER_NOEC(vector25, 25)
TRAPHANDLER_NOEC(vector26, 26)
TRAPHANDLER_NOEC(vector27, 28)
TRAPHANDLER_NOEC(vector28, 28)
TRAPHANDLER_NOEC(vector29, 29)
TRAPHANDLER_NOEC(vector30, 30)
TRAPHANDLER_NOEC(vector31, 31)
TRAPHANDLER_NOEC(vector_syscall, T_SYSCALL)
TRAPHANDLER_NOEC(vector_default, T_DEFAULT)
// no error codes for external interrupts; numbered 0-15
TRAPHANDLER_NOEC(irq0, IRQ_OFFSET+0)
TRAPHANDLER_NOEC(irq1, IRQ_OFFSET+1)
TRAPHANDLER_NOEC(irq2, IRQ_OFFSET+2)
TRAPHANDLER_NOEC(irq3, IRQ_OFFSET+3)
TRAPHANDLER_NOEC(irq4, IRQ_OFFSET+4)
TRAPHANDLER_NOEC(irq5, IRQ_OFFSET+5)
TRAPHANDLER_NOEC(irq6, IRQ_OFFSET+6)
TRAPHANDLER_NOEC(irq7, IRQ_OFFSET+7)
TRAPHANDLER_NOEC(irq8, IRQ_OFFSET+8)
TRAPHANDLER_NOEC(irq9, IRQ_OFFSET+9)
TRAPHANDLER_NOEC(irq10, IRQ_OFFSET+10)
TRAPHANDLER_NOEC(irq11, IRQ_OFFSET+11)
TRAPHANDLER_NOEC(irq12, IRQ_OFFSET+12)
TRAPHANDLER_NOEC(irq13, IRQ_OFFSET+13)
TRAPHANDLER_NOEC(irq14, IRQ_OFFSET+14)
TRAPHANDLER_NOEC(irq15, IRQ_OFFSET+15)

.globl _alltraps
_alltraps:
// everything below tf_trapno is already present
// push  16-bit padding + ds
pushl %ds
// 16-bit padding + es
pushl %es
// PushRegs
pushal
// load GD_KD int %ds and %es
movw $GD_KD, %ax
movw %ax, %ds
movw %ax, %es
// struct Trapframe* as an argument
pushl %esp
call trap
// never returns
spin: jmp spin

.data
.globl vectors
vectors:
.long vector0
.long vector1
.long vector2
.long vector3
.long vector4
.long vector5
.long vector6
.long vector7
.long vector8
.long vector9
.long vector10
.long vector11
.long vector12
.long vector13
.long vector14
.long vector15
.long vector16
.long vector17
.long vector18
.long vector19
.long vector20
.long vector21
.long vector22
.long vector23
.long vector24
.long vector25
.long vector26
.long vector27
.long vector28
.long vector29
.long vector30
.long vector31

.globl irqs
irqs:
.long irq0
.long irq1
.long irq2
.long irq3
.long irq4
.long irq4
.long irq6
.long irq7
.long irq8
.long irq9
.long irq10
.long irq11
.long irq12
.long irq13
.long irq14
.long irq15
