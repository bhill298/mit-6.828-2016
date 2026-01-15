#include <kern/e1000.h>
#include <kern/pmap.h>
#include <inc/string.h>

static void tx_test() {
    // make E1000_DEBUG=TXERR,TX qemu
    const int to_send = 128;
    const int packet_size = 42;
    unsigned char x[packet_size];
    for (int i = 0; i < packet_size; i++) {
        x[i] = i;
    }
    cprintf("Sending %i packets\n", to_send);
    for (int i = 0; i < 128; i++) {
        cprintf("sent packet return value: %i\n", e1000_tx_packet(x, sizeof(x)));
    }
}

static void tx_init()
{
    struct PageInfo *pp;
    physaddr_t pp_pa;
    void *vp;

    static_assert(sizeof(e1000_tx_desc) == 16);
    static_assert(sizeof(e1000_packet_data_page) <= PGSIZE);

    // allocate a region of memory for the transmit descriptor list
    // needs to be aligned on a paragraph (16-byte) boundary; it will be due to being page-aligned
    pp = page_alloc(ALLOC_ZERO);
    if (!pp) {
        panic("Couldn't allocate physical memory for %s", __func__);
    }
    pp_pa = page2pa(pp);
    vp = KADDR(pp_pa);
    e1000_tx_desc_list = vp;
    e1000_reg(E1000_TDBAL) = (uint32_t)pp_pa;
    e1000_reg(E1000_TDBAH) = 0;
    assert(E1000_TDLEN_LEN % 128 == 0);
    // since we allocate one page
    assert(E1000_TDLEN_LEN <= PGSIZE);
    // in bytes; must be multiple of 128; each descriptor is 16 bytes
    e1000_reg(E1000_TDLEN) = E1000_TDLEN_LEN;
    // ensure they are both 0 (should be initialized to 0 at startup)
    e1000_reg(E1000_TDH) = 0;
    e1000_reg(E1000_TDT) = 0;
    e1000_tctl tctl = { 0 };
    tctl.en = 1;
    tctl.psp = 1;
    tctl.ct = 0x10; // doesn't actually matter for us in full duplex mode
    tctl.cold = 0x40;
    e1000_reg(E1000_TCTL) = tctl.bits;
    e1000_tipg tipg = { 0 };
    tipg.ipgt = 10;
    tipg.ipgr1 = 8; // doesn't actually matter for us in full duplex mode
    tipg.ipgr2 = 6; // doesn't actually matter for us in full duplex mode
    e1000_reg(E1000_TIPG) = tipg.bits;

    // allocate packet data pages
    for (int i = 0; i < ARRAY_SIZE(e1000_tx_packet_data_pages); i++) {
        // no need to zero out
        pp = page_alloc(0);
        if (!pp) {
            panic("Couldn't allocate physical memory for %s", __func__);
        }
        e1000_tx_packet_data_pages[i] = KADDR(page2pa(pp));
    }
    for (int i = 0; i < E1000_NUM_TX_DESCRIPTORS; i++) {
        // mark as free
        e1000_tx_desc_list[i].status.dd = 1;
        // initialize address
        e1000_tx_desc_list[i].addr = PADDR(e1000_tx_data_addr(i));
    }
}

int e1000_attach(struct pci_func *pcif)
{
    // this sends the pci command to start the device at the bus:dev.fn
    // then it queries the BARs and saves them to pcif->reg_base and pcif->reg_size
    pci_func_enable(pcif);

    // create a virtual memory mapping for the E1000's BAR 0
    // by calling mmio_map_region
    assert(pcif->reg_base[0] != 0);
    assert(pcif->reg_size[0] != 0);
    // map region mmio and get a virtual address mapping for it in the MMIO region
    // can't access directly with KADDR, since it is at a high physical addr
    e1000_bar0 = mmio_map_region(pcif->reg_base[0], pcif->reg_size[0]);
    cprintf("e1000 BAR0 mapped at va -> pa: %p -> %p\n", e1000_bar0, pcif->reg_base[0]);
    // indicates a full duplex link is up at 1000 MB/s, among other things
    assert(e1000_reg(E1000_STATUS) == 0x80080783);

    tx_init();

    // > 0 indicates success (the return value itself is unused)
    return 1;
}

// Write a function to transmit a packet by checking that the next descriptor is free, copying the packet data into the
// next descriptor, and updating TDT. Make sure you handle the transmit queue being full.
int e1000_tx_packet(void *data, uint16_t len) {
    // return 0 on success, -1 if transmit queue is full, panic otherwise
    // head is tracked based on dd bits (if 0, free)
    static uint16_t tx_tail = 0;
    if (len > MAX_ETHERNET_PACKET_LENGTH) {
        panic("tried to transfer a packet that was too long %s", __func__);
    }
    if (e1000_tx_desc_list[tx_tail].status.dd == 0) {
        return -1;
    }
    // copy data
    memcpy(e1000_tx_data_addr(tx_tail), data, len);
    e1000_tx_desc_list[tx_tail].len = len;
    // mark descriptor as in use
    e1000_tx_desc_list[tx_tail].status.dd = 0;
    // clear cmd
    e1000_tx_desc_list[tx_tail].cmd.bits = 0;
    // write dd bit when done
    e1000_tx_desc_list[tx_tail].cmd.rs = 1;
    // interrupt delay enable
    e1000_tx_desc_list[tx_tail].cmd.ide = 1;
    // last packet (only sending one)
    e1000_tx_desc_list[tx_tail].cmd.eop = 1;
    tx_tail = (tx_tail + 1) % E1000_NUM_TX_DESCRIPTORS;
    e1000_reg(E1000_TDT) = tx_tail;
    return 0;
}