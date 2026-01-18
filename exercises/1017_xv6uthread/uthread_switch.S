	.text

/* Switch from current_thread to next_thread. Make next_thread
 * the current_thread, and set next_thread to 0.
 * Use eax as a temporary register; it is caller saved.
 */
	.globl thread_switch
thread_switch:
	/* YOUR CODE HERE */
	// save return address
	call get_eip
	get_eip:
	// save registers
	pushal
	// save esp (current_thread->sp = %esp)
	movl current_thread, %eax
	movl %esp, (%eax)
	// current_thread = next_thread
	movl next_thread, %eax
	movl %eax, current_thread
	// set state to RUNNING (0x1)
	movl $0x1, 0x2004(%eax)
	// restore esp
	movl (%eax), %esp
	// restore registers
	popal
	ret				/* pop return address from stack */
