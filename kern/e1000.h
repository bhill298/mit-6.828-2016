#ifndef JOS_KERN_E1000_H
#define JOS_KERN_E1000_H

#include <inc/types.h>
#include <inc/mmu.h>
#include <kern/pci.h>
#include <kern/pmap.h>
#include <inc/ns.h>

/* Register Set. (82543, 82544)
 *
 * Registers are defined to be 32 bits and  should be accessed as 32 bit values.
 * These registers are physically located on the NIC, but are mapped into the
 * host memory address space.
 *
 * RW - register is both readable and writable
 * RO - register is read only
 * WO - register is write only
 * R/clr - register is read only and is cleared when read
 * A - register array
 */
#define E1000_STATUS   0x00008  /* Device Status - RO */
#define E1000_ITR      0x000C4  /* Interrupt Throttling Rate - RW */
#define E1000_IMS      0x000D0  /* Interrupt Mask Set - RW */
#define E1000_RCTL     0x00100  /* RX Control - RW */
#define E1000_TCTL     0x00400  /* TX Control - RW */
#define E1000_TIPG     0x00410  /* TX Inter-packet gap - RW */
#define E1000_RDBAL    0x02800  /* RX Descriptor Base Address Low - RW */
#define E1000_RDBAH    0x02804  /* RX Descriptor Base Address High - RW */
#define E1000_RDLEN    0x02808  /* RX Descriptor Length - RW */
#define E1000_RDH      0x02810  /* RX Descriptor Head - RW */
#define E1000_RDT      0x02818  /* RX Descriptor Tail - RW */
#define E1000_RDTR     0x02820  /* RX Delay Timer - RW */
#define E1000_TDBAL    0x03800  /* TX Descriptor Base Address Low - RW */
#define E1000_TDBAH    0x03804  /* TX Descriptor Base Address High - RW */
#define E1000_TDLEN    0x03808  /* TX Descriptor Length - RW */
#define E1000_TDH      0x03810  /* TX Descriptor Head - RW */
#define E1000_TDT      0x03818  /* TX Descripotr Tail - RW */
#define E1000_TIDV     0x03820  /* TX Interrupt Delay Value - RW */
#define E1000_MTA      0x05200  /* Multicast Table Array - RW Array */
#define E1000_RA       0x05400  /* Receive Address - RW Array */
#define E1000_RAL(n) (E1000_RA + (8 * (n))) /* 16 registers contain the lower bits of the 48-bit Ethernet address */
#define E1000_RAH(n) (E1000_RA + 0x4 + (8 * (n))) /* 16 registers contain the upper bits of the 48-bit Ethernet address */

// enough to fit a packet, rounded up to even multiple of page size (and valid tx packet buffer length)
#define E1000_BUFFER_SIZE 2048
#define E1000_PACKETS_PER_PAGE (PGSIZE / E1000_BUFFER_SIZE)

typedef struct {
    uint64_t addr; // buffer physical address
    uint16_t len; // per-segment packet length, max 16288 bytes
    uint8_t cso; // indicates where, relative to the start of the packet, to insert a TCP checksum if enabled with ic
    union {
        struct {
            uint8_t eop : 1; // end of packet last descriptor making up packet; one or more are used to form one packet
            uint8_t ifcs : 1; // insert FCS/CRC field in normal ethernet packets, valid only when EOP is set
            uint8_t ic : 1; // controller should calculate and insert checksum at cso, start calculation at ccs
            uint8_t rs : 1; // report status (write dd bit when done)
            uint8_t rsv : 1; // reserved, 0
            uint8_t dext : 1; // reserved, 0
            uint8_t vle : 1; // vlan packet enable
            uint8_t ide : 1; // interrupt delay enable (send an interrupt when done, delay based on TIDV register)
        };
        uint8_t bits;
    } cmd;
    union {
        struct {
            uint8_t dd : 1; // descriptor done (has been processed)
            uint8_t ec : 1; // express collisions (no meaning in full duplex)
            uint8_t lc : 1; // late collision (no meaning in full duplex)
            uint8_t rsv : 5;
        };
        uint8_t bits;
    } status;
    uint8_t css; // where to start computing the checksum if ic is set, bytes 0 is first byte in packet
    uint16_t special; // 802.1q/802.1ac tagging information (ignored for us, vlan : 12, cfi : 1, pri : 3)
} e1000_tx_desc;
// tests want at most 64
#define E1000_NUM_TX_DESCRIPTORS 64
#define E1000_TDLEN_LEN (E1000_NUM_TX_DESCRIPTORS * sizeof(e1000_tx_desc))
volatile e1000_tx_desc *e1000_tx_desc_list;
typedef struct {
    unsigned char packet_data[E1000_PACKETS_PER_PAGE][E1000_BUFFER_SIZE];
} e1000_packet_data_page;
e1000_packet_data_page *e1000_tx_packet_data_pages[E1000_NUM_TX_DESCRIPTORS / E1000_PACKETS_PER_PAGE];
#define e1000_tx_data_addr(n) (&e1000_tx_packet_data_pages[n / E1000_PACKETS_PER_PAGE]->packet_data[n % E1000_PACKETS_PER_PAGE][0])

typedef struct {
    uint64_t addr; // buffer physical address
    uint16_t len; // per-segment packet length, max 16288 bytes
    uint16_t checksum;
    union {
        struct {
            uint8_t dd : 1; // hardware is done with descriptor
            uint8_t eop : 1; // last descriptor of an incoming packet
            uint8_t ixsm : 1; // ignore checksum indication
            uint8_t vp : 1; // set if packet is a VLAN type (VET) and CTRL.VME is set
            uint8_t rsv : 1; // reserved, 0
            uint8_t tcpcs : 1; // indicates hardware performed TCP checksum for ipv4 (only used if IXSM=0)
            uint8_t ipcs : 1; // indicates hardware performed IP checksum for ipv4 (only used if IXSM=0)
            uint8_t pif : 1; // packet passing only multicast (have to examine packet to determine if it's meant for us)
        };
        uint8_t bits;
    } status;
    union {
        struct {
            uint8_t ce : 1; // CRC Error or Alignment Error
            uint8_t se : 1; // symbol error (TBI mode/ internal SerDes)
            uint8_t seq : 1; // sequence error
            uint8_t rsv : 1; // reserved
            uint8_t cxe : 1; // carrier extension error (1000 Mb/s half-duplex mode of operation)
            uint8_t tcpe : 1; // TCP/UDP checksum error (if RXCSUM.TUOFLD enabled)
            uint8_t ipe : 1; // IP checksum error in received packet (if RXCSUM.IPOFLD enabled)
            uint8_t rxe : 1; // rx data error (only valid when dd and eop are set); only set if RCTL.SBP is set
        };
        uint8_t bits;
    } errors;
    uint16_t special;
} e1000_rx_desc;
// lab calls for at least 128
#define E1000_NUM_RX_DESCRIPTORS 128
#define E1000_RDLEN_LEN (E1000_NUM_RX_DESCRIPTORS * sizeof(e1000_rx_desc))
volatile e1000_rx_desc *e1000_rx_desc_list;
e1000_packet_data_page *e1000_rx_packet_data_pages[E1000_NUM_RX_DESCRIPTORS / E1000_PACKETS_PER_PAGE];
#define e1000_rx_data_addr(n) (&e1000_rx_packet_data_pages[n / E1000_PACKETS_PER_PAGE]->packet_data[n % E1000_PACKETS_PER_PAGE][0])

// Transmit Control Register
typedef struct {
    union {
        struct {
            uint32_t res1 : 1; // should always be 0
            uint32_t en : 1; // transmit enable (the transmitter is enabled when this bit is set to 1)
            uint32_t res2 : 1; // should always be 0
            uint32_t psp : 1; // pad short packets
            uint32_t ct : 8; // collision threshold
            uint32_t cold : 10; // collision distance
            uint32_t swxoff : 1; // software xoff transmission
            uint32_t res3 : 1; // should always be 0
            uint32_t rtlc : 1; // Re-transmit on Late Collision
            uint32_t res4 : 1; // should always be 0
            uint32_t res5 : 6; // should always be 0
        };
        uint32_t bits;
    };
} e1000_tctl;

// Transmit IPG (Inter Packet Gap)
typedef struct {
    union {
        struct {
            uint32_t ipgt : 10; // IPG Transmit Time
            uint32_t ipgr1 : 10; // IPG Receive Time 1
            uint32_t ipgr2 : 10; // IPG Receive Time 2
            uint32_t res : 2; // should be 0
        };
        uint32_t bits;
    };
} e1000_tipg;

typedef struct {
    union {
        struct {
            uint16_t addr;
            union {
                struct {
                    uint16_t as : 2; // address select 0 = srcaddr, 1 = dstadd, others reserved
                    uint16_t res : 13; // reserved, always 0
                    uint16_t av : 1; // addr valid, whether to compare against received packets
                };
                uint16_t bits;
            } flags;
        };
        uint32_t bits;
    };
} e1000_rah_register;

typedef struct {
    union {
        struct {
            uint32_t txdw : 1;
            uint32_t txqe : 1;
            uint32_t lsc : 1;
            uint32_t rxseq : 1;
            uint32_t rxdmt0 : 1;
            uint32_t res1 : 1; // should always be 0
            uint32_t rxo : 1;
            uint32_t rxt0 : 1;
            uint32_t res2 : 1; // should always be 0
            uint32_t mdac : 1;
            uint32_t rxcfg : 1;
            uint32_t res3 : 1; // should always be 0
            uint32_t phyint : 1;
            uint32_t gpi : 2; // mask for general purpose interrupts
            uint32_t txd_low : 1;
            uint32_t srpd : 1;
            uint32_t res4 : 15; // should always be 0
        };
        uint32_t bits;
    };
} e1000_ims_register;

typedef struct {
    union {
        struct {
            uint32_t res1 : 1; // should always be 0
            uint32_t en : 1; // receiver enable
            uint32_t sbp : 1; // store bad packets
            uint32_t upe : 1; // unicase promiscuous enable
            uint32_t mpe : 1; // multicast promiscuous enable
            uint32_t lpe : 1; // long packet (jumbo frames) reception enable
            uint32_t lbm : 2; // loopback mode (00=off, 11=on)
            uint32_t rdmts : 2; // receive descriptor minimum threshold size (00=1/2 rdlen, 01=1/4 rdlen, 10=1/8 rdlen)
            uint32_t res2 : 2; // should always be 0
            uint32_t mo : 2; // multicast offset
            uint32_t res3 : 1; // should always be 0
            uint32_t bam : 1; // broadcast accept mode
            uint32_t bsize : 2; // receive buffer size (00=2048, 01=1024, 10=512, 11=256, BSEX=1: 01=16384, 10=8192, 11=4096)
            uint32_t vfe : 1; // vlan filter enable
            uint32_t cfien : 1; // canonical form indicator enable
            uint32_t cfi : 1; // canonical form indicator bit value
            uint32_t res4 : 1; // should always be 0
            uint32_t dpf : 1; // discard pause frames
            uint32_t pmcf : 1; // pass mac control frames
            uint32_t res5 : 1; // should always be 0
            uint32_t bsex : 1; // buffer size extension
            uint32_t secrc : 1; // strip ethernet crc from incoming packet
            uint32_t res6 : 5; // should always be 0
        };
        uint32_t bits;
    };
} e1000_rctl_register;

int e1000_attach(struct pci_func *pcif);
int e1000_tx_packet(void *data, uint16_t len);
int e1000_rx_packet(void *data, uint16_t *len);

#endif	// JOS_KERN_E1000_H
