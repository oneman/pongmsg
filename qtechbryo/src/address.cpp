#include "address.h"

#include <cerrno>
#include <cstring>
#include <net/if.h>
#include <netdb.h>
#include <netinet/icmp6.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {

bool parse(const QString &text, sockaddr_in6 *address) {
    addrinfo hints{};
    hints.ai_family = AF_INET6;
    hints.ai_socktype = SOCK_DGRAM;
    hints.ai_flags = AI_NUMERICHOST;
    addrinfo *found = nullptr;
    if (text.isEmpty() || getaddrinfo(text.toUtf8().constData(), nullptr, &hints, &found) != 0)
        return false;
    std::memcpy(address, found->ai_addr, sizeof(*address));
    freeaddrinfo(found);
    return true;
}

QString format(const sockaddr_in6 &address) {
    char text[INET6_ADDRSTRLEN + IF_NAMESIZE + 1];
    if (getnameinfo(reinterpret_cast<const sockaddr *>(&address), sizeof(address), text, sizeof(text), nullptr, 0,
                    NI_NUMERICHOST) != 0)
        return {};
    return QString::fromUtf8(text);
}

} // namespace

QString canonicalAddress(const QString &text) {
    sockaddr_in6 address;
    return parse(text.trimmed(), &address) ? format(address) : QString();
}

QString addressText(const in6_addr &source, uint32_t interfaceIndex) {
    sockaddr_in6 address{};
    address.sin6_family = AF_INET6;
    address.sin6_addr = source;
    if (IN6_IS_ADDR_LINKLOCAL(&source))
        address.sin6_scope_id = interfaceIndex;
    return format(address);
}

int sendPing(const QString &text, const QByteArray &payload) {
    static uint16_t sequence = 0;
    sockaddr_in6 address;
    if (!parse(text, &address))
        return EADDRNOTAVAIL;
    // A ping socket needs no privileges, and the kernel fills in the id and
    // the checksum. Nobody waits for the reply, so it closes right away.
    const int fd = socket(AF_INET6, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, IPPROTO_ICMPV6);
    if (fd < 0)
        return errno;
    icmp6_hdr header{};
    header.icmp6_type = ICMP6_ECHO_REQUEST;
    header.icmp6_seq = htons(++sequence);
    const QByteArray packet = QByteArray(reinterpret_cast<const char *>(&header), sizeof(header)) + payload;
    ssize_t n;
    do {
        n = sendto(fd, packet.constData(), size_t(packet.size()), 0, reinterpret_cast<const sockaddr *>(&address),
                   sizeof(address));
    } while (n < 0 && errno == EINTR);
    const int error = n < 0 ? errno : 0;
    close(fd);
    return error;
}
