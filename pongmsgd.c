/* pongmsgd - print incoming ICMPv6 echo requests seen on a raw packet socket */

#include <arpa/inet.h>
#include <errno.h>
#include <net/ethernet.h>
#include <net/if.h>
#include <net/if_arp.h>
#include <netinet/icmp6.h>
#include <netinet/in.h>
#include <netinet/ip6.h>
#include <netpacket/packet.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define VLAN_TAG_LEN 4

static uint8_t frame[256 * 1024];

static uint16_t get16(const uint8_t *p) {
  return (uint16_t)(p[0] << 8 | p[1]);
}

static int all_printable(const uint8_t *p, size_t len) {
  for (size_t i = 0; i < len; i++) {
    if (p[i] < 0x20 || p[i] > 0x7e) return 0;
  }
  return len > 0;
}

static void print_ping(const struct in6_addr *src, unsigned int ifindex,
 const uint8_t *payload, size_t len) {
  char when[64];
  char addr[INET6_ADDRSTRLEN];
  char ifname[IF_NAMESIZE];
  time_t now = time(NULL);
  struct tm tm;

  localtime_r(&now, &tm);
  strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", &tm);
  inet_ntop(AF_INET6, src, addr, sizeof(addr));

  printf("%s %s", when, addr);
  /* A link-local address is only meaningful along with its interface */
  if (IN6_IS_ADDR_LINKLOCAL(src) && if_indextoname(ifindex, ifname)) {
    printf("%%%s", ifname);
  }
  if (all_printable(payload, len)) {
    printf(" %zu bytes: %.*s", len, (int)len, (const char *)payload);
  }
  putchar('\n');
}

static void handle_frame(const uint8_t *p, size_t len, unsigned int ifindex) {
  struct in6_addr src;
  uint16_t type;
  uint8_t next;
  size_t plen;

  if (len < ETH_HLEN) return;
  type = get16(p + 12);
  p += ETH_HLEN;
  len -= ETH_HLEN;

  while (type == ETHERTYPE_VLAN || type == 0x88a8) {
    if (len < VLAN_TAG_LEN) return;
    type = get16(p + 2);
    p += VLAN_TAG_LEN;
    len -= VLAN_TAG_LEN;
  }

  if (type != ETHERTYPE_IPV6 || len < sizeof(struct ip6_hdr)) return;
  if (p[0] >> 4 != 6) return;
  plen = get16(p + 4);
  next = p[6];
  memcpy(&src, p + 8, sizeof(src));
  p += sizeof(struct ip6_hdr);
  len -= sizeof(struct ip6_hdr);

  /* Use the IPv6 length, as short ethernet frames have trailing padding */
  if (plen > len) return;
  len = plen;

  /* Skip extension headers. Fragmented packets are ignored. */
  while (next == IPPROTO_HOPOPTS || next == IPPROTO_ROUTING
   || next == IPPROTO_DSTOPTS) {
    size_t hlen;
    if (len < 8) return;
    hlen = ((size_t)p[1] + 1) * 8;
    if (hlen > len) return;
    next = p[0];
    p += hlen;
    len -= hlen;
  }

  if (next != IPPROTO_ICMPV6 || len < sizeof(struct icmp6_hdr)) return;
  if (p[0] != ICMP6_ECHO_REQUEST || p[1] != 0) return;

  print_ping(&src, ifindex, p + sizeof(struct icmp6_hdr),
   len - sizeof(struct icmp6_hdr));
}

int main(void) {
  int fd = socket(AF_PACKET, SOCK_RAW | SOCK_CLOEXEC, htons(ETH_P_ALL));
  if (fd < 0) {
    perror("pongmsgd: socket (needs root or CAP_NET_RAW)");
    return 1;
  }

  setvbuf(stdout, NULL, _IOLBF, 0);

  for (;;) {
    struct sockaddr_ll from;
    socklen_t fromlen = sizeof(from);
    ssize_t n = recvfrom(fd, frame, sizeof(frame), 0,
     (struct sockaddr *)&from, &fromlen);
    if (n < 0) {
      /* ENETDOWN just means some interface went down */
      if (errno == EINTR || errno == ENETDOWN || errno == ENOBUFS) continue;
      perror("pongmsgd: recvfrom");
      close(fd);
      return 1;
    }
    /* Our own outgoing pings are not from a remote */
    if (from.sll_pkttype == PACKET_OUTGOING) continue;
    /* Other link types don't have an ethernet header */
    if (from.sll_hatype != ARPHRD_ETHER
     && from.sll_hatype != ARPHRD_LOOPBACK) continue;
    handle_frame(frame, (size_t)n, (unsigned int)from.sll_ifindex);
  }
}
