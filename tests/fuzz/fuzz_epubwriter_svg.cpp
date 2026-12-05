#include "online/epubwriter.h"

#include <QByteArray>
#include <QString>
#include <cstddef>
#include <cstdint>

namespace {
constexpr size_t kMaxInputBytes = 256 * 1024;
}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (!data || size > kMaxInputBytes)
        return 0;

    const QByteArray raw(reinterpret_cast<const char *>(data), qsizetype(size));

    // 1. Direct SVG sanitizer check on arbitrary XML/SVG/CDATA/CSS bytes.
    (void)EpubWriter::isSafeSvg(raw);

    // 2. Wrap arbitrary fragment inside an <svg> root so attribute/style/CDATA/use-cycle
    //    paths execute even on non-root fragments.
    if (size <= 32 * 1024) {
        QByteArray wrapped;
        wrapped.reserve(raw.size() + 64);
        wrapped.append("<svg xmlns=\"http://www.w3.org/2000/svg\">");
        wrapped.append(raw);
        wrapped.append("</svg>");
        (void)EpubWriter::isSafeSvg(wrapped);
    }

    // 3. XML escaping on UTF-8 decoded text.
    const QString utf8 = QString::fromUtf8(raw);
    (void)EpubWriter::xmlEscape(utf8);

    // 4. XML escaping on raw UTF-16 code units to exercise unpaired high/low surrogates,
    //    U+FFFE/U+FFFF noncharacters, and illegal XML 1.0 control characters directly.
    if (size >= 2 && size <= 32 * 1024) {
        const qsizetype u16Len = qsizetype(size / 2);
        QString rawUtf16(u16Len, Qt::Uninitialized);
        for (qsizetype i = 0; i < u16Len; ++i) {
            const quint16 unit = quint16(data[size_t(i) * 2]) | (quint16(data[size_t(i) * 2 + 1]) << 8);
            rawUtf16[i] = QChar(unit);
        }
        (void)EpubWriter::xmlEscape(rawUtf16);
    }

    // 5. Generated cover SVG round-trip through isSafeSvg().
    if (size > 0 && size <= 4096) {
        const qsizetype third = utf8.size() / 3;
        const QByteArray cover = EpubWriter::buildCoverSvg(
            utf8.left(third), utf8.mid(third, third), utf8.mid(third * 2));
        (void)EpubWriter::isSafeSvg(cover);
    }

    return 0;
}
