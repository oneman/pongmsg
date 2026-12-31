#pragma once

#include <cstddef>
#include <cstdint>
#include <netinet/in.h>

// Shared with the capture helper, so there is no Qt in here.

constexpr uint32_t PingTextMax = 4096;
// The helper's first record has this size, to say that it is listening.
constexpr uint32_t PingHello = UINT32_MAX;
constexpr int CaptureNoPermission = 2;

// What the capture helper writes for each ping, followed by textLength bytes.
struct PingRecord {
    in6_addr source;
    uint32_t interfaceIndex;
    uint32_t size;       // of the whole payload
    uint32_t textLength; // 0 unless the whole payload is printable ASCII
};

bool printableAscii(const char *text, size_t length);

// Reads a packet that starts at its IPv6 header. False unless it is an ICMPv6
// echo request.
bool parsePing(const uint8_t *packet, size_t length, PingRecord *record, const char **payload);
