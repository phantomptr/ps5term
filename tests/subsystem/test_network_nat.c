/* PS5Term SPDX-License-Identifier: GPL-3.0-or-later */
#include "net/nat.h"
#include <arpa/inet.h>
#include <assert.h>
#include <stdio.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
static unsigned char arp[42] = {
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 2, 0x50, 0x53, 0x35, 0,  1, 8, 6, 0, 1, 8, 0,  6, 4, 0,
    1,    2,    0x50, 0x53, 0x35, 0,    1, 10,   0,    2,    15, 0, 0, 0, 0, 0, 0, 10, 0, 2, 2};
int main(void)
{
    assert(!ps5_linux_nat_create(NULL));
    Ps5LinuxNatConfig c = {0};
    assert(!ps5_linux_nat_create(&c));
    c.dns_ipv4 = htonl(0x08080808);
    c.dns_port = 53;
    c.fail_after = SIZE_MAX;
    c.memory_limit = 4 * 1024 * 1024 + 1;
    assert(!ps5_linux_nat_create(&c));
    c.memory_limit = 0;
    size_t first_success = SIZE_MAX;
    for (size_t i = 0; i < 64; i++)
    {
        c.fail_after = i;
        Ps5LinuxNat *n = ps5_linux_nat_create(&c);
        if (n)
        {
            first_success = i;
            ps5_linux_nat_destroy(n);
            break;
        }
    }
    assert(first_success > 0 && first_success < 64);
    c.fail_after = SIZE_MAX;
    for (size_t i = 0; i < 16; i++)
    {
        Ps5LinuxNat *n = ps5_linux_nat_create(&c);
        assert(n);
        Ps5LinuxNetwork dev = ps5_linux_nat_device(n);
        ps5_linux_nat_fail_after(n, i);
        int ok = dev.write(dev.context, arp, sizeof(arp));
        if (ok == 0)
        {
            unsigned char frame[1518];
            assert(dev.poll(dev.context) == 0);
            int size = dev.read(dev.context, frame, sizeof(frame));
            assert(size >= 42 && frame[20] == 0 && frame[21] == 2);
        }
        else
            assert(dev.poll(dev.context) < 0);
        assert(ps5_linux_nat_memory(n) <= 4 * 1024 * 1024 && ps5_linux_nat_sockets(n) <= 64);
        ps5_linux_nat_destroy(n);
    }
    /* A port opened into Linux: a connection to it on the host becomes traffic for the
     * guest (first an ARP request for the guest's address), and the accepted socket is
     * counted with the others. Port 0 or more than eight forwards are refused. */
    {
        c.forward_count = 9;
        assert(!ps5_linux_nat_create(&c));
        c.forward_count = 1;
        c.forwards[0].host_port = 0;
        c.forwards[0].guest_port = 80;
        assert(!ps5_linux_nat_create(&c));
        int taken = socket(AF_INET, SOCK_STREAM, 0); /* a port already in use */
        struct sockaddr_in busy = {0};
        busy.sin_family = AF_INET;
        busy.sin_addr.s_addr = htonl(INADDR_ANY); /* the same address a forward binds */
        assert(taken >= 0 && bind(taken, (struct sockaddr *)&busy, sizeof busy) == 0 &&
               listen(taken, 1) == 0);
        socklen_t length = sizeof busy;
        assert(getsockname(taken, (struct sockaddr *)&busy, &length) == 0);
        /* Find a free port by asking the system, then give it up for the forward. */
        int probe = socket(AF_INET, SOCK_STREAM, 0);
        struct sockaddr_in free_port = {0};
        free_port.sin_family = AF_INET;
        free_port.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        assert(probe >= 0 && bind(probe, (struct sockaddr *)&free_port, sizeof free_port) == 0);
        length = sizeof free_port;
        assert(getsockname(probe, (struct sockaddr *)&free_port, &length) == 0);
        close(probe);
        c.forward_count = 2;
        c.forwards[0].host_port = ntohs(free_port.sin_port);
        c.forwards[0].guest_port = 8080;
        c.forwards[1].host_port = ntohs(busy.sin_port);
        c.forwards[1].guest_port = 22;
        Ps5LinuxNat *n = ps5_linux_nat_create(&c);
        assert(n && ps5_linux_nat_forwards(n) == 1); /* the busy port is left out */
        Ps5LinuxNetwork dev = ps5_linux_nat_device(n);
        const size_t before = ps5_linux_nat_sockets(n);
        int client = socket(AF_INET, SOCK_STREAM, 0);
        assert(client >= 0 &&
               connect(client, (struct sockaddr *)&free_port, sizeof free_port) == 0);
        unsigned char frame[1518];
        int size = 0;
        for (unsigned i = 0; i < 200 && size <= 0; i++)
        {
            assert(dev.poll(dev.context) == 0);
            size = dev.read(dev.context, frame, sizeof(frame));
            if (size <= 0)
                usleep(5000);
        }
        /* Ethernet ARP (0x0806) request for 10.0.2.15. */
        assert(size >= 42 && frame[12] == 8 && frame[13] == 6 && frame[38] == 10 &&
               frame[39] == 0 && frame[40] == 2 && frame[41] == 15);
        assert(ps5_linux_nat_sockets(n) == before + 1 && ps5_linux_nat_sockets(n) <= 64);
        close(client);
        close(taken);
        ps5_linux_nat_destroy(n);
        c.forward_count = 0;
    }
    printf("PASS: real bounded libslirp construction cutoffs (%zu), ARP, runtime allocation "
           "failures, a forwarded port and clean destroy\n",
           first_success);
}
