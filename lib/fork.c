// implement fork from user space

#include <inc/string.h>
#include <inc/lib.h>

// PTE_COW marks copy-on-write page table entries.
// It is one of the bits explicitly allocated to user processes (PTE_AVAIL).
#define PTE_COW     0x800

//
// Custom page fault handler - if faulting page is copy-on-write,
// map in our own private writable copy.
//
static void
pgfault(struct UTrapframe *utf)
{
    void *addr = ROUNDDOWN((void *) utf->utf_fault_va, PGSIZE);
    uint32_t err = utf->utf_err;
    int perm = PTE_P | PTE_W | PTE_U;
    int r;

    // Check that the faulting access was (1) a write, and (2) to a
    // copy-on-write page.  If not, panic.
    // Hint:
    //   Use the read-only page table mappings at uvpt
    //   (see <inc/memlayout.h>).

    volatile pte_t pte = PTEORNULL(addr);
    // write and protection violation and COW page
    if (!((err & PF_ERR_P) && (err & PF_ERR_WR) && (pte & PTE_COW))) {
        cprintf("addr: 0x%x\n", utf->utf_fault_va);
        cprintf("err: 0x%x\n", err);
        cprintf("pte: 0x%x\n", pte);
        panic("fork user pgfault: not a write and COW page\n");
    }

    // Allocate a new page, map it at a temporary location (PFTEMP),
    // copy the data from the old page to the new page, then move the new
    // page to the old page's address.
    // Hint:
    //   You should make three system calls.
    if (sys_page_alloc(0, (void*)PFTEMP, perm)) {
        panic("fork user pgfault: sys_page_alloc fail\n");
    }
    memcpy((void*)PFTEMP, addr, PGSIZE);
    if (sys_page_map(0, (void*)PFTEMP, 0, addr, perm)) {
        panic("fork user pgfault: sys_page_map fail\n");
    }
    if (sys_page_unmap(0, (void*)PFTEMP)) {
        panic("fork user pgfault: sys_page_unmap fail\n");
    }
}

//
// Map our virtual page pn (address pn*PGSIZE) into the target envid
// at the same virtual address.  If the page is writable or copy-on-write,
// the new mapping must be created copy-on-write, and then our mapping must be
// marked copy-on-write as well.  (Exercise: Why do we need to mark ours
// copy-on-write again if it was already copy-on-write at the beginning of
// this function?)
//
// Returns: 0 on success, < 0 on error.
// It is also OK to panic on error.
//
static int
duppage(envid_t childid, unsigned pn)
{
    uintptr_t va = pn*PGSIZE;
    volatile pte_t pte = PTEORNULL(va);
    int perm = PTE_P | PTE_U;

    if (va >= UXSTACKTOP - PGSIZE && va < UXSTACKTOP) {
        // instead allocate a new page for the child's user exception stack
        // this CANNOT be COW, since the exception handler itself would fault
        // recursively
        if (sys_page_alloc(childid, (void*)va, PTE_U | PTE_P | PTE_W)) {
            panic("duppage: sys_page_alloc failure\n");
        }
        return 0;
    }
    if (!(pte & PTE_P)) {
        // nothing to do
        return 0;
    }
    if (pte & PTE_COW && pte & PTE_SHARE) {
        panic("PTE can't be both COW and SHARE");
    }
    if (pte & PTE_SHARE) {
        // copy all the permission bits (including PTE_SHARE itself)
        perm = pte & PTE_SYSCALL;
    }
    else if ((pte & (PTE_COW | PTE_W))) {
        // if the parent is writable or COW, the child also needs to be COW
        perm |= PTE_COW;
    }
    // map child page to point to the shared parent phys addr
    if (sys_page_map(0, (void*)va, childid, (void*)va, perm)) {
        panic("duppage: sys_page_map failure\n");
    }
    if (perm | PTE_COW) {
        // now mark the parent environment to be COW also
        // need to do this AFTER the child since the parent is currently
        // executing; if we did it before and it faulted before inserting the
        // child page (e.g. we're operating on our user stack pages), then we
        // would end up in a state where our side isn't COW anymore and changes
        // on our side reflect in the child, even though the child didn't write
        // anything yet
        if (sys_page_map(0, (void*)va, 0, (void*)va, perm)) {
            panic("duppage: sys_page_map 2 failure\n");
        }
    }
    return 0;
}

//
// User-level fork with copy-on-write.
// Set up our page fault handler appropriately.
// Create a child.
// Copy our address space and page fault handler setup to the child.
// Then mark the child as runnable and return.
//
// Returns: child's envid to the parent, 0 to the child, < 0 on error.
// It is also OK to panic on error.
//
// Hint:
//   Use uvpd, uvpt, and duppage.
//   Remember to fix "thisenv" in the child process.
//   Neither user exception stack should ever be marked copy-on-write,
//   so you must allocate a new page for the child's user exception stack.
//
envid_t
fork(void)
{
    set_pgfault_handler(pgfault);
    // child execution will resume after this once it's set to runnable
    envid_t envid = sys_exofork();
    if (envid < 0) {
        panic("fork: failed to create child\n");
    }
    if (envid == 0) {
        // child (now executing so pages are set up and pgfault handler
        // installed)
        thisenv = &envs[ENVX(sys_getenvid())];
    }
    else {
        // parent (envid has child envid)
        // copy pages into child (except UXSTACK)
        for (unsigned i = 0; i < PGNUM(UTOP); i++) {
            duppage(envid, i);
        }
        // our pages are copied in and UXSTACKTOP setup, so the handler should
        // be the same in the child (no need to set _pgfault_handler in child)
        if (sys_env_set_pgfault_upcall(envid, thisenv->env_pgfault_upcall)) {
            panic("fork: can't set pgfault upcall\n");
        }
        // child is now ready to run
        if (sys_env_set_status(envid, ENV_RUNNABLE)) {
            panic("fork: can't set env status\n");
        }
    }
    return envid;
}

// Challenge!
int
sfork(void)
{
    panic("sfork not implemented");
    return -E_INVAL;
}
