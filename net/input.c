#include "ns.h"

extern union Nsipc nsipcbuf;

void
input(envid_t ns_envid)
{
    envid_t from_env;
    int perm_store;
    int ret;
    struct jif_pkt *pkt;
    uint16_t len;
    // need an intermediary buffer and can't write nsipcbuf directly since it won't be writable at first since it's COW
    // could write to it after the first time technically
    char buffer[MAX_ETHERNET_PACKET_LENGTH];

    binaryname = "ns_input";

    static_assert(sizeof(nsipcbuf) - sizeof(nsipcbuf.pkt) >= MAX_ETHERNET_PACKET_LENGTH);

    // LAB 6: Your code here:
    // 	- read a packet from the device driver
    //	- send it to the network server
    // Hint: When you IPC a page to the network server, it will be
    // reading from it for a while, so don't immediately receive
    // another packet in to the same physical page.
    while(true) {
        len = MAX_ETHERNET_PACKET_LENGTH;
        if ((ret = sys_net_recv(buffer, &len)) < 0) {
            if (ret != -E_QUEUE_EMPTY) {
                panic("%s: unexpected return value", __func__);
            }
            // no packet data, wait and then try again
            sys_yield();
            continue;
        }
        // don't clobber a previous packet until it's been handled
        while (envs[ENVX(ns_envid)].env_ipc_recving != true) {
            sys_yield();
        }
        memcpy(nsipcbuf.pkt.jp_data, buffer, len);
        nsipcbuf.pkt.jp_len = len;
        ipc_send(ns_envid, NSREQ_INPUT, &nsipcbuf, PTE_P|PTE_W|PTE_U);
    }
}
