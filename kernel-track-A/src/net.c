#include "net.h"
#ifndef HOSTED
#include "kernel.h"
#else
#include <string.h>
#endif

/* Minimal freestanding network stack over e1000 (or mock transport in host tests):
 * Ethernet II -> ARP (cache + request/reply) -> IPv4 -> ICMP echo reply + UDP sockets -> DHCP client. */

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(((uint16_t)p[0] << 8) | p[1]); }
static uint32_t rd32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);  p[3] = (uint8_t)v;
}

static net_tx_fn g_tx;
static net_rx_fn g_rx;
static bool      g_ready;
static net_cfg_t g_cfg;
static uint16_t  g_ip_id = 1;

typedef struct {
    uint32_t ip;
    uint8_t  mac[6];
    uint32_t seq;
    bool     valid;
} arp_ent_t;

static arp_ent_t g_arp[NET_ARP_CACHE_SIZE];
static uint32_t  g_arp_seq = 1;

typedef struct {
    uint32_t src_ip;
    uint16_t src_port;
    uint16_t len;
    uint8_t  data[NET_UDP_MAX_DATA];
} udp_pkt_t;

typedef struct {
    bool      used;
    uint16_t  port;
    uint8_t   head, tail, count;
    udp_pkt_t q[NET_UDP_QUEUE_LEN];
} udp_sock_t;

static udp_sock_t g_socks[NET_UDP_MAX_SOCKS];

uint16_t net_checksum(const void *data, uint32_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint32_t sum = 0;
    while (len > 1) {
        sum += rd16(p);
        p += 2;
        len -= 2;
    }
    if (len) sum += (uint32_t)p[0] << 8;
    while (sum >> 16) sum = (sum & 0xFFFFu) + (sum >> 16);
    return (uint16_t)(~sum & 0xFFFFu);
}

static uint16_t l4_checksum(uint8_t proto, uint32_t src_ip, uint32_t dst_ip, const uint8_t *seg, uint16_t len) {
    uint32_t sum = 0;
    sum += (src_ip >> 16) & 0xFFFFu;
    sum += src_ip & 0xFFFFu;
    sum += (dst_ip >> 16) & 0xFFFFu;
    sum += dst_ip & 0xFFFFu;
    sum += (uint32_t)proto;
    sum += (uint32_t)len;
    const uint8_t *p = seg;
    uint16_t n = len;
    while (n > 1) {
        sum += rd16(p);
        p += 2;
        n -= 2;
    }
    if (n) sum += (uint32_t)p[0] << 8;
    while (sum >> 16) sum = (sum & 0xFFFFu) + (sum >> 16);
    return (uint16_t)(~sum & 0xFFFFu);
}

enum { TCP_CLOSED = 0, TCP_SYN_SENT, TCP_ESTABLISHED, TCP_CLOSE_WAIT, TCP_FIN_WAIT };
enum { TCP_FIN = 0x01, TCP_SYN = 0x02, TCP_RST = 0x04, TCP_PSH = 0x08, TCP_ACK = 0x10 };

typedef struct {
    uint8_t  state;
    uint16_t local_port;
    uint16_t remote_port;
    uint32_t remote_ip;
    uint32_t snd_nxt;
    uint32_t rcv_nxt;
    uint16_t rx_head, rx_tail, rx_count;
    uint8_t  rx_buf[NET_TCP_RX_CAP];
} tcp_conn_t;

static tcp_conn_t g_tcp[NET_TCP_MAX_CONNS];
static uint16_t   g_ephemeral = 49152u;

void net_set_transport(const uint8_t mac[6], net_tx_fn tx, net_rx_fn rx) {
    memset(&g_cfg, 0, sizeof g_cfg);
    if (mac) memcpy(g_cfg.mac, mac, 6);
    g_tx = tx;
    g_rx = rx;
    g_ready = (tx != 0 && rx != 0 && mac != 0);
    net_arp_clear();
    memset(g_socks, 0, sizeof g_socks);
    memset(g_tcp, 0, sizeof g_tcp);
}

bool net_init(void) {
#ifndef HOSTED
    if (!g_tx || !g_rx) {
        if (!e1000_init()) return false;
        const uint8_t *m = e1000_mac();
        if (!m) return false;
        net_set_transport(m, e1000_send, e1000_recv);
        return true;
    }
#endif
    return g_ready;
}

void net_shutdown(void) {
#ifndef HOSTED
    if (g_tx == e1000_send) e1000_shutdown();
#endif
    g_ready = false;
    g_tx = 0;
    g_rx = 0;
    memset(&g_cfg, 0, sizeof g_cfg);
    net_arp_clear();
    memset(g_socks, 0, sizeof g_socks);
    memset(g_tcp, 0, sizeof g_tcp);
}

void net_set_static(uint32_t ip, uint32_t mask, uint32_t gw, uint32_t dns) {
    g_cfg.ip = ip;
    g_cfg.mask = mask;
    g_cfg.gateway = gw;
    g_cfg.dns = dns;
    g_cfg.configured = (ip != 0);
}

const net_cfg_t *net_config(void) { return &g_cfg; }

void net_arp_clear(void) {
    memset(g_arp, 0, sizeof g_arp);
    g_arp_seq = 1;
}

void net_arp_update(uint32_t ip, const uint8_t mac[6]) {
    if (!ip || ip == 0xFFFFFFFFu || !mac || (mac[0] & 1u)) return; /* reject 0, bcast, mcast */
    int free_idx = -1;
    int oldest_idx = 0;
    for (uint32_t i = 0; i < NET_ARP_CACHE_SIZE; i++) {
        if (g_arp[i].valid && g_arp[i].ip == ip) {
            memcpy(g_arp[i].mac, mac, 6);
            g_arp[i].seq = g_arp_seq++;
            return;
        }
        if (!g_arp[i].valid && free_idx < 0) free_idx = (int)i;
        if (g_arp[i].valid && g_arp[i].seq < g_arp[oldest_idx].seq) oldest_idx = (int)i;
    }
    int idx = (free_idx >= 0) ? free_idx : oldest_idx;
    g_arp[idx].ip = ip;
    memcpy(g_arp[idx].mac, mac, 6);
    g_arp[idx].seq = g_arp_seq++;
    g_arp[idx].valid = true;
}

bool net_arp_lookup(uint32_t ip, uint8_t mac_out[6]) {
    for (uint32_t i = 0; i < NET_ARP_CACHE_SIZE; i++) {
        if (g_arp[i].valid && g_arp[i].ip == ip) {
            if (mac_out) memcpy(mac_out, g_arp[i].mac, 6);
            return true;
        }
    }
    return false;
}

static bool send_arp_packet(uint16_t op, uint32_t target_ip, const uint8_t target_mac[6]) {
    if (!g_ready) return false;
    uint8_t f[42];
    memset(f, 0, sizeof f);
    if (op == 1) memset(f, 0xFF, 6);
    else memcpy(f, target_mac, 6);
    memcpy(f + 6, g_cfg.mac, 6);
    wr16(f + 12, NET_ETH_TYPE_ARP);
    wr16(f + 14, 1); /* HTYPE Ethernet */
    wr16(f + 16, NET_ETH_TYPE_IPV4);
    f[18] = 6; f[19] = 4;
    wr16(f + 20, op);
    memcpy(f + 22, g_cfg.mac, 6);
    wr32(f + 28, g_cfg.ip);
    if (target_mac) memcpy(f + 32, target_mac, 6);
    wr32(f + 38, target_ip);
    return g_tx(f, sizeof f);
}

bool net_arp_resolve(uint32_t ip, uint8_t mac_out[6], uint32_t max_polls) {
    if (!g_ready || !ip) return false;
    if (ip == 0xFFFFFFFFu) {
        if (mac_out) memset(mac_out, 0xFF, 6);
        return true;
    }
    if (net_arp_lookup(ip, mac_out)) return true;

    uint32_t step = (max_polls / 3u) + 1u;
    for (uint32_t i = 0; i < max_polls; i++) {
        if ((i % step) == 0) send_arp_packet(1, ip, 0);
        net_poll();
        if (net_arp_lookup(ip, mac_out)) return true;
    }
    return false;
}

static void handle_arp(const uint8_t *f, uint32_t len) {
    if (len < 42) return;
    if (rd16(f + 14) != 1 || rd16(f + 16) != NET_ETH_TYPE_IPV4 || f[18] != 6 || f[19] != 4) return;
    uint16_t op = rd16(f + 20);
    uint32_t spa = rd32(f + 28);
    uint32_t tpa = rd32(f + 38);
    net_arp_update(spa, f + 22);
    if (op == 1 && g_cfg.configured && tpa == g_cfg.ip) {
        send_arp_packet(2, spa, f + 22);
    }
}

static void handle_icmp(uint32_t src_ip, const uint8_t *icmp, uint16_t len) {
    if (len < 8 || icmp[0] != 8 || icmp[1] != 0) return; /* only Echo Request */
    if (net_checksum(icmp, len) != 0) return;
    if (len > 1480) return;
    uint8_t reply[1480];
    memcpy(reply, icmp, len);
    reply[0] = 0; /* Echo Reply */
    reply[2] = 0; reply[3] = 0;
    wr16(reply + 2, net_checksum(reply, len));
    net_ipv4_send(src_ip, NET_PROTO_ICMP, reply, len);
}

static void handle_udp(uint32_t src_ip, uint32_t dst_ip, const uint8_t *udp, uint16_t len) {
    if (len < 8) return;
    uint16_t sport = rd16(udp + 0);
    uint16_t dport = rd16(udp + 2);
    uint16_t ulen  = rd16(udp + 4);
    uint16_t csum  = rd16(udp + 6);
    if (ulen < 8 || ulen > len) return;
    if (csum != 0 && l4_checksum(NET_PROTO_UDP, src_ip, dst_ip, udp, ulen) != 0) return;

    uint16_t plen = (uint16_t)(ulen - 8);
    if (plen > NET_UDP_MAX_DATA) return;

    for (uint32_t i = 0; i < NET_UDP_MAX_SOCKS; i++) {
        udp_sock_t *s = &g_socks[i];
        if (s->used && s->port == dport) {
            if (s->count < NET_UDP_QUEUE_LEN) {
                udp_pkt_t *slot = &s->q[s->tail];
                slot->src_ip = src_ip;
                slot->src_port = sport;
                slot->len = plen;
                if (plen) memcpy(slot->data, udp + 8, plen);
                s->tail = (uint8_t)((s->tail + 1u) % NET_UDP_QUEUE_LEN);
                s->count++;
            }
            return;
        }
    }
}

static bool tcp_send_seg(tcp_conn_t *c, uint8_t flags, const uint8_t *data, uint16_t len) {
    if (len > 1460) return false;
    uint8_t seg[20 + 1460];
    memset(seg, 0, 20);
    wr16(seg + 0, c->local_port);
    wr16(seg + 2, c->remote_port);
    wr32(seg + 4, c->snd_nxt);
    wr32(seg + 8, c->rcv_nxt);
    seg[12] = 0x50; /* data offset = 5 (20 bytes) */
    seg[13] = flags;
    wr16(seg + 14, (uint16_t)(NET_TCP_RX_CAP - c->rx_count));
    if (len && data) memcpy(seg + 20, data, len);
    wr16(seg + 16, l4_checksum(NET_PROTO_TCP, g_cfg.ip, c->remote_ip, seg, (uint16_t)(20 + len)));
    return net_ipv4_send(c->remote_ip, NET_PROTO_TCP, seg, (uint16_t)(20 + len));
}

static void handle_tcp(uint32_t src_ip, uint32_t dst_ip, const uint8_t *tcp, uint16_t len) {
    if (len < 20) return;
    uint8_t doff = (uint8_t)((tcp[12] >> 4) * 4u);
    if (doff < 20 || doff > len) return;
    if (l4_checksum(NET_PROTO_TCP, src_ip, dst_ip, tcp, len) != 0) return;

    uint16_t sport = rd16(tcp + 0);
    uint16_t dport = rd16(tcp + 2);
    uint32_t seq   = rd32(tcp + 4);
    uint32_t ack   = rd32(tcp + 8);
    uint8_t  flags = tcp[13];
    const uint8_t *pay = tcp + doff;
    uint16_t plen = (uint16_t)(len - doff);

    for (uint32_t i = 0; i < NET_TCP_MAX_CONNS; i++) {
        tcp_conn_t *c = &g_tcp[i];
        if (c->state == TCP_CLOSED) continue;
        if (c->remote_ip != src_ip || c->remote_port != sport || c->local_port != dport) continue;

        if (flags & TCP_RST) { c->state = TCP_CLOSED; return; }

        if (c->state == TCP_SYN_SENT) {
            if ((flags & (TCP_SYN | TCP_ACK)) == (TCP_SYN | TCP_ACK) && ack == c->snd_nxt) {
                c->rcv_nxt = seq + 1u;
                c->state = TCP_ESTABLISHED;
                tcp_send_seg(c, TCP_ACK, 0, 0);
            }
            return;
        }

        if (c->state == TCP_ESTABLISHED || c->state == TCP_FIN_WAIT) {
            if (plen > 0 && seq == c->rcv_nxt) {
                uint16_t space = (uint16_t)(NET_TCP_RX_CAP - c->rx_count);
                uint16_t take = (plen < space) ? plen : space;
                for (uint16_t k = 0; k < take; k++) {
                    c->rx_buf[c->rx_tail] = pay[k];
                    c->rx_tail = (uint16_t)((c->rx_tail + 1u) % NET_TCP_RX_CAP);
                }
                c->rx_count = (uint16_t)(c->rx_count + take);
                c->rcv_nxt += take;
            }
            if ((flags & TCP_FIN) && seq + plen == c->rcv_nxt) {
                c->rcv_nxt += 1u;
                c->state = (c->state == TCP_FIN_WAIT) ? TCP_CLOSED : TCP_CLOSE_WAIT;
            }
            if (plen > 0 || (flags & TCP_FIN)) tcp_send_seg(c, TCP_ACK, 0, 0);
        }
        return;
    }
}

static void handle_ipv4(const uint8_t *f, uint32_t len) {
    if (len < 34) return;
    const uint8_t *ip = f + 14;
    uint8_t ver = ip[0] >> 4;
    uint8_t ihl = (ip[0] & 0x0Fu) * 4u;
    if (ver != 4 || ihl < 20 || len < (uint32_t)(14 + ihl)) return;
    uint16_t tot = rd16(ip + 2);
    if (tot < ihl || (uint32_t)(14 + tot) > len) return;
    if (net_checksum(ip, ihl) != 0) return;
    if ((rd16(ip + 6) & 0x3FFFu) != 0) return; /* drop fragmented packets */

    uint32_t src_ip = rd32(ip + 12);
    uint32_t dst_ip = rd32(ip + 16);
    bool is_bcast = (dst_ip == 0xFFFFFFFFu) ||
                    (g_cfg.configured && g_cfg.mask && ((dst_ip & ~g_cfg.mask) == ~g_cfg.mask) &&
                     ((dst_ip & g_cfg.mask) == (g_cfg.ip & g_cfg.mask)));
    if (g_cfg.configured && dst_ip != g_cfg.ip && !is_bcast) return;

    net_arp_update(src_ip, f + 6);

    uint8_t proto = ip[9];
    const uint8_t *pay = ip + ihl;
    uint16_t plen = (uint16_t)(tot - ihl);
    if (proto == NET_PROTO_UDP) handle_udp(src_ip, dst_ip, pay, plen);
    else if (proto == NET_PROTO_TCP && g_cfg.configured) handle_tcp(src_ip, dst_ip, pay, plen);
    else if (proto == NET_PROTO_ICMP && g_cfg.configured) handle_icmp(src_ip, pay, plen);
}

uint32_t net_poll(void) {
    if (!g_ready) return 0;
    uint8_t frame[1536];
    uint32_t count = 0;
    for (uint32_t iter = 0; iter < 32; iter++) {
        uint32_t n = g_rx(frame, sizeof frame);
        if (!n) break;
        count++;
        if (n < 14) continue;
        uint16_t ethertype = rd16(frame + 12);
        if (ethertype == NET_ETH_TYPE_ARP) handle_arp(frame, n);
        else if (ethertype == NET_ETH_TYPE_IPV4) handle_ipv4(frame, n);
    }
    return count;
}

bool net_ipv4_send(uint32_t dst_ip, uint8_t proto, const void *payload, uint16_t len) {
    if (!g_ready || len > 1480) return false;
    uint8_t dst_mac[6];
    bool is_bcast = (dst_ip == 0xFFFFFFFFu) ||
                    (g_cfg.mask && ((dst_ip & ~g_cfg.mask) == ~g_cfg.mask) &&
                     ((dst_ip & g_cfg.mask) == (g_cfg.ip & g_cfg.mask)));
    if (is_bcast) {
        memset(dst_mac, 0xFF, 6);
    } else {
        uint32_t nexthop = dst_ip;
        if (g_cfg.mask && g_cfg.gateway && (dst_ip & g_cfg.mask) != (g_cfg.ip & g_cfg.mask)) {
            nexthop = g_cfg.gateway;
        }
        if (!net_arp_resolve(nexthop, dst_mac, 500000u)) return false;
    }

    uint8_t frame[1514];
    memcpy(frame, dst_mac, 6);
    memcpy(frame + 6, g_cfg.mac, 6);
    wr16(frame + 12, NET_ETH_TYPE_IPV4);

    uint8_t *ip = frame + 14;
    memset(ip, 0, 20);
    ip[0] = 0x45;
    wr16(ip + 2, (uint16_t)(20 + len));
    wr16(ip + 4, g_ip_id++);
    wr16(ip + 6, 0x4000u); /* DF */
    ip[8] = 64;            /* TTL */
    ip[9] = proto;
    wr32(ip + 12, g_cfg.ip);
    wr32(ip + 16, dst_ip);
    wr16(ip + 10, net_checksum(ip, 20));
    if (len && payload) memcpy(ip + 20, payload, len);
    return g_tx(frame, (uint32_t)(14 + 20 + len));
}

int net_udp_open(uint16_t port) {
    if (!port) return -1;
    for (uint32_t i = 0; i < NET_UDP_MAX_SOCKS; i++) {
        if (g_socks[i].used && g_socks[i].port == port) return -1;
    }
    for (uint32_t i = 0; i < NET_UDP_MAX_SOCKS; i++) {
        if (!g_socks[i].used) {
            memset(&g_socks[i], 0, sizeof g_socks[i]);
            g_socks[i].used = true;
            g_socks[i].port = port;
            return (int)i;
        }
    }
    return -1;
}

void net_udp_close(int fd) {
    if (fd >= 0 && (uint32_t)fd < NET_UDP_MAX_SOCKS) {
        memset(&g_socks[fd], 0, sizeof g_socks[fd]);
    }
}

bool net_udp_send(uint32_t dst_ip, uint16_t src_port, uint16_t dst_port, const void *data, uint16_t len) {
    if (!g_ready || len > NET_UDP_MAX_DATA) return false;
    uint8_t pkt[8 + NET_UDP_MAX_DATA];
    uint16_t ulen = (uint16_t)(8 + len);
    wr16(pkt + 0, src_port);
    wr16(pkt + 2, dst_port);
    wr16(pkt + 4, ulen);
    wr16(pkt + 6, 0);
    if (len && data) memcpy(pkt + 8, data, len);
    uint16_t csum = l4_checksum(NET_PROTO_UDP, g_cfg.ip, dst_ip, pkt, ulen);
    wr16(pkt + 6, csum ? csum : 0xFFFFu);
    return net_ipv4_send(dst_ip, NET_PROTO_UDP, pkt, ulen);
}

int net_udp_recv(int fd, void *buf, uint16_t max, uint32_t *src_ip_out, uint16_t *src_port_out) {
    if (fd < 0 || (uint32_t)fd >= NET_UDP_MAX_SOCKS || !g_socks[fd].used) return -1;
    net_poll();
    udp_sock_t *s = &g_socks[fd];
    if (s->count == 0) return 0;
    udp_pkt_t *slot = &s->q[s->head];
    uint16_t n = (slot->len < max) ? slot->len : max;
    if (n && buf) memcpy(buf, slot->data, n);
    if (src_ip_out) *src_ip_out = slot->src_ip;
    if (src_port_out) *src_port_out = slot->src_port;
    s->head = (uint8_t)((s->head + 1u) % NET_UDP_QUEUE_LEN);
    s->count--;
    return (int)n;
}

/* ---- DHCP client (RFC 2131) ---- */
typedef struct {
    uint8_t  msg_type;
    uint32_t yiaddr;
    uint32_t mask;
    uint32_t router;
    uint32_t dns;
    uint32_t server_id;
    uint32_t lease_s;
} dhcp_parsed_t;

static bool parse_dhcp(const uint8_t *buf, uint16_t len, uint32_t expect_xid, dhcp_parsed_t *out) {
    if (len < 240) return false;
    if (buf[0] != 2 || buf[1] != 1 || buf[2] != 6) return false; /* BOOTREPLY, Ethernet */
    if (rd32(buf + 4) != expect_xid) return false;
    if (memcmp(buf + 28, g_cfg.mac, 6) != 0) return false;
    if (buf[236] != 99 || buf[237] != 130 || buf[238] != 83 || buf[239] != 99) return false; /* magic cookie */

    memset(out, 0, sizeof *out);
    out->yiaddr = rd32(buf + 16);

    uint16_t i = 240;
    while (i < len) {
        uint8_t opt = buf[i++];
        if (opt == 0) continue;   /* PAD */
        if (opt == 255) break;    /* END */
        if (i >= len) break;
        uint8_t olen = buf[i++];
        if ((uint32_t)i + olen > len) break;
        const uint8_t *v = &buf[i];
        if (opt == 53 && olen >= 1) out->msg_type = v[0];
        else if (opt == 1 && olen == 4) out->mask = rd32(v);
        else if (opt == 3 && olen >= 4) out->router = rd32(v);
        else if (opt == 6 && olen >= 4) out->dns = rd32(v);
        else if (opt == 51 && olen == 4) out->lease_s = rd32(v);
        else if (opt == 54 && olen == 4) out->server_id = rd32(v);
        i = (uint16_t)(i + olen);
    }
    return out->msg_type != 0;
}

static bool send_dhcp_msg(uint8_t msg_type, uint32_t xid, uint32_t req_ip, uint32_t server_id) {
    uint8_t pkt[300];
    memset(pkt, 0, sizeof pkt);
    pkt[0] = 1; /* BOOTREQUEST */
    pkt[1] = 1; /* Ethernet */
    pkt[2] = 6; /* MAC len */
    wr32(pkt + 4, xid);
    wr16(pkt + 10, 0x8000u); /* BROADCAST flag so reply arrives before IP is configured */
    memcpy(pkt + 28, g_cfg.mac, 6);
    pkt[236] = 99; pkt[237] = 130; pkt[238] = 83; pkt[239] = 99;

    uint16_t o = 240;
    pkt[o++] = 53; pkt[o++] = 1; pkt[o++] = msg_type;
    if (msg_type == 3) {
        pkt[o++] = 50; pkt[o++] = 4; wr32(pkt + o, req_ip); o += 4;
        if (server_id) { pkt[o++] = 54; pkt[o++] = 4; wr32(pkt + o, server_id); o += 4; }
    }
    pkt[o++] = 55; pkt[o++] = 3; pkt[o++] = 1; pkt[o++] = 3; pkt[o++] = 6; /* mask, router, dns */
    pkt[o++] = 255;
    return net_udp_send(0xFFFFFFFFu, 68, 67, pkt, sizeof pkt);
}

bool net_dhcp_discover(uint32_t max_polls) {
    if (!g_ready) return false;
    g_cfg.ip = 0; g_cfg.mask = 0; g_cfg.gateway = 0; g_cfg.dns = 0; g_cfg.configured = false;

    int fd = net_udp_open(68);
    if (fd < 0) return false;

    uint32_t xid = 0x53415200u ^ ((uint32_t)g_cfg.mac[4] << 8) ^ g_cfg.mac[5];
    uint8_t rxbuf[576];
    dhcp_parsed_t offer;
    bool got_offer = false;

    if (!send_dhcp_msg(1, xid, 0, 0)) { net_udp_close(fd); return false; }
    for (uint32_t i = 0; i < max_polls; i++) {
        int n = net_udp_recv(fd, rxbuf, sizeof rxbuf, 0, 0);
        if (n > 0 && parse_dhcp(rxbuf, (uint16_t)n, xid, &offer) && offer.msg_type == 2 && offer.yiaddr) {
            got_offer = true;
            break;
        }
    }
    if (!got_offer) { net_udp_close(fd); return false; }

    dhcp_parsed_t ack;
    bool got_ack = false;
    if (!send_dhcp_msg(3, xid, offer.yiaddr, offer.server_id)) { net_udp_close(fd); return false; }
    for (uint32_t i = 0; i < max_polls; i++) {
        int n = net_udp_recv(fd, rxbuf, sizeof rxbuf, 0, 0);
        if (n > 0 && parse_dhcp(rxbuf, (uint16_t)n, xid, &ack)) {
            if (ack.msg_type == 5 && ack.yiaddr) { got_ack = true; break; }
            if (ack.msg_type == 6) { net_udp_close(fd); return false; } /* DHCPNAK */
        }
    }
    net_udp_close(fd);
    if (!got_ack) return false;

    g_cfg.ip = ack.yiaddr;
    g_cfg.mask = ack.mask ? ack.mask : NET_IP(255, 255, 255, 0);
    g_cfg.gateway = ack.router ? ack.router : offer.router;
    g_cfg.dns = ack.dns ? ack.dns : offer.dns;
    g_cfg.dhcp_server = ack.server_id ? ack.server_id : offer.server_id;
    g_cfg.dhcp_lease_s = ack.lease_s ? ack.lease_s : offer.lease_s;
    g_cfg.configured = true;
    return true;
}

bool net_selftest(void) {
#ifndef HOSTED
    if (!net_init()) { kprintf("[net] init failed (no e1000)\n"); return false; }
    if (!net_dhcp_discover(20000000u)) {
        kprintf("[net] dhcp failed\n");
        net_shutdown();
        return false;
    }
    const net_cfg_t *c = net_config();
    kprintf("[net] dhcp ip=%u.%u.%u.%u gw=%u.%u.%u.%u dns=%u.%u.%u.%u\n",
            (c->ip >> 24) & 0xFF, (c->ip >> 16) & 0xFF, (c->ip >> 8) & 0xFF, c->ip & 0xFF,
            (c->gateway >> 24) & 0xFF, (c->gateway >> 16) & 0xFF, (c->gateway >> 8) & 0xFF, c->gateway & 0xFF,
            (c->dns >> 24) & 0xFF, (c->dns >> 16) & 0xFF, (c->dns >> 8) & 0xFF, c->dns & 0xFF);
    uint8_t gw_mac[6];
    if (c->gateway && !net_arp_resolve(c->gateway, gw_mac, 20000000u)) {
        kprintf("[net] gw arp failed\n");
        net_shutdown();
        return false;
    }
    net_shutdown();
    return true;
#else
    return false;
#endif
}

bool net_selftest_tcp(uint16_t port) {
#ifndef HOSTED
    if (!net_init()) { kprintf("[net] init failed (no e1000)\n"); return false; }
    if (!net_dhcp_discover(20000000u)) { kprintf("[net] dhcp failed\n"); net_shutdown(); return false; }
    uint32_t ip = 0;
    if (net_dns_resolve("localhost", &ip, 3000000u)) kprintf("[net] dns ok %u.%u.%u.%u\n", (ip >> 24) & 0xFF, (ip >> 16) & 0xFF, (ip >> 8) & 0xFF, ip & 0xFF);
    else kprintf("[net] dns: no answer (non-fatal)\n");
    bool ok = false;
    int fd = net_tcp_connect(NET_IP(10, 0, 2, 2), port, 20000000u);
    if (fd < 0) { kprintf("[net] tcp connect failed\n"); net_shutdown(); return false; }
    kprintf("[net] tcp connected\n");
    static const char msg[] = "saaros-tcp-ping";
    if (net_tcp_send(fd, msg, (uint16_t)(sizeof msg - 1)) == (int)(sizeof msg - 1)) {
        char buf[64]; memset(buf, 0, sizeof buf);
        int n = net_tcp_recv(fd, buf, sizeof buf - 1, 20000000u);
        if (n == (int)(sizeof msg - 1) && memcmp(buf, msg, (size_t)n) == 0) { kprintf("[net] tcp echo ok: %s\n", buf); ok = true; }
        else kprintf("[net] tcp echo bad n=%d\n", n);
    } else kprintf("[net] tcp send failed\n");
    net_tcp_close(fd);
    net_shutdown();
    return ok;
#else
    (void)port; return false;
#endif
}

/* ---- DNS client (UDP port 53, A record) ---- */
static bool dns_skip_name(const uint8_t *msg, uint16_t len, uint16_t *off) {
    uint16_t i = *off;
    for (uint16_t steps = 0; steps < len && i < len; steps++) {
        uint8_t c = msg[i];
        if (c == 0) { *off = (uint16_t)(i + 1u); return true; }
        if ((c & 0xC0u) == 0xC0u) {
            if (i + 1u >= len) return false;
            *off = (uint16_t)(i + 2u);
            return true;
        }
        if (c > 63 || i + 1u + c >= len) return false;
        i = (uint16_t)(i + 1u + c);
    }
    return false;
}

bool net_dns_resolve(const char *hostname, uint32_t *ip_out, uint32_t max_polls) {
    if (!g_ready || !g_cfg.configured || !hostname || !*hostname || !ip_out) return false;
    uint32_t dns_ip = g_cfg.dns ? g_cfg.dns : NET_IP(10, 0, 2, 3);

    uint8_t q[300];
    memset(q, 0, sizeof q);
    uint16_t txid = (uint16_t)(0xD500u ^ (g_ephemeral++));
    wr16(q + 0, txid);
    wr16(q + 2, 0x0100u); /* RD = 1 */
    wr16(q + 4, 1);       /* QDCOUNT = 1 */

    uint16_t o = 12;
    const char *p = hostname;
    while (*p) {
        const char *dot = p;
        while (*dot && *dot != '.') dot++;
        uint32_t lab = (uint32_t)(dot - p);
        if (lab == 0 || lab > 63 || o + 1u + lab + 5u > sizeof q) return false;
        q[o++] = (uint8_t)lab;
        memcpy(q + o, p, lab);
        o = (uint16_t)(o + lab);
        p = (*dot == '.') ? (dot + 1) : dot;
    }
    q[o++] = 0;
    wr16(q + o, 1); o += 2; /* QTYPE = A */
    wr16(q + o, 1); o += 2; /* QCLASS = IN */

    uint16_t lport = g_ephemeral++;
    if (lport < 49152u) lport = 49152u;
    int fd = net_udp_open(lport);
    if (fd < 0) return false;

    if (!net_udp_send(dns_ip, lport, 53, q, o)) { net_udp_close(fd); return false; }

    uint8_t resp[512];
    bool ok = false;
    for (uint32_t it = 0; it < max_polls; it++) {
        int n = net_udp_recv(fd, resp, sizeof resp, 0, 0);
        if (n < 12) continue;
        if (rd16(resp + 0) != txid) continue;
        uint16_t flags = rd16(resp + 2);
        if (!(flags & 0x8000u) || (flags & 0x000Fu) != 0) continue; /* QR=1, RCODE=0 */
        uint16_t qd = rd16(resp + 4), an = rd16(resp + 6);
        uint16_t off = 12;
        bool bad = false;
        for (uint16_t i = 0; i < qd; i++) {
            if (!dns_skip_name(resp, (uint16_t)n, &off) || off + 4u > (uint16_t)n) { bad = true; break; }
            off += 4u;
        }
        if (bad) continue;
        for (uint16_t i = 0; i < an; i++) {
            if (!dns_skip_name(resp, (uint16_t)n, &off) || off + 10u > (uint16_t)n) break;
            uint16_t rtype = rd16(resp + off + 0);
            uint16_t rcls  = rd16(resp + off + 2);
            uint16_t rdlen = rd16(resp + off + 8);
            off += 10u;
            if ((uint32_t)off + rdlen > (uint32_t)n) break;
            if (rtype == 1 && rcls == 1 && rdlen == 4) {
                *ip_out = rd32(resp + off);
                ok = true;
                break;
            }
            off = (uint16_t)(off + rdlen);
        }
        if (ok) break;
    }
    net_udp_close(fd);
    return ok;
}

/* ---- TCP client ---- */
int net_tcp_connect(uint32_t dst_ip, uint16_t dst_port, uint32_t max_polls) {
    if (!g_ready || !g_cfg.configured || !dst_ip || !dst_port) return -1;
    int fd = -1;
    for (uint32_t i = 0; i < NET_TCP_MAX_CONNS; i++) {
        if (g_tcp[i].state == TCP_CLOSED) { fd = (int)i; break; }
    }
    if (fd < 0) return -1;

    tcp_conn_t *c = &g_tcp[fd];
    memset(c, 0, sizeof *c);
    c->state = TCP_SYN_SENT;
    c->local_port = g_ephemeral++;
    if (c->local_port < 49152u) c->local_port = 49152u;
    c->remote_ip = dst_ip;
    c->remote_port = dst_port;
    c->snd_nxt = 0x10203040u + (uint32_t)c->local_port;

    if (!tcp_send_seg(c, TCP_SYN, 0, 0)) { c->state = TCP_CLOSED; return -1; }
    c->snd_nxt += 1u;

    for (uint32_t i = 0; i < max_polls; i++) {
        net_poll();
        if (c->state == TCP_ESTABLISHED) return fd;
        if (c->state == TCP_CLOSED) return -1;
    }
    c->state = TCP_CLOSED;
    return -1;
}

int net_tcp_send(int fd, const void *data, uint16_t len) {
    if (fd < 0 || (uint32_t)fd >= NET_TCP_MAX_CONNS) return -1;
    tcp_conn_t *c = &g_tcp[fd];
    if (c->state != TCP_ESTABLISHED || (!data && len)) return -1;
    const uint8_t *p = (const uint8_t *)data;
    uint16_t sent = 0;
    while (sent < len) {
        uint16_t chunk = ((uint32_t)(len - sent) > 1460u) ? 1460u : (uint16_t)(len - sent);
        if (!tcp_send_seg(c, (uint8_t)(TCP_PSH | TCP_ACK), p + sent, chunk)) return sent ? (int)sent : -1;
        c->snd_nxt += chunk;
        sent = (uint16_t)(sent + chunk);
    }
    return (int)sent;
}

int net_tcp_recv(int fd, void *buf, uint16_t max, uint32_t max_polls) {
    if (fd < 0 || (uint32_t)fd >= NET_TCP_MAX_CONNS || (!buf && max)) return -1;
    tcp_conn_t *c = &g_tcp[fd];
    if (c->state == TCP_CLOSED && c->rx_count == 0) return 0;

    for (uint32_t i = 0; i <= max_polls; i++) {
        if (c->rx_count > 0 || c->state == TCP_CLOSE_WAIT || c->state == TCP_CLOSED) break;
        net_poll();
    }
    if (c->rx_count == 0) return 0;
    uint16_t n = (c->rx_count < max) ? c->rx_count : max;
    uint8_t *out = (uint8_t *)buf;
    for (uint16_t k = 0; k < n; k++) {
        out[k] = c->rx_buf[c->rx_head];
        c->rx_head = (uint16_t)((c->rx_head + 1u) % NET_TCP_RX_CAP);
    }
    c->rx_count = (uint16_t)(c->rx_count - n);
    return (int)n;
}

void net_tcp_close(int fd) {
    if (fd < 0 || (uint32_t)fd >= NET_TCP_MAX_CONNS) return;
    tcp_conn_t *c = &g_tcp[fd];
    if (c->state == TCP_ESTABLISHED || c->state == TCP_CLOSE_WAIT) {
        c->state = TCP_FIN_WAIT;
        tcp_send_seg(c, (uint8_t)(TCP_FIN | TCP_ACK), 0, 0);
        c->snd_nxt += 1u;
        for (uint32_t i = 0; i < 64 && c->state != TCP_CLOSED; i++) net_poll();
    }
    memset(c, 0, sizeof *c);
}
