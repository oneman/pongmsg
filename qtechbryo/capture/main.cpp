// qtechbryo-capture passes the pings it sees to qtechbryo over a pipe.
//
// It is its own program because it needs CAP_NET_RAW: a program with file
// capabilities runs in secure mode, where Qt, D-Bus and PipeWire ignore the
// environment they find the session through, and a GUI has no business holding
// network privileges.

#include <arpa/inet.h>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <linux/capability.h>
#include <linux/filter.h>
#include <net/ethernet.h>
#include <netinet/icmp6.h>
#include <netpacket/packet.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "../src/pingpacket.h"

static uint8_t packet[256 * 1024];

static void send(const PingRecord &record, const char *text) {
    if (fwrite(&record, sizeof(record), 1, stdout) != 1
        || fwrite(text, 1, record.textLength, stdout) != record.textLength || fflush(stdout) != 0)
        exit(1);
}

int main() {
    if (isatty(STDOUT_FILENO)) {
        fprintf(stderr, "qtechbryo-capture is started by qtechbryo\n");
        return 1;
    }

    // SOCK_DGRAM strips the link header, so VPN interfaces work as well.
    // Protocol 0 receives nothing until the filter is in place.
    const int fd = socket(AF_PACKET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        const bool denied = errno == EPERM || errno == EACCES;
        perror("qtechbryo-capture: socket");
        return denied ? CaptureNoPermission : 1;
    }

    // The kernel drops everything but echo requests, and packets with
    // extension headers, so a busy network doesn't wake this up.
    sock_filter code[] = {
        BPF_STMT(BPF_LD | BPF_B | BPF_ABS, 6),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, IPPROTO_ICMPV6, 3, 0),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, IPPROTO_HOPOPTS, 4, 0),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, IPPROTO_ROUTING, 3, 0),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, IPPROTO_DSTOPTS, 2, 3),
        BPF_STMT(BPF_LD | BPF_B | BPF_ABS, 40),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, ICMP6_ECHO_REQUEST, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, 0xffffffff),
        BPF_STMT(BPF_RET | BPF_K, 0),
    };
    const sock_fprog program{sizeof(code) / sizeof(code[0]), code};
    sockaddr_ll any{};
    any.sll_family = AF_PACKET;
    any.sll_protocol = htons(ETH_P_IPV6);
    if (setsockopt(fd, SOL_SOCKET, SO_ATTACH_FILTER, &program, sizeof(program)) < 0
        || bind(fd, reinterpret_cast<sockaddr *>(&any), sizeof(any)) < 0) {
        perror("qtechbryo-capture: socket setup");
        return 1;
    }

    // The socket was all the privilege was for.
    __user_cap_header_struct header{_LINUX_CAPABILITY_VERSION_3, 0};
    __user_cap_data_struct none[2]{};
    if (syscall(SYS_capset, &header, none) < 0) {
        perror("qtechbryo-capture: capset");
        return 1;
    }

    PingRecord hello{};
    hello.size = PingHello;
    send(hello, "");

    // Standard input closes when the app goes away, however it goes.
    pollfd fds[2] = {{fd, POLLIN, 0}, {STDIN_FILENO, POLLIN, 0}};
    for (;;) {
        if (poll(fds, 2, -1) < 0) {
            if (errno == EINTR)
                continue;
            perror("qtechbryo-capture: poll");
            return 1;
        }
        if (fds[1].revents)
            return 0;
        if (!fds[0].revents)
            continue;
        sockaddr_ll from{};
        socklen_t fromLength = sizeof(from);
        const ssize_t n = recvfrom(fd, packet, sizeof(packet), MSG_DONTWAIT,
                                   reinterpret_cast<sockaddr *>(&from), &fromLength);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == ENETDOWN || errno == ENOBUFS)
                continue;
            perror("qtechbryo-capture: recvfrom");
            return 1;
        }
        if (from.sll_pkttype == PACKET_OUTGOING || from.sll_pkttype == PACKET_OTHERHOST)
            continue;
        PingRecord record;
        const char *payload = nullptr;
        if (parsePing(packet, size_t(n), &record, &payload)) {
            record.interfaceIndex = uint32_t(from.sll_ifindex);
            send(record, payload);
        }
    }
}
