/* See COPYRIGHT for copyright information. */

#include <inc/x86.h>
#include <inc/error.h>
#include <inc/string.h>
#include <inc/assert.h>

#include <kern/env.h>
#include <kern/pmap.h>
#include <kern/trap.h>
#include <kern/syscall.h>
#include <kern/console.h>
#include <kern/sched.h>
#include <kern/time.h>
#include <kern/e1000.h>

// Print a string to the system console.
// The string is exactly 'len' characters long.
// Destroys the environment on memory errors.
static void
sys_cputs(const char *s, size_t len)
{
    if (len == 0) {
        return;
    }
    // Check that the user has permission to read memory [s, s+len).
    // Destroy the environment if not.
    user_mem_assert(curenv, s, len, 0);

    // Print the string supplied by the user.
    cprintf("%.*s", len, s);
}

// Read a character from the system console without blocking.
// Returns the character, or 0 if there is no input waiting.
static int
sys_cgetc(void)
{
    return cons_getc();
}

// Returns the current environment's envid.
static envid_t
sys_getenvid(void)
{
    return curenv->env_id;
}

// Destroy a given environment (possibly the currently running environment).
//
// Returns 0 on success, < 0 on error.  Errors are:
//  -E_BAD_ENV if environment envid doesn't currently exist,
//      or the caller doesn't have permission to change envid.
static int
sys_env_destroy(envid_t envid)
{
    int r;
    struct Env *e;

    if ((r = envid2env(envid, &e, 1)) < 0)
        return r;
    env_destroy(e);
    return 0;
}

// Deschedule current environment and pick a different one to run.
static void
sys_yield(void)
{
    sched_yield();
}

// Allocate a new environment.
// Returns envid of new environment, or < 0 on error.  Errors are:
//  -E_NO_FREE_ENV if no free environment is available.
//  -E_NO_MEM on memory exhaustion.
static envid_t
sys_exofork(void)
{
    // Create the new environment with env_alloc(), from kern/env.c.
    // It should be left as env_alloc created it, except that
    // status is set to ENV_NOT_RUNNABLE, and the register set is copied
    // from the current environment -- but tweaked so sys_exofork
    // will appear to return 0.
    struct Env *e;
    int status = env_alloc(&e, curenv->env_id);
    if (status < 0) {
        return status;
    }
    e->env_status = ENV_NOT_RUNNABLE;
    e->env_tf = curenv->env_tf;
    // return 0 in the child
    e->env_tf.tf_regs.reg_eax = 0;
    return e->env_id;
}

// Set envid's env_status to status, which must be ENV_RUNNABLE
// or ENV_NOT_RUNNABLE.
//
// Returns 0 on success, < 0 on error.  Errors are:
//  -E_BAD_ENV if environment envid doesn't currently exist,
//      or the caller doesn't have permission to change envid.
//  -E_INVAL if status is not a valid status for an environment.
static int
sys_env_set_status(envid_t envid, int status)
{
    // Hint: Use the 'envid2env' function from kern/env.c to translate an
    // envid to a struct Env.
    // You should set envid2env's third argument to 1, which will
    // check whether the current environment has permission to set
    // envid's status.

    struct Env *env;
    if (status != ENV_RUNNABLE && status != ENV_NOT_RUNNABLE) {
        warn("%s: invalid status", __func__);
        return -E_INVAL;
    }
    if (envid2env(envid, &env, 1)) {
        warn("%s: envid doesn't exist or caller doesn't have permission", __func__);
        return -E_BAD_ENV;
    }
    env->env_status = status;
    return 0;
}

// Set envid's trap frame to 'tf'.
// tf is modified to make sure that user environments always run at code
// protection level 3 (CPL 3) with interrupts enabled.
//
// Returns 0 on success, < 0 on error.  Errors are:
//  -E_BAD_ENV if environment envid doesn't currently exist,
//      or the caller doesn't have permission to change envid.
static int
sys_env_set_trapframe(envid_t envid, struct Trapframe *tf)
{
    // LAB 5: Your code here.
    // Remember to check whether the user has supplied us with a good
    // address!
    struct Env *env;
    if (envid2env(envid, &env, 1)) {
        warn("%s: envid doesn't exist or caller doesn't have permission", __func__);
        return -E_BAD_ENV;
    }
    env->env_tf = *tf;
    // ensure enable interrupts
    env->env_tf.tf_eflags |= FL_IF;
    // ensure IOPL = 3 if fs, 0 if not
    if (env->env_type == ENV_TYPE_FS) {
        env->env_tf.tf_eflags |= FL_IOPL_3;
    }
    else {
        // force bits to 0
        env->env_tf.tf_eflags &= ~FL_IOPL_3;
    }

    // ensure CPL 3 for all segment registers
    env->env_tf.tf_ds = GD_UD | 3;
    env->env_tf.tf_es = GD_UD | 3;
    env->env_tf.tf_ss = GD_UD | 3;
    env->env_tf.tf_cs = GD_UT | 3;
    return 0;
}

// Set the page fault upcall for 'envid' by modifying the corresponding struct
// Env's 'env_pgfault_upcall' field.  When 'envid' causes a page fault, the
// kernel will push a fault record onto the exception stack, then branch to
// 'func'.
//
// Returns 0 on success, < 0 on error.  Errors are:
//  -E_BAD_ENV if environment envid doesn't currently exist,
//      or the caller doesn't have permission to change envid.
static int
sys_env_set_pgfault_upcall(envid_t envid, void *func)
{
    struct Env *env;
    if (envid2env(envid, &env, 1)) {
        warn("%s: envid doesn't exist or caller doesn't have permission", __func__);
        return -E_BAD_ENV;
    }
    env->env_pgfault_upcall = func;
    return 0;
}

// Allocate a page of memory and map it at 'va' with permission
// 'perm' in the address space of 'envid'.
// The page's contents are set to 0.
// If a page is already mapped at 'va', that page is unmapped as a
// side effect.
//
// perm -- PTE_U | PTE_P must be set, PTE_AVAIL | PTE_W may or may not be set,
//         but no other bits may be set.  See PTE_SYSCALL in inc/mmu.h.
//
// Return 0 on success, < 0 on error.  Errors are:
//  -E_BAD_ENV if environment envid doesn't currently exist,
//      or the caller doesn't have permission to change envid.
//  -E_INVAL if va >= UTOP, or va is not page-aligned.
//  -E_INVAL if perm is inappropriate (see above).
//  -E_NO_MEM if there's no memory to allocate the new page,
//      or to allocate any necessary page tables.
static int
sys_page_alloc(envid_t envid, void *va, int perm)
{
    // Hint: This function is a wrapper around page_alloc() and
    //   page_insert() from kern/pmap.c.
    //   Most of the new code you write should be to check the
    //   parameters for correctness.
    //   If page_insert() fails, remember to free the page you
    //   allocated!

    struct Env *env;
    struct PageInfo *pp;
    if ((uintptr_t)va >= UTOP || !PAGE_ALIGNED(va)) {
        warn("%s: va invalid", __func__);
        return -E_INVAL;
    }
    if (perm & ~(PTE_SYSCALL)) {
        warn("%s: perm invalid", __func__);
        return -E_INVAL;
    }
    if (envid2env(envid, &env, 1)) {
        warn("%s: envid doesn't exist or caller doesn't have permission", __func__);
        return -E_BAD_ENV;
    }
    pp = page_alloc(ALLOC_ZERO);
    if (!pp) {
        warn("%s: no memory to allocate new physical page", __func__);
        return -E_NO_MEM;
    }
    if (page_insert(env->env_pgdir, pp, va, perm | PTE_U)) {
        warn("%s: no memory to allocate Page table", __func__);
        page_free(pp);
        return -E_NO_MEM;
    }
    return 0;
}

// Map the page of memory at 'srcva' in srcenvid's address space
// at 'dstva' in dstenvid's address space with permission 'perm'.
// Perm has the same restrictions as in sys_page_alloc, except
// that it also must not grant write access to a read-only
// page.
//
// Return 0 on success, < 0 on error.  Errors are:
//  -E_BAD_ENV if srcenvid and/or dstenvid doesn't currently exist,
//      or the caller doesn't have permission to change one of them.
//  -E_INVAL if srcva >= UTOP or srcva is not page-aligned,
//      or dstva >= UTOP or dstva is not page-aligned.
//  -E_INVAL is srcva is not mapped in srcenvid's address space.
//  -E_INVAL if perm is inappropriate (see sys_page_alloc).
//  -E_INVAL if (perm & PTE_W), but srcva is read-only in srcenvid's
//      address space.
//  -E_NO_MEM if there's no memory to allocate any necessary page tables.
static int
sys_page_map(envid_t srcenvid, void *srcva,
         envid_t dstenvid, void *dstva, int perm)
{
    // Hint: This function is a wrapper around page_lookup() and
    //   page_insert() from kern/pmap.c.
    //   Again, most of the new code you write should be to check the
    //   parameters for correctness.
    //   Use the third argument to page_lookup() to
    //   check the current permissions on the page.
    struct Env *srcenv;
    struct Env *dstenv;
    struct PageInfo *pp;
    pte_t *srcpte;

    if ((uintptr_t)srcva >= UTOP || !PAGE_ALIGNED(srcva)) {
        warn("%s: invalid srcva", __func__);
        return -E_INVAL;
    }
    if ((uintptr_t)dstva >= UTOP || !PAGE_ALIGNED(dstva)) {
        warn("%s: invalid dstva", __func__);
        return -E_INVAL;
    }
    if (perm & ~(PTE_SYSCALL)) {
        warn("%s: invalid perm", __func__);
        return -E_INVAL;
    }
    if (envid2env(srcenvid, &srcenv, 1)) {
        warn("%s: srcenvid doesn't exist or caller doesn't have permission", __func__);
        return -E_BAD_ENV;
    }
    if (envid2env(dstenvid, &dstenv, 1)) {
        warn("%s: dstenvid doesn't exist or caller doesn't have permission", __func__);
        return -E_BAD_ENV;
    }
    pp = page_lookup(srcenv->env_pgdir, srcva, &srcpte);
    if (!pp) {
        warn("%s: srcva not mapped in srcenv addr space", __func__);
        return -E_INVAL;
    }
    if (!(*srcpte & PTE_P)) {
        // XXX: added to help debugging, not part of original requirements
        warn("%s: srcva not present in srcenv addr space", __func__);
        return -E_INVAL;
    }
    if ((perm & PTE_W) && !(*srcpte & PTE_W)) {
        warn("%s: srcva read-only but perm is W", __func__);
        return -E_INVAL;
    }
    if (page_insert(dstenv->env_pgdir, pp, dstva, perm | PTE_U)) {
        warn("%s: no memory to allocate page tables", __func__);
        return -E_NO_MEM;
    }
    return 0;
}

// Unmap the page of memory at 'va' in the address space of 'envid'.
// If no page is mapped, the function silently succeeds.
//
// Return 0 on success, < 0 on error.  Errors are:
//  -E_BAD_ENV if environment envid doesn't currently exist,
//      or the caller doesn't have permission to change envid.
//  -E_INVAL if va >= UTOP, or va is not page-aligned.
static int
sys_page_unmap(envid_t envid, void *va)
{
    // Hint: This function is a wrapper around page_remove().
    struct Env *env;

    if ((uintptr_t)va >= UTOP || !PAGE_ALIGNED(va)) {
        warn("%s: invalid va", __func__);
        return -E_INVAL;
    }
    if (envid2env(envid, &env, 1)) {
        warn("%s: envid doesn't exist or caller doesn't have permission", __func__);
        return -E_BAD_ENV;
    }
    // note that this will just do nothing silently for an unmapped va; there's
    // no way from the caller to know if the va was unmapped, so just call it a
    // success
    page_remove(env->env_pgdir, va);
    return 0;
}

// Try to send 'value' to the target env 'envid'.
// If srcva < UTOP, then also send page currently mapped at 'srcva',
// so that receiver gets a duplicate mapping of the same page.
//
// The send fails with a return value of -E_IPC_NOT_RECV if the
// target is not blocked, waiting for an IPC.
//
// The send also can fail for the other reasons listed below.
//
// Otherwise, the send succeeds, and the target's ipc fields are
// updated as follows:
//    env_ipc_recving is set to 0 to block future sends;
//    env_ipc_from is set to the sending envid;
//    env_ipc_value is set to the 'value' parameter;
//    env_ipc_perm is set to 'perm' if a page was transferred, 0 otherwise.
// The target environment is marked runnable again, returning 0
// from the paused sys_ipc_recv system call.  (Hint: does the
// sys_ipc_recv function ever actually return?)
//
// If the sender wants to send a page but the receiver isn't asking for one,
// then no page mapping is transferred, but no error occurs.
// The ipc only happens when no errors occur.
//
// Returns 0 on success, < 0 on error.
// Errors are:
//  -E_BAD_ENV if environment envid doesn't currently exist.
//      (No need to check permissions.)
//  -E_IPC_NOT_RECV if envid is not currently blocked in sys_ipc_recv,
//      or another environment managed to send first.
//  -E_INVAL if srcva < UTOP but srcva is not page-aligned.
//  -E_INVAL if srcva < UTOP and perm is inappropriate
//      (see sys_page_alloc).
//  -E_INVAL if srcva < UTOP but srcva is not mapped in the caller's
//      address space.
//  -E_INVAL if (perm & PTE_W), but srcva is read-only in the
//      current environment's address space.
//  -E_NO_MEM if there's not enough memory to map srcva in envid's
//      address space.
static int
sys_ipc_try_send(envid_t envid, uint32_t value, void *srcva, unsigned perm)
{
    struct Env *dstenv;
    struct PageInfo *pp;
    pte_t *pte;
    // don't need to check permissions since this doesn't need to be a child
    if (envid2env(envid, &dstenv, 0)) {
        return -E_BAD_ENV;
    }
    if (!dstenv->env_ipc_recving) {
        return -E_IPC_NOT_RECV;
    }
    assert(dstenv->env_status == ENV_NOT_RUNNABLE);
    dstenv->env_ipc_perm = 0;
    if ((uintptr_t)srcva < UTOP) {
        if (!PAGE_ALIGNED(srcva)) {
            warn("%s: srcva page not aligned", __func__);
            return -E_INVAL;
        }
        if (perm & ~(PTE_SYSCALL)) {
            warn("%s: pte bits not valid", __func__);
            return -E_INVAL;
        }
        pp = page_lookup(curenv->env_pgdir, srcva, &pte);
        if (!pp) {
            warn("%s: srcva not mapped", __func__);
            return -E_INVAL;
        }
        if (!(*pte & PTE_P)) {
            // XXX: added to help debugging, not part of original requirements
            warn("%s: srcva not present", __func__);
            return -E_INVAL;
        }
        // want to map write in dst, but not write for us
        if ((perm & PTE_W) && !(*pte & PTE_W)) {
            warn("%s: src not writable", __func__);
            return -E_INVAL;
        }
        // notably, trying to send when the target isn't waiting on an address
        // isn't an error, but the transfer doesn't happen
        if ((uintptr_t)dstenv->env_ipc_dstva < UTOP) {
            if (page_insert(dstenv->env_pgdir, pp, dstenv->env_ipc_dstva, perm)) {
                return -E_NO_MEM;
            }
            dstenv->env_ipc_perm = perm;
        }
    }
    dstenv->env_ipc_from = curenv->env_id;
    dstenv->env_ipc_value = value;
    dstenv->env_status = ENV_RUNNABLE;
    dstenv->env_ipc_recving = false;
    return 0;
}

// Block until a value is ready.  Record that you want to receive
// using the env_ipc_recving and env_ipc_dstva fields of struct Env,
// mark yourself not runnable, and then give up the CPU.
//
// If 'dstva' is < UTOP, then you are willing to receive a page of data.
// 'dstva' is the virtual address at which the sent page should be mapped.
//
// This function only returns on error, but the system call will eventually
// return 0 on success.
// Return < 0 on error.  Errors are:
//  -E_INVAL if dstva < UTOP but dstva is not page-aligned.
static int
sys_ipc_recv(void *dstva)
{
    if ((uintptr_t)dstva < UTOP) {
        if (!PAGE_ALIGNED(dstva)) {
            warn("%s: dstva not aligned", __func__);
            return -E_INVAL;
        }
        curenv->env_ipc_dstva = dstva;
    }
    else {
        curenv->env_ipc_dstva = (void*)UTOP;
    }
    curenv->env_ipc_recving = true;
    // return success (0) on finish
    curenv->env_tf.tf_regs.reg_eax = 0;
    curenv->env_status = ENV_NOT_RUNNABLE;
    // never returns
    sched_yield();
    return 0;
}

// Return the current time.
static int
sys_time_msec(void)
{
    // LAB 6: Your code here.
    return time_msec();
}

static int
sys_net_send(void *data, uint16_t len) {
    pte_t *pte;
    if (len == 0) {
        // nothing to send
        return 0;
    }
    if (len > MAX_ETHERNET_PACKET_LENGTH) {
        return -E_INVAL;
    }
    if ((uintptr_t)data + len >= UTOP) {
        warn("%s: data buffer invalid", __func__);
        return -E_INVAL;
    }
    for (uint32_t off = 0; off < len; off += PGSIZE) {
        if (!page_lookup(curenv->env_pgdir, (unsigned char*)data + off, &pte)) {
            warn("%s: data buffer unmapped", __func__);
            return -E_INVAL;
        }
        else if (!(*pte & PTE_W)) {
            warn("%s: data buffer not writable", __func__);
            return -E_INVAL;
        }
    }
    if (e1000_tx_packet(data, len) < 0) {
        return -E_QUEUE_FULL;
    }
    return 0;
}

static int
sys_net_recv(void *data, uint16_t *len) {
    int ret;
    pte_t *pte;
    uintptr_t len_end = (uintptr_t)len + sizeof(*len) - 1;
    if (len_end >= UTOP) {
        warn("%s: len pointer invalid", __func__);
        return -E_INVAL;
    }
    if (!page_lookup(curenv->env_pgdir, len, &pte)) {
        warn("%s: len pointer unmapped", __func__);
        return -E_INVAL;
    }
    else if (!(*pte & PTE_W)) {
            warn("%s: len pointer not writable", __func__);
            return -E_INVAL;
    }
    // need to check the case where len straddles a page
    if (PAGE_ALIGNED((uintptr_t)len) != PAGE_ALIGNED(len_end)) {
        if (!page_lookup(curenv->env_pgdir, (void*)len_end, &pte)) {
            warn("%s: len pointer end unmapped", __func__);
            return -E_INVAL;
        }
        else if (!(*pte & PTE_W)) {
            warn("%s: len pointer end not writable", __func__);
            return -E_INVAL;
        }
    }
    if (*len == 0) {
        warn("%s: len was zero", __func__);
        return -E_INVAL;
    }
    if ((uintptr_t)data + *len >= UTOP) {
        warn("%s: data buffer invalid", __func__);
        return -E_INVAL;
    }
    for (uint32_t off = 0; off < *len; off += PGSIZE) {
        if (!page_lookup(curenv->env_pgdir, (unsigned char*)data + off, &pte)) {
            warn("%s: data buffer unmapped", __func__);
            return -E_INVAL;
        }
        else if (!(*pte & PTE_W)) {
            warn("%s: data buffer not writable", __func__);
            return -E_INVAL;
        }
    }
    if ((ret = e1000_rx_packet(data, len)) < 0) {
        if (ret == -1 ) {
            return -E_QUEUE_EMPTY;
        }
        return -E_INVAL;
    }
    return 0;
}

// Dispatches to the correct kernel function, passing the arguments.
int32_t
syscall(uint32_t syscallno, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5)
{
    // Call the function corresponding to the 'syscallno' parameter.
    // Return any appropriate return value.

    switch (syscallno) {
        case SYS_cputs:
            sys_cputs((char*)a1, a2);
            return 0;
        case SYS_cgetc:
            return sys_cgetc();
        case SYS_getenvid:
            return sys_getenvid();
        case SYS_env_destroy:
            return sys_env_destroy(a1);
        case SYS_yield:
            sys_yield();
            return 0;
        case SYS_exofork:
            return sys_exofork();
        case SYS_env_set_status:
            return sys_env_set_status(a1, a2);
        case SYS_page_alloc:
            return sys_page_alloc(a1, (void*)a2, a3);
        case SYS_page_map:
            return sys_page_map(a1, (void*)a2, a3, (void*)a4, a5);
        case SYS_page_unmap:
            return sys_page_unmap(a1, (void*)a2);
        case SYS_env_set_pgfault_upcall:
            return sys_env_set_pgfault_upcall(a1, (void*)a2);
        case SYS_ipc_recv:
            return sys_ipc_recv((void*)a1);
        case SYS_ipc_try_send:
            return sys_ipc_try_send(a1, a2, (void*)a3, a4);
        case SYS_env_set_trapframe:
            return sys_env_set_trapframe(a1, (void*)a2);
        case SYS_time_msec:
            return sys_time_msec();
        case SYS_net_send:
            return sys_net_send((void*)a1, (uint16_t)a2);
        case SYS_net_recv:
            return sys_net_recv((void*)a1, (uint16_t*)a2);
        default:
            return -E_INVAL;
    }
}

