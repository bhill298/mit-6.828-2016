#include "ns.h"

extern union Nsipc nsipcbuf;

void
output(envid_t ns_envid)
{
    envid_t from_env;
    int perm_store;
    int32_t req;
    int status;
    struct jif_pkt *pkt;

    binaryname = "ns_output";

    // LAB 6: Your code here:
    // 	- read a packet from the network server
    //	- send the packet to the device driver
    while(true) {
        req = ipc_recv(&from_env, &nsipcbuf, NULL);
        if (req != NSREQ_OUTPUT) {
            cprintf("net output helper: ignoring ipc request that is not NSREQ_OUTPUT\n");
            continue;
        }
        pkt = &(nsipcbuf.pkt);
        uint32_t total_len = sizeof(nsipcbuf.pkt) + pkt->jp_len;
        if (pkt->jp_len < 0) {
            cprintf("net output helper: ignoring packet due to negative length\n");
            continue;
        }
        if (total_len < pkt->jp_len) {
            cprintf("net output helper: ignoring packet due to length overflow\n");
            continue;
        }
        if (total_len > PGSIZE) {
            cprintf("net output helper: ignoring packet that size is larger than a page\n");
            continue;
        }
        // keep trying while the queue is full
        while (true) {
            status = sys_net_send(pkt->jp_data, pkt->jp_len);
            if (status == -E_QUEUE_FULL) {
                sys_yield();
                continue;
            }
            break;
        }
    }
}
