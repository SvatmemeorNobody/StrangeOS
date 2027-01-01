#include "net.h"
#include "../kernel.h"
#include "../mem/heap.h"
#include "../hw/port.h"
#include "../lib/console/fbcon.h"
#include "../sched/thread.h"

 
#define PCI_ADDR 0xCF8
#define PCI_DATA 0xCFC

static UINT32 pci_read(UINT8 bus, UINT8 dev, UINT8 fn, UINT8 off) {
    UINT32 addr = 0x80000000u | ((UINT32)bus << 16) | ((UINT32)dev << 11)
                | ((UINT32)fn << 8) | (off & 0xFC);
    outl(PCI_ADDR, addr);
    return inl(PCI_DATA);
}
static void pci_write(UINT8 bus, UINT8 dev, UINT8 fn, UINT8 off, UINT32 v) {
    UINT32 addr = 0x80000000u | ((UINT32)bus << 16) | ((UINT32)dev << 11)
                | ((UINT32)fn << 8) | (off & 0xFC);
    outl(PCI_ADDR, addr);
    outl(PCI_DATA, v);
}

 
static UINT64 g_tsc_hz = 0;

UINT64 net_tsc(void) {
    UINT32 lo, hi;
    __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
    return ((UINT64)hi << 32) | lo;
}

static UINT64 tsc_from_cpuid(void) {
    UINT32 eax, ebx, ecx, edx;

    __asm__ __volatile__("cpuid" : "=a"(eax) : "a"(0) : "ebx","ecx","edx");
    if (eax < 0x15) return 0;

    __asm__ __volatile__("cpuid"
                         : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
                         : "a"(0x15));
    UINT32 denom   = eax;
    UINT32 numer   = ebx;
    UINT32 crystal = ecx;

    if (numer == 0 || denom == 0) return 0;
    if (crystal == 0) {
        UINT32 eax16, ebx16, ecx16, edx16;
        __asm__ __volatile__("cpuid"
                             : "=a"(eax16), "=b"(ebx16),
                               "=c"(ecx16), "=d"(edx16)
                             : "a"(0x16));
        if (eax16 == 0) return 0;
        return (UINT64)eax16 * 1000000ULL;
    }
    return ((UINT64)crystal * numer) / denom;
}

static UINT64 tsc_from_pit(void) {
    #define PIT_BASE 1193182ULL
    UINT16 latch = (UINT16)((PIT_BASE * 50) / 1000);   /* 50 ms */

    outb(0x61, (inb(0x61) & ~0x02) | 0x01);
    outb(0x43, 0xB0);

    outb(0x42, (UINT8)(latch & 0xFF));    /* ← low byte first */
    (void)inb(0x42);
    outb(0x42, (UINT8)(latch >> 8));      /* ← then high byte */

    UINT64 start = net_tsc();
    while (!(inb(0x61) & 0x20)) __asm__ __volatile__("pause");
    UINT64 end = net_tsc();

    return (end - start) * 20ULL;
}

UINT64 net_tsc_hz(void) {
    if (g_tsc_hz) return g_tsc_hz;

    g_tsc_hz = tsc_from_cpuid();
    if (g_tsc_hz > 100000000ULL && g_tsc_hz < 10000000000ULL) return g_tsc_hz;

    g_tsc_hz = tsc_from_pit();
    if (g_tsc_hz > 100000000ULL && g_tsc_hz < 10000000000ULL) return g_tsc_hz;

    g_tsc_hz = 3400000000ULL;
    return g_tsc_hz;
}

#define MS_TO_TSC(ms) ((UINT64)(ms) * (net_tsc_hz() / 1000ULL))

 
#define REG_CTRL   0x0000
#define REG_STATUS 0x0008
#define REG_ICR    0x00C0
#define REG_IMC    0x00D8
#define REG_RCTL   0x0100
#define REG_TCTL   0x0400
#define REG_RDBAL  0x2800
#define REG_RDBAH  0x2804
#define REG_RDLEN  0x2808
#define REG_RDH    0x2810
#define REG_RDT    0x2818
#define REG_TDBAL  0x3800
#define REG_TDBAH  0x3804
#define REG_TDLEN  0x3808
#define REG_TDH    0x3810
#define REG_TDT    0x3818
#define REG_RAL    0x5400
#define REG_RAH    0x5404
#define REG_MTA    0x5200

#define CTRL_RST   (1u << 26)
#define CTRL_SLU   (1u << 6)
#define RCTL_EN    (1u << 1)
#define RCTL_UPE   (1u << 3)
#define RCTL_MPE   (1u << 4)
#define RCTL_BAM   (1u << 15)
#define RCTL_SECRC (1u << 26)
#define TCTL_EN    (1u << 1)
#define TCTL_PSP   (1u << 3)

#define RX_DESC_COUNT 128
#define TX_DESC_COUNT 32
#define PKT_BUF_SIZE  2048
#define ETH_MIN_FRAME 60

typedef struct __attribute__((packed)) {
    UINT64 addr; UINT16 length; UINT8 csum_off; UINT8 cmd;
    UINT8 status; UINT8 csum_start; UINT16 special;
} E1000TxDesc;

typedef struct __attribute__((packed)) {
    UINT64 addr; UINT16 length; UINT16 csum;
    UINT8 status; UINT8 errors; UINT16 special;
} E1000RxDesc;

static volatile UINT32 *g_mmio = 0;
static E1000TxDesc g_tx_desc[TX_DESC_COUNT] __attribute__((aligned(16)));
static E1000RxDesc g_rx_desc[RX_DESC_COUNT] __attribute__((aligned(16)));
static UINT8       g_tx_buf[TX_DESC_COUNT][PKT_BUF_SIZE] __attribute__((aligned(16)));
static UINT8       g_rx_buf[RX_DESC_COUNT][PKT_BUF_SIZE] __attribute__((aligned(16)));

static UINT8  g_mac[6];
static UINT8  g_gateway_mac[6] = {0};
static UINT64 g_gw_mac_tsc = 0;
static int    g_ready = 0;
static UINT32 g_rx_count = 0;
static UINT32 g_tx_count = 0;
static UINT32 g_rx_any  = 0;

/* Dynamic network state */
UINT32 g_ip         = 0;
UINT32 g_gateway_ip = 0;
UINT32 g_dns_ip     = 0;
UINT32 g_netmask    = 0;

static void e1000_write(UINT32 reg, UINT32 val) { g_mmio[reg / 4] = val; }
static UINT32 e1000_read(UINT32 reg)            { return g_mmio[reg / 4]; }

static void e1000_read_mac(void) {
    UINT32 ral = e1000_read(REG_RAL);
    UINT32 rah = e1000_read(REG_RAH);
    g_mac[0] = (UINT8)(ral);      g_mac[1] = (UINT8)(ral >> 8);
    g_mac[2] = (UINT8)(ral >> 16); g_mac[3] = (UINT8)(ral >> 24);
    g_mac[4] = (UINT8)(rah);      g_mac[5] = (UINT8)(rah >> 8);
}

static int e1000_init(void) {
    e1000_write(REG_CTRL, e1000_read(REG_CTRL) | CTRL_RST);
    for (volatile int i = 0; i < 10000000; i++) __asm__ __volatile__("pause");
    for (int i = 0; i < 1000000; i++)
        if (!(e1000_read(REG_CTRL) & CTRL_RST)) break;

    e1000_write(REG_IMC, 0xFFFFFFFF);
    (void)e1000_read(REG_ICR);
    for (int i = 0; i < 128; i++) e1000_write(REG_MTA + i*4, 0);
    for (volatile int i = 0; i < 5000000; i++) __asm__ __volatile__("pause");

    e1000_read_mac();
    UINT32 ral = (UINT32)g_mac[0] | ((UINT32)g_mac[1] << 8)
               | ((UINT32)g_mac[2] << 16) | ((UINT32)g_mac[3] << 24);
    UINT32 rah = (UINT32)g_mac[4] | ((UINT32)g_mac[5] << 8) | (1u << 31);
    e1000_write(REG_RAL, ral);
    e1000_write(REG_RAH, rah);

    e1000_write(REG_CTRL, e1000_read(REG_CTRL) | CTRL_SLU);
    for (int i = 0; i < 1000000; i++) {
        if (e1000_read(REG_STATUS) & 0x02) break;
        __asm__ __volatile__("pause");
    }

    e1000_write(REG_RCTL, 0);
    for (int i = 0; i < RX_DESC_COUNT; i++) {
        g_rx_desc[i].addr   = (UINT64)(UINTN)&g_rx_buf[i][0];
        g_rx_desc[i].status = 0;
        g_rx_desc[i].length = 0;
        g_rx_desc[i].errors = 0;
    }
    UINT64 rxbase = (UINT64)(UINTN)&g_rx_desc[0];
    e1000_write(REG_RDBAL, (UINT32)(rxbase & 0xFFFFFFFFu));
    e1000_write(REG_RDBAH, (UINT32)(rxbase >> 32));
    e1000_write(REG_RDLEN, RX_DESC_COUNT * sizeof(E1000RxDesc));
    e1000_write(REG_RDH, 0);
    e1000_write(REG_RDT, RX_DESC_COUNT - 1);
    e1000_write(REG_RCTL, RCTL_EN | RCTL_BAM | RCTL_UPE | RCTL_MPE | RCTL_SECRC);

    e1000_write(REG_TCTL, 0);
    for (int i = 0; i < TX_DESC_COUNT; i++) {
        g_tx_desc[i].addr   = (UINT64)(UINTN)&g_tx_buf[i][0];
        g_tx_desc[i].status = 0x01;
        g_tx_desc[i].length = 0;
        g_tx_desc[i].cmd    = 0;
    }
    UINT64 txbase = (UINT64)(UINTN)&g_tx_desc[0];
    e1000_write(REG_TDBAL, (UINT32)(txbase & 0xFFFFFFFFu));
    e1000_write(REG_TDBAH, (UINT32)(txbase >> 32));
    e1000_write(REG_TDLEN, TX_DESC_COUNT * sizeof(E1000TxDesc));
    e1000_write(REG_TDH, 0);
    e1000_write(REG_TDT, 0);
    e1000_write(REG_TCTL, TCTL_EN | TCTL_PSP | (0x10 << 4) | (0x40 << 12));

    return 0;
}

static UINT32 g_tx_next = 0;

static int e1000_send(const void *data, int len) {
    static UINT8 padbuf[PKT_BUF_SIZE];
    int actual = len;
    if (actual < ETH_MIN_FRAME) {
        for (int i = 0; i < len; i++) padbuf[i] = ((const UINT8 *)data)[i];
        for (int i = len; i < ETH_MIN_FRAME; i++) padbuf[i] = 0;
        data = padbuf;
        actual = ETH_MIN_FRAME;
    }
    if (actual > PKT_BUF_SIZE) return -1;

    UINT32 idx = g_tx_next;
    for (int i = 0; i < 10000000; i++)
        if (g_tx_desc[idx].status & 0x01) break;

    for (int i = 0; i < actual; i++) g_tx_buf[idx][i] = ((const UINT8 *)data)[i];

    g_tx_desc[idx].length = (UINT16)actual;
    g_tx_desc[idx].cmd    = 0x0B;
    g_tx_desc[idx].status = 0;
    g_tx_next = (idx + 1) % TX_DESC_COUNT;
    e1000_write(REG_TDT, g_tx_next);
    g_tx_count++;
    return 0;
}

static UINT32 g_rx_next = 0;

static int e1000_recv(void *buf, int maxlen) {
    UINT32 idx = g_rx_next;
    E1000RxDesc *d = &g_rx_desc[idx];
    if (!(d->status & 0x01)) return 0;
    g_rx_any++;
    int len = d->length;
    if (len > maxlen) len = maxlen;
    if (len > 0) {
        UINT8 *dst = (UINT8 *)buf;
        for (int i = 0; i < len; i++) dst[i] = g_rx_buf[idx][i];
    }
    d->status = 0;
    g_rx_next = (idx + 1) % RX_DESC_COUNT;
     
    e1000_write(REG_RDT, idx);
    g_rx_count++;
    return len;
}

 
static UINT16 bswap16(UINT16 x) { return (UINT16)((x >> 8) | (x << 8)); }
static UINT32 bswap32(UINT32 x) {
    return ((x >> 24) & 0xFF) | ((x >> 8) & 0xFF00)
         | ((x << 8) & 0xFF0000) | ((x << 24) & 0xFF000000u);
}
#define HTONS(x) bswap16(x)
#define HTONL(x) bswap32(x)

 
typedef struct __attribute__((packed)) {
    UINT8 dst[6]; UINT8 src[6]; UINT16 ethertype;
} EthHeader;

typedef struct __attribute__((packed)) {
    UINT16 htype, ptype; UINT8 hlen, plen; UINT16 oper;
    UINT8 sha[6]; UINT8 spa[4]; UINT8 tha[6]; UINT8 tpa[4];
} ArpPacket;

typedef struct __attribute__((packed)) {
    UINT8 ver_ihl; UINT8 tos; UINT16 total_len; UINT16 id;
    UINT16 flags_frag; UINT8 ttl; UINT8 proto; UINT16 checksum;
    UINT8 src[4]; UINT8 dst[4];
} IpHeader;

typedef struct __attribute__((packed)) {
    UINT16 src_port, dst_port; UINT16 length; UINT16 checksum;
} UdpHeader;

typedef struct __attribute__((packed)) {
    UINT16 src_port, dst_port;
    UINT32 seq, ack;
    UINT16 data_off_flags;
    UINT16 window;
    UINT16 checksum;
    UINT16 urgent;
} TcpHeader;

#define ETH_IP   0x0800
#define ETH_ARP  0x0806
#define IP_ICMP  1
#define IP_TCP   6
#define IP_UDP   17

#define TCP_FIN  0x01
#define TCP_SYN  0x02
#define TCP_RST  0x04
#define TCP_PSH  0x08
#define TCP_ACK  0x10

static UINT16 ip_checksum(const void *data, int len) {
    const UINT8 *p = (const UINT8 *)data;
    UINT32 sum = 0;
    while (len > 1) { sum += ((UINT16)p[0] << 8) | p[1]; p += 2; len -= 2; }
    if (len) sum += ((UINT16)p[0] << 8);
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return (UINT16)~sum;
}

static UINT32 ip_be(UINT32 host) {
    return ((host & 0xFF) << 24) | ((host & 0xFF00) << 8)
         | ((host >> 8) & 0xFF00) | ((host >> 24) & 0xFF);
}

 
static int arp_resolve(UINT32 ip, UINT8 out_mac[6], int timeout_ms) {
    static UINT8 frame[60];
    for (int i = 0; i < 60; i++) frame[i] = 0;

    EthHeader *eth = (EthHeader *)frame;
    for (int i = 0; i < 6; i++) eth->dst[i] = 0xFF;
    for (int i = 0; i < 6; i++) eth->src[i] = g_mac[i];
    eth->ethertype = HTONS(ETH_ARP);

    ArpPacket *arp = (ArpPacket *)(frame + sizeof(EthHeader));
    arp->htype = HTONS(1); arp->ptype = HTONS(ETH_IP);
    arp->hlen = 6; arp->plen = 4; arp->oper = HTONS(1);
    for (int i = 0; i < 6; i++) arp->sha[i] = g_mac[i];

    UINT32 sip = ip_be(g_ip);
    arp->spa[0] = (UINT8)(sip >> 24); arp->spa[1] = (UINT8)(sip >> 16);
    arp->spa[2] = (UINT8)(sip >> 8);  arp->spa[3] = (UINT8)(sip);

    for (int i = 0; i < 6; i++) arp->tha[i] = 0;

    UINT32 tip = ip_be(ip);
    arp->tpa[0] = (UINT8)(tip >> 24); arp->tpa[1] = (UINT8)(tip >> 16);
    arp->tpa[2] = (UINT8)(tip >> 8);  arp->tpa[3] = (UINT8)(tip);

    e1000_send(frame, 60);

    UINT64 deadline = net_tsc() + MS_TO_TSC(timeout_ms);
    static UINT8 rx[PKT_BUF_SIZE];
    while (net_tsc() < deadline) {
        thread_yield(); /* cooperative: let the UI run while we poll for packets */
        int n = e1000_recv(rx, sizeof(rx));
        if (n < (int)(sizeof(EthHeader) + sizeof(ArpPacket))) continue;
        EthHeader *re = (EthHeader *)rx;
        if (re->ethertype != HTONS(ETH_ARP)) continue;
        ArpPacket *ra = (ArpPacket *)(rx + sizeof(EthHeader));
        if (ra->oper != HTONS(2)) continue;
        if (ra->spa[0] != (UINT8)(tip >> 24) || ra->spa[1] != (UINT8)(tip >> 16) ||
            ra->spa[2] != (UINT8)(tip >> 8)  || ra->spa[3] != (UINT8)(tip)) continue;
        for (int j = 0; j < 6; j++) out_mac[j] = ra->sha[j];
        return 0;
    }
    return -1;
}

 
#define GW_MAC_TTL_MS 10000

static int gw_mac_ensure(void) {
    if (g_gateway_mac[0] || g_gateway_mac[1] || g_gateway_mac[2])
        if (net_tsc() - g_gw_mac_tsc < MS_TO_TSC(GW_MAC_TTL_MS))
            return 0;
    if (arp_resolve(g_gateway_ip, g_gateway_mac, 1000) != 0) return -1;
    g_gw_mac_tsc = net_tsc();
    return 0;
}

 
static UINT16 g_ip_id = 1;

static int ip_send_raw(const UINT8 *dst_mac, UINT32 src_ip, UINT32 dst_ip,
                       UINT8 proto, const void *payload, int payload_len) {
    static UINT8 frame[PKT_BUF_SIZE];
    if ((int)sizeof(EthHeader) + 20 + payload_len > (int)sizeof(frame)) return -1;

    EthHeader *eth = (EthHeader *)frame;
    for (int i = 0; i < 6; i++) eth->dst[i] = dst_mac[i];
    for (int i = 0; i < 6; i++) eth->src[i] = g_mac[i];
    eth->ethertype = HTONS(ETH_IP);

    IpHeader *ip = (IpHeader *)(frame + sizeof(EthHeader));
    ip->ver_ihl = 0x45; ip->tos = 0;
    ip->total_len = HTONS(20 + payload_len);
    ip->id = HTONS(g_ip_id++);
    ip->flags_frag = 0;
    ip->ttl = 64;
    ip->proto = proto;
    ip->checksum = 0;

    UINT32 sip = ip_be(src_ip);
    UINT32 dip = ip_be(dst_ip);
    ip->src[0] = (UINT8)(sip >> 24); ip->src[1] = (UINT8)(sip >> 16);
    ip->src[2] = (UINT8)(sip >> 8);  ip->src[3] = (UINT8)(sip);
    ip->dst[0] = (UINT8)(dip >> 24); ip->dst[1] = (UINT8)(dip >> 16);
    ip->dst[2] = (UINT8)(dip >> 8);  ip->dst[3] = (UINT8)(dip);

    ip->checksum = HTONS(ip_checksum(ip, 20));

    UINT8 *p = frame + sizeof(EthHeader) + 20;
    const UINT8 *s = (const UINT8 *)payload;
    for (int i = 0; i < payload_len; i++) p[i] = s[i];

    return e1000_send(frame, sizeof(EthHeader) + 20 + payload_len);
}

static int ip_send(UINT32 dst_ip, UINT8 proto, const void *payload, int payload_len) {
    UINT8 bcast[6] = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};
    if (dst_ip == 0xFFFFFFFF)
        return ip_send_raw(bcast, g_ip, dst_ip, proto, payload, payload_len);
    return ip_send_raw(g_gateway_mac, g_ip, dst_ip, proto, payload, payload_len);
}

 
int net_ping(UINT32 ip, int timeout_ms, int *rtt_ms) {
    if (!g_ready) return -1;
    if (gw_mac_ensure() != 0) return -2;

    static UINT8 icmp[64];
    icmp[0] = 8; icmp[1] = 0; icmp[2] = 0; icmp[3] = 0;
    icmp[4] = 0x12; icmp[5] = 0x34; icmp[6] = 0; icmp[7] = 1;
    for (int i = 8; i < 32; i++) icmp[i] = (UINT8)i;
    UINT16 ck = ip_checksum(icmp, 32);
    icmp[2] = (UINT8)(ck >> 8); icmp[3] = (UINT8)(ck);

    UINT64 sent_at = net_tsc();
    ip_send(ip, IP_ICMP, icmp, 32);

    static UINT8 rx[PKT_BUF_SIZE];
    UINT64 deadline = net_tsc() + MS_TO_TSC(timeout_ms);
    while (net_tsc() < deadline) {
        thread_yield(); /* cooperative: let the UI run while we poll for packets */
        int n = e1000_recv(rx, sizeof(rx));
        if (n < (int)(sizeof(EthHeader) + 20 + 8)) continue;
        EthHeader *re = (EthHeader *)rx;
        if (re->ethertype != HTONS(ETH_IP)) continue;
        IpHeader *rip = (IpHeader *)(rx + sizeof(EthHeader));
        if (rip->proto != IP_ICMP) continue;
        UINT8 *ricmp = rx + sizeof(EthHeader) + 20;
        if (ricmp[0] != 0) continue;
        if (rtt_ms) {
            UINT64 elapsed = net_tsc() - sent_at;
            *rtt_ms = (int)(elapsed / (net_tsc_hz() / 1000ULL));
        }
        return 0;
    }
    return -3;
}

 
static UINT16 g_udp_src = 40000;

static int udp_send(UINT32 dst_ip, UINT16 dst_port, UINT16 src_port,
                    const void *data, int len) {
    static UINT8 buf[1024];
    if (len + 8 > (int)sizeof(buf)) return -1;
    UdpHeader *u = (UdpHeader *)buf;
    u->src_port = HTONS(src_port);
    u->dst_port = HTONS(dst_port);
    u->length   = HTONS(8 + len);
    u->checksum = 0;
    const UINT8 *s = (const UINT8 *)data;
    for (int i = 0; i < len; i++) buf[8 + i] = s[i];
    return ip_send(dst_ip, IP_UDP, buf, 8 + len);
}

int net_udp_send_raw(const UINT8 *dst_mac,
                     UINT32 src_ip, UINT32 dst_ip,
                     UINT16 src_port, UINT16 dst_port,
                     const void *payload, int len) {
    static UINT8 buf[1024];
    if (len + 8 > (int)sizeof(buf)) return -1;
    UdpHeader *u = (UdpHeader *)buf;
    u->src_port = HTONS(src_port);
    u->dst_port = HTONS(dst_port);
    u->length   = HTONS(8 + len);
    u->checksum = 0;
    const UINT8 *s = (const UINT8 *)payload;
    for (int i = 0; i < len; i++) buf[8 + i] = s[i];
    return ip_send_raw(dst_mac, src_ip, dst_ip, IP_UDP, buf, 8 + len);
}

int net_udp_recv(UINT16 port, UINT8 *out, int out_max, int timeout_ms) {
    UINT64 deadline = net_tsc() + MS_TO_TSC(timeout_ms);
    static UINT8 rx[PKT_BUF_SIZE];
    while (net_tsc() < deadline) {
        thread_yield(); /* cooperative: let the UI run while we poll for packets */
        int n = e1000_recv(rx, sizeof(rx));
        if (n < (int)(sizeof(EthHeader) + 20 + 8)) continue;
        EthHeader *re = (EthHeader *)rx;
        if (re->ethertype != HTONS(ETH_IP)) continue;
        IpHeader *rip = (IpHeader *)(rx + sizeof(EthHeader));
        if (rip->proto != IP_UDP) continue;
        int ip_hdr_len = (rip->ver_ihl & 0x0F) * 4;
        if (ip_hdr_len < 20) continue;
        int udp_off = (int)sizeof(EthHeader) + ip_hdr_len;
        if (n < udp_off + 8) continue;
        UdpHeader *ru = (UdpHeader *)(rx + udp_off);
        if (ru->dst_port != HTONS(port)) continue;
        int udp_len = bswap16(ru->length) - 8;
        int avail = n - udp_off - 8;
        if (udp_len < 0) continue;
         
        if (udp_len > avail) udp_len = avail;
        if (udp_len > out_max) udp_len = out_max;
        UINT8 *rdata = rx + udp_off + 8;
        for (int k = 0; k < udp_len; k++) out[k] = rdata[k];
        return udp_len;
    }
    return -1;
}

 
static UINT32 g_dns_seq = 0;

static int dns_query(const char *name, UINT32 dns_ip, UINT8 *resp, int resp_max) {
    static UINT8 q[512];
    static UINT8 rx[PKT_BUF_SIZE];

     
    UINT32 t = (UINT32)net_tsc();
    UINT16 id = (UINT16)(t ^ (t >> 16) ^ ++g_dns_seq);
    if (id == 0) id = 0xABCD;

    q[0]=(UINT8)(id >> 8); q[1]=(UINT8)id; q[2]=0x01; q[3]=0x00;
    q[4]=0; q[5]=1; q[6]=0; q[7]=0; q[8]=0; q[9]=0; q[10]=0; q[11]=0;
    int qi = 12;
    const char *p = name;
    while (*p) {
        const char *dot = p;
        while (*dot && *dot != '.') dot++;
        int len = (int)(dot - p);
        if (len > 63) return -1;
        if (qi + len + 6 > (int)sizeof(q)) return -1;   /* +len byte +label +5 tail */
        q[qi++] = (UINT8)len;
        for (int i = 0; i < len; i++) q[qi++] = (UINT8)p[i];
        if (!*dot) break;
        p = dot + 1;
    }
    q[qi++] = 0; q[qi++] = 0; q[qi++] = 1; q[qi++] = 0; q[qi++] = 1;

    UINT16 sport = g_udp_src++;
    UINT32 want = ip_be(dns_ip);

    /* Two attempts, 200 ms each. */
    for (int attempt = 0; attempt < 2; attempt++) {
        udp_send(dns_ip, 53, sport, q, qi);

        UINT64 deadline = net_tsc() + MS_TO_TSC(200);
        while (net_tsc() < deadline) {
            thread_yield(); /* cooperative: let the UI run while we poll */
            int n = e1000_recv(rx, sizeof(rx));
            if (n < (int)(sizeof(EthHeader) + 20 + 8)) continue;
            EthHeader *re = (EthHeader *)rx;
            if (re->ethertype != HTONS(ETH_IP)) continue;
            IpHeader *rip = (IpHeader *)(rx + sizeof(EthHeader));
            if (rip->proto != IP_UDP) continue;
            if (rip->src[0] != (UINT8)(want >> 24) || rip->src[1] != (UINT8)(want >> 16) ||
                rip->src[2] != (UINT8)(want >> 8)  || rip->src[3] != (UINT8)want) continue;
            int ip_hdr_len = (rip->ver_ihl & 0x0F) * 4;
            if (ip_hdr_len < 20) continue;
            int udp_off = (int)sizeof(EthHeader) + ip_hdr_len;
            if (n < udp_off + 8) continue;
            UdpHeader *ru = (UdpHeader *)(rx + udp_off);
            if (ru->dst_port != HTONS(sport)) continue;
            const UINT8 *rdata = rx + udp_off + 8;
            int avail = n - udp_off - 8;
            int udp_len = bswap16(ru->length) - 8;
            if (udp_len < 12) continue;
            if (udp_len > avail) udp_len = avail;
            if (udp_len > resp_max) udp_len = resp_max;
            if (udp_len < 12) continue;
            if (rdata[0] != (UINT8)(id >> 8) || rdata[1] != (UINT8)id) continue;
            if ((rdata[2] & 0x80) == 0) continue;      /* QR: must be a reply */
            for (int k = 0; k < udp_len; k++) resp[k] = rdata[k];
            return udp_len;
        }
    }
    return -1;
}

/* Small DNS cache: a page fetches many resources from the same few hosts,
 * and a fresh query per resource is both slow and flaky (a lost reply under
 * RX-ring pressure fails the whole fetch). Cached for the boot. */
#define DNS_CACHE_MAX 12
static struct { char host[64]; UINT32 ip; } g_dns_cache[DNS_CACHE_MAX];
static int g_dns_cache_n = 0;

static int dns_cache_get(const char *host, UINT32 *out) {
    for (int i = 0; i < g_dns_cache_n; i++) {
        const char *a = g_dns_cache[i].host, *b = host;
        while (*a && *b && *a == *b) { a++; b++; }
        if (*a == 0 && *b == 0) { *out = g_dns_cache[i].ip; return 1; }
    }
    return 0;
}
static void dns_cache_put(const char *host, UINT32 ip) {
    if (g_dns_cache_n >= DNS_CACHE_MAX) return;
    int i = 0;
    while (host[i] && i < 63) { g_dns_cache[g_dns_cache_n].host[i] = host[i]; i++; }
    g_dns_cache[g_dns_cache_n].host[i] = 0;
    g_dns_cache[g_dns_cache_n].ip = ip;
    g_dns_cache_n++;
}

int net_dns(const char *host, UINT32 *out_ip) {
    if (!g_ready) return -1;
    if (dns_cache_get(host, out_ip)) return 0;
    if (gw_mac_ensure() != 0) return -2;

    static UINT8 resp[512];
    int n = 0;
    /* Retry: a UDP reply can be lost while the RX ring is still draining a
     * previous TCP stream. Three attempts with a short backoff. */
    for (int attempt = 0; attempt < 3; attempt++) {
        n = dns_query(host, g_dns_ip, resp, sizeof(resp));
        if (n >= 12 && (resp[3] & 0x0F) == 0) break;
        UINT64 dl = net_tsc() + MS_TO_TSC(150);
        while (net_tsc() < dl) thread_yield();
    }
    if (n < 12) return -3;
    if (resp[3] & 0x0F) return -4;
    int an = (resp[6] << 8) | resp[7];
    if (an < 1) return -5;

    int i = 12;
    while (i < n && resp[i] != 0) {
        if ((resp[i] & 0xC0) == 0xC0) { i += 2; break; }
        i += resp[i] + 1;
    }
    if (i < n && resp[i] == 0) i++;
    i += 4;

    for (int a = 0; a < an && i + 12 <= n; a++) {
        if ((resp[i] & 0xC0) == 0xC0) i += 2;
        else { while (i < n && resp[i]) i += resp[i] + 1; i++; }
        if (i + 10 > n) break;
        UINT16 type  = (resp[i] << 8) | resp[i+1];
        UINT16 rdlen = (resp[i+8] << 8) | resp[i+9];
        i += 10;
        if (type == 1 && rdlen == 4) {
            *out_ip = ((UINT32)resp[i])
                    | ((UINT32)resp[i+1] << 8)
                    | ((UINT32)resp[i+2] << 16)
                    | ((UINT32)resp[i+3] << 24);
            dns_cache_put(host, *out_ip);
            return 0;
        }
        i += rdlen;
    }
    return -6;
}

 
typedef struct {
    int active;
    UINT32 remote_ip;
    UINT16 remote_port, local_port;
    UINT32 snd_next, snd_una, rcv_next;
    int state;
    UINT8 rxbuf[8192];
    int rxlen, rx_closed;
} TcpConn;

static TcpConn g_tcp;
static UINT32  g_tcp_port_next = 50000;

static int tcp_send_segment(TcpConn *c, UINT8 flags, const void *data, int len) {
    static UINT8 seg[PKT_BUF_SIZE];
    if (len + 20 > (int)sizeof(seg)) return -1;
    TcpHeader *t = (TcpHeader *)seg;
    t->src_port = HTONS(c->local_port);
    t->dst_port = HTONS(c->remote_port);
    t->seq = HTONL(c->snd_next);
    t->ack = (flags & TCP_ACK) ? HTONL(c->rcv_next) : 0;
    t->data_off_flags = HTONS((UINT16)((5 << 12) | flags));
    t->window = HTONS(8192);
    t->checksum = 0;
    t->urgent = 0;
    const UINT8 *s = (const UINT8 *)data;
    for (int i = 0; i < len; i++) seg[20 + i] = s[i];

    /* seg is PKT_BUF_SIZE bytes and the guard above admits 20+len up to
     * PKT_BUF_SIZE, so the pseudo-header buffer must hold 12+PKT_BUF_SIZE. */
    static UINT8 pseudo[12 + PKT_BUF_SIZE];
    UINT32 sip = ip_be(g_ip), dip = ip_be(c->remote_ip);
    pseudo[0]  = (UINT8)(sip >> 24); pseudo[1]  = (UINT8)(sip >> 16);
    pseudo[2]  = (UINT8)(sip >> 8);  pseudo[3]  = (UINT8)(sip);
    pseudo[4]  = (UINT8)(dip >> 24); pseudo[5]  = (UINT8)(dip >> 16);
    pseudo[6]  = (UINT8)(dip >> 8);  pseudo[7]  = (UINT8)(dip);
    pseudo[8]  = 0;
    pseudo[9]  = IP_TCP;
    UINT16 total = (UINT16)(20 + len);
    pseudo[10] = (UINT8)(total >> 8);
    pseudo[11] = (UINT8)(total);
    for (int i = 0; i < 20 + len; i++) pseudo[12 + i] = seg[i];
    t->checksum = HTONS(ip_checksum(pseudo, 12 + 20 + len));

    ip_send(c->remote_ip, IP_TCP, seg, 20 + len);
    c->snd_next += len;
    if (flags & (TCP_SYN | TCP_FIN)) c->snd_next += 1;
    return 0;
}

static int tcp_handle(TcpConn *c, const UINT8 *seg, int seg_len) {
    if (seg_len < 20) return 0;
    const TcpHeader *t = (const TcpHeader *)seg;
    UINT16 sport = bswap16(t->src_port), dport = bswap16(t->dst_port);
    if (sport != c->remote_port || dport != c->local_port) return 0;

    UINT32 seq = bswap32(t->seq), ack = bswap32(t->ack);
    UINT16 dfl = bswap16(t->data_off_flags);
    UINT8 flags = dfl & 0xFF;
    int hdr_len = ((dfl >> 12) & 0xF) * 4;
    if (hdr_len < 20) hdr_len = 20;
    int payload = seg_len - hdr_len;
    if (payload < 0) payload = 0;

    if (flags & TCP_RST) { c->state = 0; return 1; }
    if ((flags & TCP_ACK) && ack > c->snd_una) c->snd_una = ack;

    if (c->state == 1 && (flags & TCP_SYN) && (flags & TCP_ACK)) {
        c->rcv_next = seq + 1;
        c->snd_una  = ack;
        tcp_send_segment(c, TCP_ACK, 0, 0);
        c->state = 2;
        return 1;
    }
    if (c->state != 2 && c->state != 3) return 0;

    if (payload > 0) {
        if (seq == c->rcv_next) {
            int room = (int)sizeof(c->rxbuf) - c->rxlen;
            int take = payload < room ? payload : room;
            const UINT8 *p = seg + hdr_len;
            for (int i = 0; i < take; i++) c->rxbuf[c->rxlen + i] = p[i];
            c->rxlen += take;
            /* Advance by what we actually stored, not by the full payload:
             * bytes that did not fit stay unacknowledged and get retransmitted
             * once the reader drains rxbuf. */
            c->rcv_next += take;
        }
        /* Duplicates (seq < rcv_next) and out-of-order segments
         * (seq > rcv_next) store nothing, but must still be acknowledged:
         * the ACK carries rcv_next, which is what makes the peer retransmit
         * the gap instead of advancing past data we never took. */
        tcp_send_segment(c, TCP_ACK, 0, 0);
    }
    /* Only consume a FIN that sits exactly at the expected offset, otherwise
     * a duplicate/retransmitted FIN would bump rcv_next a second time. */
    if ((flags & TCP_FIN) && seq + (UINT32)payload == c->rcv_next) {
        c->rcv_next += 1;
        tcp_send_segment(c, TCP_ACK, 0, 0);
        c->rx_closed = 1;
    }
    return 1;
}

int net_tcp_connect(UINT32 ip, UINT16 port) {
    if (!g_ready) return -1;
    if (gw_mac_ensure() != 0) return -2;
     
    {
        static UINT8 trash[PKT_BUF_SIZE];
        for (int i = 0; i < 256; i++) {
            if (e1000_recv(trash, sizeof(trash)) == 0) break;
        }
    }

    TcpConn *c = &g_tcp;
    for (int i = 0; i < (int)sizeof(TcpConn); i++) ((UINT8 *)c)[i] = 0;
    c->remote_ip   = ip;
    c->remote_port = port;
    c->local_port  = g_tcp_port_next++;
    c->snd_next    = (UINT32)(net_tsc() & 0x7FFFFFFF);
    c->snd_una     = c->snd_next;
    c->state       = 1;

    tcp_send_segment(c, TCP_SYN, 0, 0);

    UINT32 frames_seen = 0, frames_ip = 0, frames_tcp = 0, frames_matched = 0;

    UINT64 deadline = net_tsc() + MS_TO_TSC(1500);
    static UINT8 rx[PKT_BUF_SIZE];
    while (net_tsc() < deadline) {
        thread_yield(); /* cooperative: let the UI run while we poll for packets */
        int n = e1000_recv(rx, sizeof(rx));
        if (n < (int)(sizeof(EthHeader) + 20 + 20)) continue;
        frames_seen++;
        EthHeader *re = (EthHeader *)rx;
        if (re->ethertype != HTONS(ETH_IP)) continue;
        frames_ip++;
        IpHeader *rip = (IpHeader *)(rx + sizeof(EthHeader));
        if (rip->proto != IP_TCP) continue;
        frames_tcp++;
        int ip_hdr_len = (rip->ver_ihl & 0x0F) * 4;
        int seg_len = bswap16(rip->total_len) - ip_hdr_len;
         
        int seg_avail = n - (int)sizeof(EthHeader) - ip_hdr_len;
        if (seg_len > seg_avail) seg_len = seg_avail;
        if (seg_len < 0) seg_len = 0;
        const TcpHeader *t = (const TcpHeader *)(rx + sizeof(EthHeader) + ip_hdr_len);
        UINT16 sport = bswap16(t->src_port);
        UINT16 dport = bswap16(t->dst_port);
        if (sport == c->remote_port && dport == c->local_port) frames_matched++;
        tcp_handle(c, rx + sizeof(EthHeader) + ip_hdr_len, seg_len);
        if (c->state == 2) return 0;
        if (c->state == 0) return -3;
    }

    if (frames_seen == 0)    return -8;
    if (frames_ip == 0)      return -7;
    if (frames_tcp == 0)     return -6;
    if (frames_matched == 0) return -5;
    return -4;
}

int net_tcp_send(int s, const void *data, int len) {
    (void)s;
    TcpConn *c = &g_tcp;
    if (c->state != 2) return -1;
    const UINT8 *p = (const UINT8 *)data;
    int sent = 0;
    while (sent < len) {
        int chunk = len - sent;
        if (chunk > 1400) chunk = 1400;
        tcp_send_segment(c, TCP_ACK | TCP_PSH, p + sent, chunk);
        sent += chunk;

        UINT64 deadline = net_tsc() + MS_TO_TSC(500);
        static UINT8 rx[PKT_BUF_SIZE];
        while (net_tsc() < deadline) {
            thread_yield(); /* cooperative: let the UI run while we poll */
            int n = e1000_recv(rx, sizeof(rx));
            if (n < (int)(sizeof(EthHeader) + 20 + 20)) continue;
            EthHeader *re = (EthHeader *)rx;
            if (re->ethertype != HTONS(ETH_IP)) continue;
            IpHeader *rip = (IpHeader *)(rx + sizeof(EthHeader));
            if (rip->proto != IP_TCP) continue;
            int ip_hdr_len = (rip->ver_ihl & 0x0F) * 4;
            int seg_len = bswap16(rip->total_len) - ip_hdr_len;
            int seg_avail = n - (int)sizeof(EthHeader) - ip_hdr_len;
            if (seg_len > seg_avail) seg_len = seg_avail;
            if (seg_len < 0) seg_len = 0;
            tcp_handle(c, rx + sizeof(EthHeader) + ip_hdr_len, seg_len);
            if (c->snd_una >= c->snd_next) break;
        }
    }
    return len;
}

int net_tcp_recv(int s, void *buf, int max, int timeout_ms) {
    (void)s;
    TcpConn *c = &g_tcp;
    if (c->state != 2 && c->state != 3) return -1;

    if (c->rxlen > 0) {
        int n = c->rxlen < max ? c->rxlen : max;
        UINT8 *d = (UINT8 *)buf;
        for (int i = 0; i < n; i++) d[i] = c->rxbuf[i];
        for (int i = n; i < c->rxlen; i++) c->rxbuf[i - n] = c->rxbuf[i];
        c->rxlen -= n;
        return n;
    }
    if (c->rx_closed) return 0;

    static UINT8 rx[PKT_BUF_SIZE];
    UINT64 deadline = net_tsc() + MS_TO_TSC(timeout_ms);
    while (net_tsc() < deadline) {
        thread_yield(); /* cooperative: let the UI run while we poll for packets */
        int n = e1000_recv(rx, sizeof(rx));
        if (n < (int)(sizeof(EthHeader) + 20 + 20)) continue;
        EthHeader *re = (EthHeader *)rx;
        if (re->ethertype != HTONS(ETH_IP)) continue;
        IpHeader *rip = (IpHeader *)(rx + sizeof(EthHeader));
        if (rip->proto != IP_TCP) continue;
int ip_hdr_len = (rip->ver_ihl & 0x0F) * 4;
            int seg_len = bswap16(rip->total_len) - ip_hdr_len;
            int seg_avail = n - (int)sizeof(EthHeader) - ip_hdr_len;
            if (seg_len > seg_avail) seg_len = seg_avail;
            if (seg_len < 0) seg_len = 0;
            tcp_handle(c, rx + sizeof(EthHeader) + ip_hdr_len, seg_len);

            if (c->rxlen > 0) {
            int take = c->rxlen < max ? c->rxlen : max;
            UINT8 *d = (UINT8 *)buf;
            for (int k = 0; k < take; k++) d[k] = c->rxbuf[k];
            for (int k = take; k < c->rxlen; k++) c->rxbuf[k - take] = c->rxbuf[k];
            c->rxlen -= take;
            return take;
        }
        if (c->rx_closed) return 0;
    }
    return 0;
}

void net_tcp_close(int s) {
    (void)s;
    TcpConn *c = &g_tcp;
    if (c->state == 2) {
        tcp_send_segment(c, TCP_ACK | TCP_FIN, 0, 0);
        c->state = 3;
    }
    c->state = 0;
}

 
void net_get_mac(UINT8 out[6]) { for (int i = 0; i < 6; i++) out[i] = g_mac[i]; }
UINT32 net_get_ip(void)        { return g_ip; }
UINT32 net_get_gateway(void)   { return g_gateway_ip; }
UINT32 net_get_dns(void)       { return g_dns_ip; }
UINT32 net_get_mask(void)      { return g_netmask; }
int    net_ready(void)         { return g_ready; }
UINT32 net_rx_count(void)      { return g_rx_count; }
UINT32 net_tx_count(void)      { return g_tx_count; }
UINT32 net_rx_any_count(void)  { return g_rx_any; }

 
void net_trace_pkt(const void *frame, int len) {
    const UINT8 *p = (const UINT8 *)frame;
    for (int i = 0; i < len && i < 160; i += 16) {
        fbcon_dbg("pkt ");
        for (int k = 0; k < 16 && i + k < len; k++) {
            const char *hx = "0123456789abcdef";
            fbcon_dbg("");
            outb(0x3F8, (UINT8)hx[p[i+k] >> 4]);
            outb(0x3F8, (UINT8)hx[p[i+k] & 15]);
            fbcon_dbg(" ");
        }
        fbcon_dbg("\n");
    }
}
UINT64 net_rx_desc_addr(void)  { return (UINT64)(UINTN)&g_rx_desc[0]; }
UINT64 net_tx_desc_addr(void)  { return (UINT64)(UINTN)&g_tx_desc[0]; }

int net_set_address(UINT32 ip, UINT32 mask, UINT32 gateway, UINT32 dns) {
    g_ip = ip;
    g_netmask = mask;
    g_gateway_ip = gateway;
    g_dns_ip = dns;
     
    for (int i = 0; i < 6; i++) g_gateway_mac[i] = 0;
    g_gw_mac_tsc = 0;
    return 0;
}

 
extern int netcfg_load(const char *path);
extern int dhcp_discover(void);

int net_init(void) {
    g_ready = 0;
    net_tsc_hz();

    for (int dev = 0; dev < 32; dev++) {
        UINT32 vid = pci_read(0, dev, 0, 0);
        if ((vid & 0xFFFF) == 0xFFFF) continue;
        for (int fn = 0; fn < 8; fn++) {
            UINT32 id = pci_read(0, dev, fn, 0);
            UINT16 vendor = (UINT16)(id & 0xFFFF);
            UINT16 device = (UINT16)(id >> 16);
            if (vendor == 0xFFFF) continue;
            if (vendor != 0x8086) continue;
            /* expanded Intel e1000/e1000e compatibility list */
            if (device != 0x100E && device != 0x100F && device != 0x153A
             && device != 0x10D3 && device != 0x1004 && device != 0x1008
             && device != 0x10C9 && device != 0x10A7 && device != 0x10A9
             && device != 0x107C && device != 0x107D && device != 0x107E
             && device != 0x107F && device != 0x1019 && device != 0x101A
             && device != 0x101D && device != 0x101E && device != 0x1026
             && device != 0x1027 && device != 0x1028 && device != 0x1502
             && device != 0x1503 && device != 0x153B && device != 0x1559
             && device != 0x15A0 && device != 0x15A1 && device != 0x15A2
             && device != 0x15A3 && device != 0x156F && device != 0x1570
             && device != 0x1A1C && device != 0x1A1D && device != 0x1A1E
             && device != 0x1A1F) continue;

            UINT32 cmd = pci_read(0, dev, fn, 0x04);
            cmd |= 0x0006;
            pci_write(0, dev, fn, 0x04, cmd);

            UINT32 bar0 = pci_read(0, dev, fn, 0x10);
            bar0 &= 0xFFFFFFF0u;
            g_mmio = (volatile UINT32 *)(UINTN)bar0;
            if (!g_mmio) return -1;
            if (e1000_init() != 0) return -2;

             
            if (netcfg_load("/sdata/network.conf") == 0) {
                /* static config */
            } else if (dhcp_discover() == 0) {
                /* DHCP lease */
            } else {
                g_ip         = NET_FALLBACK_IP;
                g_gateway_ip = NET_FALLBACK_GATEWAY;
                g_dns_ip     = NET_FALLBACK_DNS;
                g_netmask    = NET_FALLBACK_MASK;
            }

g_ready = 1;
            return 0;
        }
    }
    /* detection pass for common unsupported NICs (compat visibility) */
    for (int dev = 0; dev < 32; dev++) {
        for (int fn = 0; fn < 8; fn++) {
            UINT32 id = pci_read(0, dev, fn, 0);
            UINT16 vendor = (UINT16)(id & 0xFFFF);
            UINT16 device = (UINT16)(id >> 16);
            if (vendor == 0xFFFF) continue;
            if (vendor == 0x10EC && (device == 0x8139 || device == 0x8168 || device == 0x8169 || device == 0x8136)) {
                /* Realtek NIC detected but driver not implemented yet */
                return -4;
            }
        }
    }
    return -3;
}
