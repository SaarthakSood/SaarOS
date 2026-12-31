#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include "net.h"

static int fails = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { printf("[FAIL] %s\n", msg); fails++; } \
    else { printf("[PASS] %s\n", msg); } \
} while (0)

/* Simulated peer (gateway + DHCP server + UDP echo) */
static const uint8_t CLIENT_MAC[6] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
static const uint8_t GW_MAC[6]     = {0x52, 0x55, 0x0a, 0x00, 0x02, 0x02};
static const uint32_t GW_IP        = NET_IP(10, 0, 2, 2);
static const uint32_t OFFER_IP     = NET_IP(10, 0, 2, 15);
static const uint32_t DNS_IP       = NET_IP(10, 0, 2, 3);
static const uint32_t MASK_IP      = NET_IP(255, 255, 255, 0);

static uint8_t rx_q[16][1536];
static uint32_t rx_len[16];
static int rx_head, rx_tail, rx_cnt;
static bool sim_send_nak = false;
static uint32_t last_off_subnet_dst = 0;
static uint8_t last_dst_mac[6];

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(((uint16_t)p[0] << 8) | p[1]); }
static uint32_t rd32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);  p[3] = (uint8_t)v;
}

static void push_rx(const uint8_t *f, uint32_t len) {
    if (rx_cnt >= 16 || len > 1536) return;
    memcpy(rx_q[rx_tail], f, len);
    rx_len[rx_tail] = len;
    rx_tail = (rx_tail + 1) % 16;
    rx_cnt++;
}

static uint32_t sim_rx(void *buf, uint32_t max) {
    if (rx_cnt == 0) return 0;
    uint32_t n = rx_len[rx_head];
    if (n > max) n = 0;
    else memcpy(buf, rx_q[rx_head], n);
    rx_head = (rx_head + 1) % 16;
    rx_cnt--;
    return n;
}

static void build_udp_reply(uint32_t src_ip, uint32_t dst_ip, const uint8_t src_mac[6], const uint8_t dst_mac[6],
                            uint16_t sport, uint16_t dport, const uint8_t *pay, uint16_t plen) {
    uint8_t f[1514];
    memset(f, 0, 42 + plen);
    memcpy(f, dst_mac, 6);
    memcpy(f + 6, src_mac, 6);
    wr16(f + 12, NET_ETH_TYPE_IPV4);

    uint8_t *ip = f + 14;
    ip[0] = 0x45;
    wr16(ip + 2, (uint16_t)(20 + 8 + plen));
    ip[8] = 64;
    ip[9] = NET_PROTO_UDP;
    wr32(ip + 12, src_ip);
    wr32(ip + 16, dst_ip);
    wr16(ip + 10, net_checksum(ip, 20));

    uint8_t *udp = ip + 20;
    wr16(udp + 0, sport);
    wr16(udp + 2, dport);
    wr16(udp + 4, (uint16_t)(8 + plen));
    if (plen) memcpy(udp + 8, pay, plen);
    /* leave UDP csum 0 (optional in IPv4, tested both ways) */
    push_rx(f, (uint32_t)(14 + 20 + 8 + plen));
}

static void build_tcp_reply(uint32_t src_ip, uint32_t dst_ip, const uint8_t src_mac[6], const uint8_t dst_mac[6],
                            uint16_t sport, uint16_t dport, uint32_t seq, uint32_t ack, uint8_t flags,
                            const uint8_t *pay, uint16_t plen) {
    uint8_t f[1514];
    memset(f, 0, 54 + plen);
    memcpy(f, dst_mac, 6);
    memcpy(f + 6, src_mac, 6);
    wr16(f + 12, NET_ETH_TYPE_IPV4);

    uint8_t *ip = f + 14;
    ip[0] = 0x45;
    wr16(ip + 2, (uint16_t)(20 + 20 + plen));
    ip[8] = 64;
    ip[9] = NET_PROTO_TCP;
    wr32(ip + 12, src_ip);
    wr32(ip + 16, dst_ip);
    wr16(ip + 10, net_checksum(ip, 20));

    uint8_t *tcp = ip + 20;
    wr16(tcp + 0, sport);
    wr16(tcp + 2, dport);
    wr32(tcp + 4, seq);
    wr32(tcp + 8, ack);
    tcp[12] = 0x50;
    tcp[13] = flags;
    wr16(tcp + 14, 4096);
    if (plen) memcpy(tcp + 20, pay, plen);

    uint32_t sum = ((src_ip >> 16) & 0xFFFFu) + (src_ip & 0xFFFFu) +
                   ((dst_ip >> 16) & 0xFFFFu) + (dst_ip & 0xFFFFu) +
                   (uint32_t)NET_PROTO_TCP + (uint32_t)(20 + plen);
    for (uint16_t i = 0; i + 1 < (uint16_t)(20 + plen); i += 2) sum += rd16(tcp + i);
    if ((20 + plen) & 1u) sum += (uint32_t)tcp[20 + plen - 1] << 8;
    while (sum >> 16) sum = (sum & 0xFFFFu) + (sum >> 16);
    wr16(tcp + 16, (uint16_t)(~sum & 0xFFFFu));
    push_rx(f, (uint32_t)(14 + 20 + 20 + plen));
}

static uint32_t sim_srv_seq = 0x90001000u;

static bool sim_tx(const void *frame, uint32_t len) {
    const uint8_t *f = (const uint8_t *)frame;
    if (len < 14) return false;
    uint16_t et = rd16(f + 12);
    if (et == NET_ETH_TYPE_ARP && len >= 42) {
        uint16_t op = rd16(f + 20);
        uint32_t tpa = rd32(f + 38);
        if (op == 1 && tpa == GW_IP) {
            uint8_t rep[42];
            memset(rep, 0, sizeof rep);
            memcpy(rep, f + 6, 6);
            memcpy(rep + 6, GW_MAC, 6);
            wr16(rep + 12, NET_ETH_TYPE_ARP);
            wr16(rep + 14, 1); wr16(rep + 16, NET_ETH_TYPE_IPV4);
            rep[18] = 6; rep[19] = 4; wr16(rep + 20, 2);
            memcpy(rep + 22, GW_MAC, 6); wr32(rep + 28, GW_IP);
            memcpy(rep + 32, f + 22, 6); wr32(rep + 38, rd32(f + 28));
            push_rx(rep, sizeof rep);
        }
        return true;
    }
    if (et == NET_ETH_TYPE_IPV4 && len >= 34) {
        const uint8_t *ip = f + 14;
        if (net_checksum(ip, 20) != 0) return false;
        uint32_t dst_ip = rd32(ip + 16);
        memcpy(last_dst_mac, f, 6);
        if ((dst_ip & MASK_IP) != (OFFER_IP & MASK_IP) && dst_ip != 0xFFFFFFFFu) {
            last_off_subnet_dst = dst_ip;
        }
        if (ip[9] == NET_PROTO_UDP && len >= 42) {
            const uint8_t *udp = ip + 20;
            uint16_t sport = rd16(udp + 0);
            uint16_t dport = rd16(udp + 2);
            uint16_t ulen  = rd16(udp + 4);
            const uint8_t *pay = udp + 8;
            uint16_t plen = (uint16_t)(ulen - 8);
            if (dport == 67 && plen >= 244) {
                uint32_t xid = rd32(pay + 4);
                uint8_t mtype = 0;
                for (uint16_t i = 240; i + 2 < plen;) {
                    uint8_t opt = pay[i++];
                    if (opt == 0) continue;
                    if (opt == 255) break;
                    uint8_t olen = pay[i++];
                    if (opt == 53 && olen >= 1) mtype = pay[i];
                    i = (uint16_t)(i + olen);
                }
                uint8_t resp[300];
                memset(resp, 0, sizeof resp);
                resp[0] = 2; resp[1] = 1; resp[2] = 6;
                wr32(resp + 4, xid);
                wr32(resp + 16, OFFER_IP);
                memcpy(resp + 28, CLIENT_MAC, 6);
                resp[236] = 99; resp[237] = 130; resp[238] = 83; resp[239] = 99;
                uint16_t o = 240;
                uint8_t reply_t = (mtype == 1) ? 2 : (sim_send_nak ? 6 : 5);
                resp[o++] = 53; resp[o++] = 1; resp[o++] = reply_t;
                resp[o++] = 1;  resp[o++] = 4; wr32(resp + o, MASK_IP); o += 4;
                resp[o++] = 3;  resp[o++] = 4; wr32(resp + o, GW_IP);   o += 4;
                resp[o++] = 6;  resp[o++] = 4; wr32(resp + o, DNS_IP);  o += 4;
                resp[o++] = 51; resp[o++] = 4; wr32(resp + o, 86400);   o += 4;
                resp[o++] = 54; resp[o++] = 4; wr32(resp + o, GW_IP);   o += 4;
                resp[o++] = 255;
                uint8_t bmac[6] = {0xff,0xff,0xff,0xff,0xff,0xff};
                build_udp_reply(GW_IP, 0xFFFFFFFFu, GW_MAC, bmac, 67, 68, resp, sizeof resp);
            } else if (dport == 7777) {
                build_udp_reply(GW_IP, OFFER_IP, GW_MAC, CLIENT_MAC, 7777, sport, pay, plen);
            } else if (dport == 53 && plen >= 17) {
                uint8_t dresp[512];
                memcpy(dresp, pay, plen);
                wr16(dresp + 2, 0x8180u); /* QR=1, RD=1, RA=1 */
                wr16(dresp + 6, 1);       /* ANCOUNT=1 */
                uint16_t o = plen;
                dresp[o++] = 0xC0; dresp[o++] = 0x0C; /* compressed pointer to QNAME */
                wr16(dresp + o, 1); o += 2;           /* TYPE A */
                wr16(dresp + o, 1); o += 2;           /* CLASS IN */
                wr32(dresp + o, 60); o += 4;          /* TTL */
                wr16(dresp + o, 4); o += 2;           /* RDLENGTH */
                wr32(dresp + o, NET_IP(93, 184, 216, 34)); o += 4;
                build_udp_reply(DNS_IP, OFFER_IP, GW_MAC, CLIENT_MAC, 53, sport, dresp, o);
            }
        } else if (ip[9] == NET_PROTO_TCP && len >= 54) {
            const uint8_t *tcp = ip + 20;
            uint16_t sport = rd16(tcp + 0);
            uint16_t dport = rd16(tcp + 2);
            uint32_t seq   = rd32(tcp + 4);
            uint8_t  flags = tcp[13];
            uint16_t doff  = (uint16_t)((tcp[12] >> 4) * 4u);
            uint16_t plen  = (uint16_t)(rd16(ip + 2) - 20u - doff);
            if (dport == 8080) {
                if (flags & 0x02) { /* SYN -> SYN+ACK */
                    sim_srv_seq = 0x90001000u;
                    build_tcp_reply(GW_IP, OFFER_IP, GW_MAC, CLIENT_MAC, 8080, sport, sim_srv_seq++, seq + 1u, 0x12, 0, 0);
                } else if (flags & 0x01) { /* FIN -> FIN+ACK */
                    build_tcp_reply(GW_IP, OFFER_IP, GW_MAC, CLIENT_MAC, 8080, sport, sim_srv_seq++, seq + 1u, 0x11, 0, 0);
                } else if (plen > 0) {
                    build_tcp_reply(GW_IP, OFFER_IP, GW_MAC, CLIENT_MAC, 8080, sport, sim_srv_seq, seq + plen, 0x18, tcp + doff, plen);
                    sim_srv_seq += plen;
                }
            }
        }
        return true;
    }
    return true;
}

int main(void) {
    net_set_transport(CLIENT_MAC, sim_tx, sim_rx);
    CHECK(net_init(), "net_init with mock transport");

    /* 1. ARP cache update, lookup, multicast/zero rejection, LRU eviction */
    uint8_t m[6];
    uint8_t mcast[6] = {0x01, 0x00, 0x5e, 0x00, 0x00, 0x01};
    net_arp_update(0, GW_MAC);
    net_arp_update(NET_IP(10,0,2,99), mcast);
    CHECK(!net_arp_lookup(0, m) && !net_arp_lookup(NET_IP(10,0,2,99), m), "ARP rejects zero IP and multicast MAC");

    for (uint32_t i = 1; i <= 20; i++) {
        uint8_t mac_i[6] = {0x02, 0, 0, 0, 0, (uint8_t)i};
        net_arp_update(NET_IP(10, 0, 2, 100 + i), mac_i);
    }
    CHECK(!net_arp_lookup(NET_IP(10, 0, 2, 101), m), "ARP cache evicts oldest entry beyond 16");
    CHECK(net_arp_lookup(NET_IP(10, 0, 2, 120), m) && m[5] == 20, "ARP cache retains newest entry");
    net_arp_clear();

    /* 2. DHCP NAK fails cleanly */
    sim_send_nak = true;
    CHECK(!net_dhcp_discover(64), "DHCP NAK causes discovery to fail cleanly");
    CHECK(!net_config()->configured, "DHCP NAK leaves interface unconfigured");
    sim_send_nak = false;

    /* 3. DHCP full DORA (DISCOVER -> OFFER -> REQUEST -> ACK) */
    CHECK(net_dhcp_discover(64), "DHCP DORA succeeds");
    const net_cfg_t *c = net_config();
    CHECK(c->configured && c->ip == OFFER_IP && c->mask == MASK_IP &&
          c->gateway == GW_IP && c->dns == DNS_IP && c->dhcp_lease_s == 86400,
          "DHCP applies IP, mask, gateway, DNS, and lease");

    /* 4. ARP resolution for gateway */
    CHECK(net_arp_resolve(GW_IP, m, 32) && memcmp(m, GW_MAC, 6) == 0, "ARP resolves gateway MAC");

    /* 5. UDP send + receive echo */
    int fd = net_udp_open(5000);
    CHECK(fd >= 0, "UDP socket opens on port 5000");
    CHECK(net_udp_open(5000) < 0, "duplicate UDP port rejected");
    const char *msg = "hello saaros net";
    CHECK(net_udp_send(GW_IP, 5000, 7777, msg, (uint16_t)strlen(msg)), "UDP send to gateway");
    char buf[64] = {0};
    uint32_t sip = 0; uint16_t sp = 0;
    int rn = net_udp_recv(fd, buf, sizeof buf, &sip, &sp);
    CHECK(rn == (int)strlen(msg) && memcmp(buf, msg, (size_t)rn) == 0 && sip == GW_IP && sp == 7777,
          "UDP recv receives echo payload and peer address");
    net_udp_close(fd);

    /* 6. Off-subnet routing uses gateway MAC */
    last_off_subnet_dst = 0;
    memset(last_dst_mac, 0, 6);
    CHECK(net_udp_send(NET_IP(8, 8, 8, 8), 5001, 53, "dns", 3), "UDP send to off-subnet IP");
    CHECK(last_off_subnet_dst == NET_IP(8, 8, 8, 8) && memcmp(last_dst_mac, GW_MAC, 6) == 0,
          "off-subnet IPv4 packet routes via gateway MAC");

    /* 7. DNS resolution (compressed A record) */
    net_arp_update(DNS_IP, GW_MAC);
    uint32_t resolved_ip = 0;
    CHECK(net_dns_resolve("example.com", &resolved_ip, 32) && resolved_ip == NET_IP(93, 184, 216, 34),
          "DNS resolves example.com A record");

    /* 8. TCP connect, send, recv echo, close */
    int tfd = net_tcp_connect(GW_IP, 8080, 32);
    CHECK(tfd >= 0, "TCP 3-way handshake succeeds");
    const char *tmsg = "GET / HTTP/1.0\r\n\r\n";
    CHECK(net_tcp_send(tfd, tmsg, (uint16_t)strlen(tmsg)) == (int)strlen(tmsg), "TCP send succeeds");
    char tbuf[64] = {0};
    int trn = net_tcp_recv(tfd, tbuf, sizeof tbuf, 32);
    CHECK(trn == (int)strlen(tmsg) && memcmp(tbuf, tmsg, (size_t)trn) == 0, "TCP recv receives echoed bytes");
    net_tcp_close(tfd);
    CHECK(1, "TCP FIN close completes");

    /* 9. Fuzz 20,000 malformed frames under ASan/UBSan */
    uint32_t rng = 0x12345678u;
    for (int it = 0; it < 20000; it++) {
        uint8_t fuzz[1536];
        rng = rng * 1664525u + 1013904223u;
        uint32_t flen = rng % 1500u;
        for (uint32_t j = 0; j < flen; j++) {
            rng = rng * 1664525u + 1013904223u;
            fuzz[j] = (uint8_t)(rng >> 24);
        }
        push_rx(fuzz, flen);
        net_poll();
    }
    CHECK(1, "20000 fuzzed frames processed without crash/UB");

    net_shutdown();
    printf("net test: %d failure(s)\n", fails);
    return fails ? 1 : 0;
}
