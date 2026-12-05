#include "online/urlguard.h"

#include <QByteArray>
#include <QHostAddress>
#include <QString>
#include <QUrl>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace {

constexpr size_t kMaxInputBytes = 16 * 1024;

void exerciseHost(const QString &host) {
    (void)UrlGuard::isImdsHost(host);
    (void)UrlGuard::isLoopbackHost(host);
    const QHostAddress addr = UrlGuard::parseHostLiteral(host);
    if (!addr.isNull()) {
        (void)UrlGuard::isPrivateHostAddress(addr);
        (void)UrlGuard::isImdsAddress(addr);
    }
}

void exerciseUrl(const QUrl &url) {
    QString reason;
    (void)UrlGuard::isAllowedUrl(url, false, &reason);
    (void)UrlGuard::isAllowedUrl(url, true, &reason);
    (void)UrlGuard::isLoopbackUrl(url);
    (void)UrlGuard::isLocalNetworkUrl(url);

    const QString encodedHost = url.host(QUrl::FullyEncoded);
    if (!encodedHost.isEmpty())
        exerciseHost(encodedHost);
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (!data || size > kMaxInputBytes)
        return 0;

    const QByteArray raw(reinterpret_cast<const char *>(data), qsizetype(size));
    const QString utf8 = QString::fromUtf8(raw);

    // 1. Direct host literal parsing on raw UTF-8, percent-decoded, and Latin-1 slices.
    exerciseHost(utf8);
    exerciseHost(QUrl::fromPercentEncoding(raw));
    if (size <= 512)
        exerciseHost(QString::fromLatin1(raw));

    // 2. Direct binary IPv4 / IPv6 QHostAddress classification (covers all special prefixes).
    if (size >= 4) {
        const quint32 v4 = (quint32(data[0]) << 24) | (quint32(data[1]) << 16) |
                           (quint32(data[2]) << 8) | quint32(data[3]);
        const QHostAddress addr4(v4);
        (void)UrlGuard::isPrivateHostAddress(addr4);
        (void)UrlGuard::isImdsAddress(addr4);
    }
    if (size >= 16) {
        Q_IPV6ADDR v6{};
        std::memcpy(v6.c, data, 16);
        const QHostAddress addr6(v6);
        (void)UrlGuard::isPrivateHostAddress(addr6);
        (void)UrlGuard::isImdsAddress(addr6);
    }

    // 3. Full URL guard evaluation across tolerant, strict, raw-encoded, and host-prefixed URLs.
    exerciseUrl(QUrl(utf8, QUrl::TolerantMode));
    exerciseUrl(QUrl(utf8, QUrl::StrictMode));
    exerciseUrl(QUrl::fromEncoded(raw, QUrl::TolerantMode));
    if (size <= 2048) {
        exerciseUrl(QUrl(QStringLiteral("https://") + utf8, QUrl::TolerantMode));
        exerciseUrl(QUrl(QStringLiteral("http://") + utf8, QUrl::TolerantMode));
    }

    return 0;
}
