#include <kern/e1000.h>
#include <kern/pmap.h>
#include <inc/string.h>

// in order from LSB to MSB 52:54:00:12:34:56
const unsigned char e1000_mac_addr[6] = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 };
volatile uint32_t *e1000_bar0;
#define e1000_reg(reg) e1000_bar0[(reg) / 4]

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
    static_assert(E1000_TDLEN_LEN % 128 == 0);
    // since we allocate one page
    static_assert(E1000_TDLEN_LEN <= PGSIZE);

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
    // in bytes; must be multiple of 128; each descriptor is 16 bytes
    e1000_reg(E1000_TDLEN) = E1000_TDLEN_LEN;
    // ensure they are both 0 (should be initialized to 0 at startup)
    // these are an index into the descriptor array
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

static void rx_init()
{
    struct PageInfo *pp;
    physaddr_t pp_pa;
    void *vp;

    static_assert(sizeof(e1000_rx_desc) == 16);
    static_assert(E1000_RDLEN_LEN % 128 == 0);
    // since we allocate one page
    static_assert(E1000_RDLEN_LEN <= PGSIZE);

    // allocate a region of memory for the receive descriptor list
    // needs to be aligned on a paragraph (16-byte) boundary; it will be due to being page-aligned
    pp = page_alloc(ALLOC_ZERO);
    if (!pp) {
        panic("Couldn't allocate physical memory for %s", __func__);
    }
    pp_pa = page2pa(pp);
    vp = KADDR(pp_pa);
    e1000_rx_desc_list = vp;

    // When writing to this register, always write low-to-high. When clearing this register, always clear high-to-low.
    e1000_rah_register rah = { 0 };
    rah.addr = *(uint16_t*)&e1000_mac_addr[4];;
    rah.flags.av = 1;
    e1000_reg(E1000_RAL(0)) = *(uint32_t*)&e1000_mac_addr[0];
    e1000_reg(E1000_RAH(0)) = rah.bits;
    // initialize to 0, entries can be added to this table as desired.
    e1000_reg(E1000_MTA) = 0;

    // disable all interrupts for now
    e1000_ims_register ims = { 0 };
    ims.txdw = 1;
    ims.txqe = 1;
    ims.lsc = 1;
    ims.rxseq = 1;
    ims.rxdmt0 = 1;
    ims.rxo = 1;
    ims.rxt0 = 1;
    ims.mdac = 1;
    ims.rxcfg = 1;
    ims.phyint = 1;
    ims.gpi = 0b11;
    e1000_reg(E1000_IMS) = ims.bits;

    // if using the Receive Descriptor Minimum Threshold Interrupt, the Receive Delay Timer (RDTR) register
    // should be initialized with the desired delay time.
    // disable the interrupt for now
    e1000_reg(E1000_RDTR) = 0;
    // minimum delay between interrupts in 256 ns increments (disable for now)
    e1000_reg(E1000_ITR) = 0;

    // set up receive descriptor list pointer and length
    e1000_reg(E1000_RDBAL) = (uint32_t)pp_pa;
    e1000_reg(E1000_RDBAH) = 0;
    e1000_reg(E1000_RDLEN) = E1000_RDLEN_LEN;
    // head should point to the first valid receive descriptor and tail should point to one descriptor beyond the last valid
    // tail should still point to an area in the descriptor ring (somewhere between RDBA and RDBA + RDLEN).
    // This is because tail points to the location where software writes the first new descriptor.
    e1000_reg(E1000_RDH) = 0;
    e1000_reg(E1000_RDT) = E1000_NUM_RX_DESCRIPTORS - 1;

    // allocate packet data pages
    for (int i = 0; i < ARRAY_SIZE(e1000_rx_packet_data_pages); i++) {
        // contents will be copied to user, so needs to be zeroed out
        pp = page_alloc(ALLOC_ZERO);
        if (!pp) {
            panic("Couldn't allocate physical memory for %s", __func__);
        }
        e1000_rx_packet_data_pages[i] = KADDR(page2pa(pp));
    }
    for (int i = 0; i < E1000_NUM_RX_DESCRIPTORS; i++) {
        // initialize address
        e1000_rx_desc_list[i].addr = PADDR(e1000_rx_data_addr(i));
        // mark as not received
        e1000_rx_desc_list[i].status.dd = 0;
    }

    // Program the Receive Control (RCTL) register with appropriate values and enable the receiver
    e1000_rctl_register rctl = { 0 };
    // enable receiver
    rctl.en = 1;
    // disable jumbo frames
    rctl.lpe = 0;
    // loopback mode disable
    rctl.lbm = 0b00;
    // 1/2 threshold size
    rctl.rdmts = 0b00;
    // ignore multicast offset
    rctl.mo = 0;
    // enable broadcast packets
    rctl.bam = 1;
    // set packet size to 2048 (1/2 page size)
    rctl.bsize = 0b00;
    rctl.bsex = 0;
    // strip the ethernet crc
    rctl.secrc = 1;
    e1000_reg(E1000_RCTL) = rctl.bits;
}

void flush_pending_descriptors() {
    // write FPD field
    e1000_reg(E1000_RDTR) = e1000_reg(E1000_RDTR) | (1<<31);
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
    rx_init();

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

int e1000_rx_packet(void *data, uint16_t *len) {
    // return 0 on success, -1 if there is no packet to retrieve, -2 if the passed in length was not long enough
    static uint16_t rx_head = 0;
    // the RDH register cannot be reliably read from software, so in order to determine if a packet has been delivered
    // to this descriptor's packet buffer, you'll have to read the DD status bit in the descriptor. If the DD bit is
    // set, you can copy the packet data out of that descriptor's packet buffer and then tell the card that the
    // descriptor is free by updating the queue's tail index, RDT. If the DD bit isn't set, then no packet has been
    // received.
    if (e1000_rx_desc_list[rx_head].status.dd == 1) {
        if (e1000_rx_desc_list[rx_head].status.eop == 0) {
            panic("Received unexpected jumbo frame\n");
        }
        uint16_t written_len = e1000_rx_desc_list[rx_head].len;
        if (written_len > *len) {
            warn("%s: Buffer passed was too small\n", __func__);
            return -2;
        }
        // descriptor has been written to
        memcpy(data, e1000_rx_data_addr(rx_head), written_len);
        *len = written_len;
        rx_head = (rx_head + 1) % E1000_NUM_RX_DESCRIPTORS;
        e1000_reg(E1000_RDT) = rx_head;
        return 0;
    }
    return -1;
}