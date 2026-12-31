/* pongmsg - send messages as ICMPv6 echo request payloads
 *
 * pongmsg <ipv6 address> <message...>   send one message
 * pongmsg <ipv6 address>                send each line read from stdin
 */

#include <errno.h>
#include <netdb.h>
#include <netinet/icmp6.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#define ARG_MSG_MAX 78
#define PAYLOAD_MAX 280

static int sock;
static struct sockaddr_in6 dest;
static uint16_t seq;

static int open_socket(void) {
  /* Ping sockets work unprivileged if net.ipv4.ping_group_range allows it */
  int fd = socket(AF_INET6, SOCK_DGRAM | SOCK_CLOEXEC, IPPROTO_ICMPV6);
  if (fd < 0) fd = socket(AF_INET6, SOCK_RAW | SOCK_CLOEXEC, IPPROTO_ICMPV6);
  return fd;
}

/* The kernel fills in the checksum, and on ping sockets the id as well */
static int send_ping(const char *payload, size_t len) {
  uint8_t packet[sizeof(struct icmp6_hdr) + PAYLOAD_MAX];
  struct icmp6_hdr hdr;
  ssize_t n;

  memset(&hdr, 0, sizeof(hdr));
  hdr.icmp6_type = ICMP6_ECHO_REQUEST;
  hdr.icmp6_id = htons((uint16_t)getpid());
  hdr.icmp6_seq = htons(++seq);
  memcpy(packet, &hdr, sizeof(hdr));
  memcpy(packet + sizeof(hdr), payload, len);

  do {
    n = sendto(sock, packet, sizeof(hdr) + len, 0,
     (const struct sockaddr *)&dest, sizeof(dest));
  } while (n < 0 && errno == EINTR);
  if (n < 0) {
    perror("pongmsg: sendto");
    return -1;
  }
  return 0;
}

/* Join the arguments with spaces into msg, returns the length or -1 */
static int join_args(char *msg, int count, char **args) {
  size_t len = 0;

  for (int i = 0; i < count; i++) {
    size_t alen = strlen(args[i]);
    size_t space = i > 0;
    if (alen + space > ARG_MSG_MAX - len) {
      fprintf(stderr, "pongmsg: message is longer than %d characters\n",
       ARG_MSG_MAX);
      return -1;
    }
    for (size_t j = 0; j < alen; j++) {
      unsigned char c = (unsigned char)args[i][j];
      if (c < 0x20 || c > 0x7e) {
        fprintf(stderr, "pongmsg: message is not all printable ascii\n");
        return -1;
      }
    }
    if (space) msg[len++] = ' ';
    memcpy(msg + len, args[i], alen);
    len += alen;
  }
  if (len == 0) {
    fprintf(stderr, "pongmsg: message is empty\n");
    return -1;
  }
  return (int)len;
}

static int send_lines(void) {
  char *line = NULL;
  size_t cap = 0;
  ssize_t n;
  int ret = 0;

  while ((n = getline(&line, &cap, stdin)) >= 0) {
    size_t len = (size_t)n;
    if (len > 0 && line[len - 1] == '\n') len--;
    if (len > 0 && line[len - 1] == '\r') len--;
    for (size_t off = 0; off < len; off += PAYLOAD_MAX) {
      size_t chunk = len - off;
      if (chunk > PAYLOAD_MAX) chunk = PAYLOAD_MAX;
      if (send_ping(line + off, chunk) < 0) {
        ret = -1;
        break;
      }
    }
  }
  if (ferror(stdin)) {
    perror("pongmsg: stdin");
    ret = -1;
  }
  free(line);
  return ret;
}

int main(int argc, char **argv) {
  char msg[ARG_MSG_MAX];
  int len = 0;
  int err;
  struct addrinfo hints;
  struct addrinfo *res;

  if (argc < 2) {
    fprintf(stderr, "usage: pongmsg <ipv6 address> [message...]\n");
    return 1;
  }

  /* getaddrinfo rather than inet_pton, so fe80::1%eth0 works */
  memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_INET6;
  hints.ai_socktype = SOCK_DGRAM;
  hints.ai_flags = AI_NUMERICHOST;
  err = getaddrinfo(argv[1], NULL, &hints, &res);
  if (err) {
    fprintf(stderr, "pongmsg: %s: %s\n", argv[1], gai_strerror(err));
    return 1;
  }
  memcpy(&dest, res->ai_addr, sizeof(dest));
  freeaddrinfo(res);

  if (argc > 2) {
    len = join_args(msg, argc - 2, argv + 2);
    if (len < 0) return 1;
  }

  sock = open_socket();
  if (sock < 0) {
    perror("pongmsg: socket (needs ping_group_range, root or CAP_NET_RAW)");
    return 1;
  }

  if (argc > 2) err = send_ping(msg, (size_t)len);
  else err = send_lines();

  close(sock);
  return err ? 1 : 0;
}
