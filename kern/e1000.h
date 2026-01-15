#ifndef JOS_KERN_E1000_H
#define JOS_KERN_E1000_H

#include <inc/types.h>
#include <inc/mmu.h>
#include <kern/pci.h>
#include <kern/pmap.h>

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
#define E1000_TCTL     0x00400  /* TX Control - RW */
#define E1000_TIPG     0x00410  /* TX Inter-packet gap - RW */
#define E1000_TDBAL    0x03800  /* TX Descriptor Base Address Low - RW */
#define E1000_TDBAH    0x03804  /* TX Descriptor Base Address High - RW */
#define E1000_TDLEN    0x03808  /* TX Descriptor Length - RW */
#define E1000_TDH      0x03810  /* TX Descriptor Head - RW */
#define E1000_TDT      0x03818  /* TX Descripotr Tail - RW */
#define E1000_TIDV     0x03820  /* TX Interrupt Delay Value - RW */

volatile uint32_t *e1000_bar0;
#define e1000_reg(reg) e1000_bar0[(reg) / 4]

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
#define MAX_ETHERNET_PACKET_LENGTH 1518
#define E1000_PACKETS_PER_PAGE (PGSIZE / MAX_ETHERNET_PACKET_LENGTH)
typedef struct {
    unsigned char packet_data[E1000_PACKETS_PER_PAGE][MAX_ETHERNET_PACKET_LENGTH];
} e1000_packet_data_page;
e1000_packet_data_page *e1000_tx_packet_data_pages[E1000_NUM_TX_DESCRIPTORS / E1000_PACKETS_PER_PAGE];
#define e1000_tx_data_addr(n) (&e1000_tx_packet_data_pages[n / E1000_PACKETS_PER_PAGE]->packet_data[n % E1000_PACKETS_PER_PAGE][0])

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

int e1000_attach(struct pci_func *pcif);
int e1000_tx_packet(void *data, uint16_t len);

#endif	// JOS_KERN_E1000_H
