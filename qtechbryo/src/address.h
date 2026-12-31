#pragma once

#include <QByteArray>
#include <QString>
#include <netinet/in.h>

// The one spelling of an IPv6 address the app uses for chats, file names and
// exports, or an empty string if the text isn't one. Link-local addresses keep
// their interface, as in fe80::1%wlan0.
QString canonicalAddress(const QString &text);
QString addressText(const in6_addr &address, uint32_t interfaceIndex);

// Sends one echo request. Returns 0 or an errno.
int sendPing(const QString &address, const QByteArray &payload);
