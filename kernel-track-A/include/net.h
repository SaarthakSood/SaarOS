#pragma once
#include <stdint.h>
#include <stdbool.h>

#define NET_IP(a, b, c, d) (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(c) << 8) | (uint32_t)(d))

#define NET_PROTO_ICMP 1u
#define NET_PROTO_TCP  6u
#define NET_PROTO_UDP  17u

#define NET_TCP_MAX_CONNS 4u
#define NET_TCP_RX_CAP    4096u

#define NET_ETH_TYPE_IPV4 0x0800u
#define NET_ETH_TYPE_ARP  0x0806u

#define NET_ARP_CACHE_SIZE 16u
#define NET_UDP_MAX_SOCKS  4u
#define NET_UDP_QUEUE_LEN  4u
#define NET_UDP_MAX_DATA   1472u

typedef bool     (*net_tx_fn)(const void *frame, uint32_t len);
typedef uint32_t (*net_rx_fn)(void *buf, uint32_t max);

typedef struct {
    uint8_t  mac[6];
    uint32_t ip;
    uint32_t mask;
    uint32_t gateway;
    uint32_t dns;
    uint32_t dhcp_server;
    uint32_t dhcp_lease_s;
    bool     configured;
} net_cfg_t;

void net_set_transport(const uint8_t mac[6], net_tx_fn tx, net_rx_fn rx);
bool net_init(void);
void net_shutdown(void);
void net_set_static(uint32_t ip, uint32_t mask, uint32_t gw, uint32_t dns);
const net_cfg_t *net_config(void);

uint16_t net_checksum(const void *data, uint32_t len);

/* Poll NIC for incoming frames (processes ARP, IPv4, ICMP echo, UDP). Returns frames processed. */
uint32_t net_poll(void);

/* ARP cache & resolution */
void net_arp_clear(void);
void net_arp_update(uint32_t ip, const uint8_t mac[6]);
bool net_arp_lookup(uint32_t ip, uint8_t mac_out[6]);
bool net_arp_resolve(uint32_t ip, uint8_t mac_out[6], uint32_t max_polls);

/* IPv4 & UDP */
bool net_ipv4_send(uint32_t dst_ip, uint8_t proto, const void *payload, uint16_t len);
int  net_udp_open(uint16_t port);
void net_udp_close(int fd);
bool net_udp_send(uint32_t dst_ip, uint16_t src_port, uint16_t dst_port, const void *data, uint16_t len);
int  net_udp_recv(int fd, void *buf, uint16_t max, uint32_t *src_ip_out, uint16_t *src_port_out);

/* DHCP client (RFC 2131): DISCOVER -> OFFER -> REQUEST -> ACK */
bool net_dhcp_discover(uint32_t max_polls);

/* DNS client (A record over UDP port 53) */
bool net_dns_resolve(const char *hostname, uint32_t *ip_out, uint32_t max_polls);

/* TCP client (IPv4) */
int  net_tcp_connect(uint32_t dst_ip, uint16_t dst_port, uint32_t max_polls);
int  net_tcp_send(int fd, const void *data, uint16_t len);
int  net_tcp_recv(int fd, void *buf, uint16_t max, uint32_t max_polls);
void net_tcp_close(int fd);

/* Kernel-side selftest (runs ARP + DHCP + gateway ARP over e1000 in QEMU user-net) */
bool net_selftest(void);
/* DHCP + DNS + TCP echo against 10.0.2.2:port (QEMU user-net, host echo server) */
bool net_selftest_tcp(uint16_t port);
