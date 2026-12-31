#include "pingpacket.h"

#include <algorithm>
#include <cstring>
#include <netinet/icmp6.h>
#include <netinet/ip6.h>

bool printableAscii(const char *text, size_t length) {
    return length > 0 && std::all_of(text, text + length, [](char c) { return c >= 0x20 && c <= 0x7e; });
}

bool parsePing(const uint8_t *p, size_t length, PingRecord *record, const char **payload) {
    if (length < sizeof(ip6_hdr) || p[0] >> 4 != 6)
        return false;
    const size_t stated = size_t(p[4]) << 8 | p[5];
    uint8_t next = p[6];
    *record = {};
    std::memcpy(&record->source, p + 8, sizeof(record->source));
    p += sizeof(ip6_hdr);
    length -= sizeof(ip6_hdr);
    // Short Ethernet frames carry padding, so the packet's own length counts.
    if (stated > length)
        return false;
    length = stated;

    // Extension headers are skipped. Fragmented packets are ignored.
    while (next == IPPROTO_HOPOPTS || next == IPPROTO_ROUTING || next == IPPROTO_DSTOPTS) {
        if (length < 8)
            return false;
        const size_t header = (size_t(p[1]) + 1) * 8;
        if (header > length)
            return false;
        next = p[0];
        p += header;
        length -= header;
    }

    if (next != IPPROTO_ICMPV6 || length < sizeof(icmp6_hdr) || p[0] != ICMP6_ECHO_REQUEST || p[1] != 0)
        return false;
    p += sizeof(icmp6_hdr);
    length -= sizeof(icmp6_hdr);

    *payload = reinterpret_cast<const char *>(p);
    record->size = uint32_t(length);
    if (printableAscii(*payload, length))
        record->textLength = std::min(uint32_t(length), PingTextMax);
    return true;
}
