#include "reader/readerimageprovider.h"

#include "formats/epubbook.h"
#include "formats/tsanhandoff.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QImageReader>
#include <QMetaObject>
#include <QRegularExpression>
#include <QRunnable>
#include <QThread>
#include <QUrl>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>
#include <algorithm>
#include <cmath>
#include <mutex>

QMutex ReaderImageProvider::s_mutex;
std::atomic<int> ReaderImageProvider::s_registeredCount{0};
std::atomic<quint64> ReaderImageProvider::s_inlineSeq{0};
QHash<QString, std::shared_ptr<EpubBook>> ReaderImageProvider::s_books;
// Bounded 32 MiB LRU cache for decoded lightbox images; evicted on book close.
QCache<QString, QImage> ReaderImageProvider::s_cache(32 * 1024 * 1024);
QHash<QString, QSet<QString>> ReaderImageProvider::s_tokenKeys;
QHash<QString, ReaderImageProvider::InlineBlob> ReaderImageProvider::s_inlineBlobs;
QHash<QString, QList<QString>> ReaderImageProvider::s_tokenInlineKeys;

namespace {

void ensureAllocationLimit() {
    static std::once_flag once;
    std::call_once(once, [] { QImageReader::setAllocationLimit(64); });
}

bool isSafeRasterDataUri(const QString &raw) {
    const QString trimmed = raw.trimmed();
    static const QRegularExpression re(
        QStringLiteral(R"(^data:image/(?:png|jpe?g|webp|gif|bmp|avif)(?:;[a-z0-9_+.-]+(?:=[a-z0-9_+.-]+)?)*;base64,)"),
        QRegularExpression::CaseInsensitiveOption);
    return re.match(trimmed).hasMatch();
}

QString stripCssComments(const QString &css) {
    QString out;
    out.reserve(css.size());
    qsizetype i = 0;
    while (i < css.size()) {
        if (i + 1 < css.size() && css[i] == QLatin1Char('/') && css[i + 1] == QLatin1Char('*')) {
            const qsizetype end = css.indexOf(QLatin1String("*/"), i + 2);
            if (end < 0)
                break;
            i = end + 2;
        } else {
            out.append(css[i++]);
        }
    }
    return out;
}

bool hasSafeCssReferences(const QString &css) {
    const QString cleaned = stripCssComments(css);
    const QString lower = cleaned.toLower();
    if (lower.contains(QLatin1String("@import")) || lower.contains(QLatin1String("expression(")) ||
        lower.contains(QLatin1String("javascript:")) || lower.contains(QLatin1String("vbscript:")) ||
        lower.contains(QLatin1String("-moz-binding")) || lower.contains(QLatin1String("behavior:")) ||
        lower.contains(QLatin1String("http:")) || lower.contains(QLatin1String("https:")) ||
        lower.contains(QLatin1String("file:")) || lower.contains(QLatin1String("ftp:")) ||
        lower.contains(QLatin1String("//")) || lower.contains(QLatin1String("image-set(")) ||
        lower.contains(QLatin1String("cross-fade("))) {
        return false;
    }
    // Any url(...) inside SVG CSS may only reference a local fragment (#id).
    static const QRegularExpression urlRe(QStringLiteral(R"(url\s*\(\s*(['"]?)([^)'"]*)\1\s*\))"),
                                          QRegularExpression::CaseInsensitiveOption);
    auto it = urlRe.globalMatch(cleaned);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        const QString target = m.captured(2).trimmed();
        if (!target.startsWith(QLatin1Char('#')))
            return false;
    }
    return true;
}

bool parseSvgNumericLength(const QString &raw, double *out) {
    const QString s = raw.trimmed();
    if (s.isEmpty() || s.endsWith(QLatin1Char('%')))
        return false;
    static const QRegularExpression re(QStringLiteral(R"(^\s*([+-]?(?:\d+(?:\.\d*)?|\.\d+))(?:px|pt|pc|mm|cm|in)?\s*$)"),
                                       QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch m = re.match(s);
    if (!m.hasMatch())
        return false;
    bool ok = false;
    const double val = m.captured(1).toDouble(&ok);
    if (!ok || !std::isfinite(val) || val <= 0.0)
        return false;
    if (out)
        *out = val;
    return true;
}

bool looksLikeSvgPayload(const QByteArray &bytes) {
    const QByteArray head = bytes.left(512).trimmed().toLower();
    return head.startsWith("<svg") || (head.startsWith("<?xml") && head.contains("<svg"));
}

class CachedBookImageResponse : public QQuickImageResponse {
public:
    explicit CachedBookImageResponse(QImage image) : m_image(std::move(image)) {
        QMetaObject::invokeMethod(this, &QQuickImageResponse::finished, Qt::QueuedConnection);
    }

    QQuickTextureFactory *textureFactory() const override {
        return m_image.isNull() ? nullptr : QQuickTextureFactory::textureFactoryForImage(m_image);
    }

private:
    QImage m_image;
};

}  // namespace

class BookImageResponse : public QQuickImageResponse, public QRunnable {
public:
    BookImageResponse(std::shared_ptr<EpubBook> book, QString token, QString entry, QString cacheKey,
                      QSize requestedSize, bool isInline = false, QByteArray inlineBytes = {},
                      QString inlineMime = {})
        : m_book(std::move(book)),
          m_token(std::move(token)),
          m_entry(std::move(entry)),
          m_cacheKey(std::move(cacheKey)),
          m_requestedSize(requestedSize),
          m_isInline(isInline),
          m_inlineBytes(std::move(inlineBytes)),
          m_inlineMime(std::move(inlineMime)) {
        setAutoDelete(false);
    }

    QQuickTextureFactory *textureFactory() const override {
        return m_image.isNull() ? nullptr : QQuickTextureFactory::textureFactoryForImage(m_image);
    }

    void cancel() override { m_cancelled.store(true, std::memory_order_relaxed); }

    void run() override {
        Clothbound::acquirePoolRunnable(this);
        Q_ASSERT(!QCoreApplication::instance() || QThread::currentThread() != QCoreApplication::instance()->thread());
        if (m_cancelled.load(std::memory_order_relaxed) || (!m_isInline && !m_book)) {
            Clothbound::invokeQueued(this, &QQuickImageResponse::finished);
            return;
        }
        if (const QImage hit = ReaderImageProvider::cached(m_cacheKey); !hit.isNull()) {
            m_image = hit;
            Clothbound::invokeQueued(this, &QQuickImageResponse::finished);
            return;
        }
        QImage decoded = m_isInline
                             ? ReaderImageProvider::decodeImageBytes(std::move(m_inlineBytes), m_inlineMime,
                                                                     m_requestedSize)
                             : ReaderImageProvider::decodeBookImage(m_book, m_entry, m_requestedSize);
        if (!m_cancelled.load(std::memory_order_relaxed) && !decoded.isNull()) {
            ReaderImageProvider::storeCached(m_token, m_cacheKey, decoded);
            m_image = std::move(decoded);
        }
        Clothbound::invokeQueued(this, &QQuickImageResponse::finished);
    }

private:
    std::shared_ptr<EpubBook> m_book;
    QString m_token;
    QString m_entry;
    QString m_cacheKey;
    QSize m_requestedSize;
    bool m_isInline = false;
    QByteArray m_inlineBytes;
    QString m_inlineMime;
    std::atomic_bool m_cancelled{false};
    QImage m_image;
};

ReaderImageProvider::ReaderImageProvider() {
    ensureAllocationLimit();
    m_pool.setMaxThreadCount(2);
    s_registeredCount.fetch_add(1, std::memory_order_relaxed);
}

ReaderImageProvider::~ReaderImageProvider() {
    s_registeredCount.fetch_sub(1, std::memory_order_relaxed);
    m_pool.waitForDone();
}

void ReaderImageProvider::add(const QString &token, const std::shared_ptr<EpubBook> &book) {
    if (token.isEmpty() || !book)
        return;
    QMutexLocker lock(&s_mutex);
    s_books.insert(token, book);
}

void ReaderImageProvider::remove(const QString &token) {
    if (token.isEmpty())
        return;
    QMutexLocker lock(&s_mutex);
    s_books.remove(token);
    const QSet<QString> keys = s_tokenKeys.take(token);
    for (const QString &key : keys)
        s_cache.remove(key);
    const QList<QString> inlineKeys = s_tokenInlineKeys.take(token);
    for (const QString &ikey : inlineKeys)
        s_inlineBlobs.remove(ikey);
}

bool ReaderImageProvider::isRegistered() { return s_registeredCount.load(std::memory_order_relaxed) > 0; }

QString ReaderImageProvider::imageUrl(const QString &token, const QString &entry) {
    if (token.isEmpty() || entry.isEmpty())
        return {};
    return QStringLiteral("image://bookimg/%1/%2")
        .arg(token, QString::fromUtf8(QUrl::toPercentEncoding(entry, "/")));
}

QString ReaderImageProvider::addInline(const QString &token, const QByteArray &bytes, const QString &mime) {
    if (token.isEmpty() || bytes.isEmpty() || bytes.size() > kMaxResourceBytes)
        return {};
    if (!mime.startsWith(QLatin1String("image/"), Qt::CaseInsensitive))
        return {};
    const quint64 seq = s_inlineSeq.fetch_add(1, std::memory_order_relaxed) + 1;
    const QString entry = QStringLiteral("__inline__/%1").arg(seq);
    const QString blobKey = token + QLatin1Char('/') + entry;
    {
        QMutexLocker lock(&s_mutex);
        if (!s_books.contains(token))
            return {};
        s_inlineBlobs.insert(blobKey, InlineBlob{bytes, mime});
        auto &order = s_tokenInlineKeys[token];
        order.append(blobKey);
        while (order.size() > kMaxInlineItemsPerToken) {
            const QString evicted = order.takeFirst();
            s_inlineBlobs.remove(evicted);
        }
    }
    return imageUrl(token, entry);
}

QString ReaderImageProvider::makeCacheKey(const QString &token, const QString &entry, const QSize &requestedSize) {
    const int w = requestedSize.width() > 0 ? requestedSize.width() : 0;
    const int h = requestedSize.height() > 0 ? requestedSize.height() : 0;
    return QStringLiteral("%1/%2|%3x%4").arg(token, entry).arg(w).arg(h);
}

std::shared_ptr<EpubBook> ReaderImageProvider::bookFor(const QString &token) {
    QMutexLocker lock(&s_mutex);
    return s_books.value(token);
}

bool ReaderImageProvider::inlineBlobFor(const QString &token, const QString &entry, InlineBlob *out) {
    QMutexLocker lock(&s_mutex);
    const auto it = s_inlineBlobs.constFind(token + QLatin1Char('/') + entry);
    if (it == s_inlineBlobs.cend())
        return false;
    if (out)
        *out = *it;
    return true;
}

QImage ReaderImageProvider::cached(const QString &key) {
    QMutexLocker lock(&s_mutex);
    const QImage *img = s_cache.object(key);
    return img ? *img : QImage();
}

void ReaderImageProvider::storeCached(const QString &token, const QString &key, const QImage &image) {
    if (image.isNull())
        return;
    QMutexLocker lock(&s_mutex);
    if (!s_books.contains(token))
        return;
    const qsizetype bytes = image.sizeInBytes();
    if (bytes <= 0 || bytes > s_cache.maxCost())
        return;
    if (s_cache.insert(key, new QImage(image), int(bytes))) {
        auto &keys = s_tokenKeys[token];
        keys.insert(key);
        if (keys.size() > s_cache.count() + 32) {
            for (auto it = keys.begin(); it != keys.end();) {
                if (!s_cache.contains(*it))
                    it = keys.erase(it);
                else
                    ++it;
            }
        }
    }
}

QByteArray ReaderImageProvider::sanitizeSvgBytes(const QByteArray &svgBytes) {
    if (svgBytes.isEmpty() || svgBytes.size() > kMaxInlineSvgBytes)
        return {};

    static const QSet<QString> forbiddenTags = {
        QStringLiteral("script"),   QStringLiteral("foreignobject"), QStringLiteral("iframe"),
        QStringLiteral("object"),   QStringLiteral("embed"),         QStringLiteral("audio"),
        QStringLiteral("video"),    QStringLiteral("applet"),        QStringLiteral("meta"),
        QStringLiteral("link"),     QStringLiteral("base"),          QStringLiteral("handler"),
        QStringLiteral("listener"), QStringLiteral("set"),           QStringLiteral("animate"),
        QStringLiteral("animatetransform"), QStringLiteral("animatemotion"),
    };

    QXmlStreamReader reader(svgBytes);
    reader.setEntityExpansionLimit(1);

    QByteArray out;
    out.reserve(svgBytes.size());
    QXmlStreamWriter writer(&out);
    writer.setAutoFormatting(false);

    int depth = 0;
    int skipDepth = 0;
    int useCount = 0;
    bool inStyle = false;
    bool sawRootSvg = false;
    QString styleBuf;

    while (!reader.atEnd()) {
        const auto token = reader.readNext();
        switch (token) {
        case QXmlStreamReader::DTD:
        case QXmlStreamReader::EntityReference:
            return {};
        case QXmlStreamReader::StartElement: {
            ++depth;
            if (depth > 128)
                return {};
            if (skipDepth > 0) {
                ++skipDepth;
                break;
            }
            const QString tag = reader.name().toString().toLower();
            if (!sawRootSvg) {
                if (tag != QLatin1String("svg"))
                    return {};
                sawRootSvg = true;
            }
            if (forbiddenTags.contains(tag)) {
                skipDepth = 1;
                break;
            }
            const QXmlStreamAttributes attrs = reader.attributes();
            const auto hrefAttr = [&attrs]() -> QString {
                for (const QXmlStreamAttribute &a : attrs) {
                    const QString name = a.name().toString().toLower();
                    if (name == QLatin1String("href"))
                        return a.value().toString();
                }
                return {};
            };
            if (tag == QLatin1String("image") || tag == QLatin1String("feimage")) {
                const QString href = hrefAttr();
                if (href.isEmpty() || !isSafeRasterDataUri(href)) {
                    skipDepth = 1;
                    break;
                }
            }
            if (tag == QLatin1String("use")) {
                if (++useCount > 64)
                    return {};
                const QString href = hrefAttr().trimmed();
                if (!href.isEmpty() && !href.startsWith(QLatin1Char('#'))) {
                    skipDepth = 1;
                    break;
                }
            }
            if (tag == QLatin1String("style")) {
                inStyle = true;
                styleBuf.clear();
                break;
            }

            for (const QXmlStreamNamespaceDeclaration &ns : reader.namespaceDeclarations()) {
                if (ns.prefix().isEmpty())
                    writer.writeDefaultNamespace(ns.namespaceUri().toString());
                else
                    writer.writeNamespace(ns.namespaceUri().toString(), ns.prefix().toString());
            }

            if (reader.namespaceUri().isEmpty())
                writer.writeStartElement(reader.name().toString());
            else
                writer.writeStartElement(reader.namespaceUri().toString(), reader.name().toString());

            double rootW = 0.0, rootH = 0.0;
            bool hasRootW = false, hasRootH = false, hasViewBox = false;
            if (depth == 1 && tag == QLatin1String("svg")) {
                for (const QXmlStreamAttribute &a : attrs) {
                    const QString name = a.name().toString().toLower();
                    if (name == QLatin1String("width"))
                        hasRootW = parseSvgNumericLength(a.value().toString(), &rootW);
                    else if (name == QLatin1String("height"))
                        hasRootH = parseSvgNumericLength(a.value().toString(), &rootH);
                    else if (name == QLatin1String("viewbox"))
                        hasViewBox = !a.value().trimmed().isEmpty();
                }
            }
            constexpr double kMaxSvgRootDim = 2048.0;
            double clampedW = rootW, clampedH = rootH;
            bool needClamp = false;
            if (depth == 1 && tag == QLatin1String("svg")) {
                if ((hasRootW && rootW > kMaxSvgRootDim) || (hasRootH && rootH > kMaxSvgRootDim)) {
                    needClamp = true;
                    if (hasRootW && hasRootH) {
                        const double scale = kMaxSvgRootDim / std::max(rootW, rootH);
                        clampedW = std::max(1.0, std::round(rootW * scale));
                        clampedH = std::max(1.0, std::round(rootH * scale));
                    } else if (hasRootW) {
                        clampedW = kMaxSvgRootDim;
                    } else if (hasRootH) {
                        clampedH = kMaxSvgRootDim;
                    }
                }
            }

            for (const QXmlStreamAttribute &a : attrs) {
                const QString name = a.name().toString();
                const QString lowerName = name.toLower();
                const QString val = a.value().toString();
                if (lowerName.startsWith(QLatin1String("on")))
                    continue;
                if (lowerName == QLatin1String("href")) {
                    if (tag == QLatin1String("image") || tag == QLatin1String("feimage")) {
                        if (!isSafeRasterDataUri(val))
                            continue;
                    } else if (!val.trimmed().startsWith(QLatin1Char('#'))) {
                        continue;
                    }
                } else if (lowerName == QLatin1String("style")) {
                    if (!hasSafeCssReferences(val))
                        continue;
                } else if (!hasSafeCssReferences(val)) {
                    continue;
                }

                QString outVal = val;
                if (needClamp && lowerName == QLatin1String("width") && hasRootW)
                    outVal = QString::number(int(clampedW));
                else if (needClamp && lowerName == QLatin1String("height") && hasRootH)
                    outVal = QString::number(int(clampedH));

                if (a.namespaceUri().isEmpty())
                    writer.writeAttribute(name, outVal);
                else
                    writer.writeAttribute(a.namespaceUri().toString(), name, outVal);
            }
            if (needClamp && !hasViewBox && hasRootW && hasRootH) {
                if (rootW <= 100000.0 && rootH <= 100000.0)
                    writer.writeAttribute(QStringLiteral("viewBox"),
                                          QStringLiteral("0 0 %1 %2").arg(rootW, 0, 'f', 2).arg(rootH, 0, 'f', 2));
                else
                    writer.writeAttribute(QStringLiteral("viewBox"),
                                          QStringLiteral("0 0 %1 %2").arg(int(clampedW)).arg(int(clampedH)));
            }
            break;
        }
        case QXmlStreamReader::EndElement:
            --depth;
            if (skipDepth > 0) {
                --skipDepth;
                break;
            }
            if (inStyle) {
                if (hasSafeCssReferences(styleBuf)) {
                    writer.writeStartElement(QStringLiteral("style"));
                    writer.writeCharacters(styleBuf);
                    writer.writeEndElement();
                }
                inStyle = false;
                styleBuf.clear();
                break;
            }
            writer.writeEndElement();
            break;
        case QXmlStreamReader::Characters:
            if (skipDepth > 0)
                break;
            if (inStyle)
                styleBuf.append(reader.text());
            else if (sawRootSvg)
                writer.writeCharacters(reader.text().toString());
            break;
        default:
            break;
        }
    }
    if (reader.hasError() || !sawRootSvg)
        return {};
    return out;
}

QImage ReaderImageProvider::decodeImageBytes(QByteArray bytes, const QString &mimeHint, const QSize &requestedSize) {
    ensureAllocationLimit();
    if (bytes.isEmpty() || bytes.size() > kMaxResourceBytes)
        return {};
    if (!mimeHint.isEmpty() && !mimeHint.startsWith(QLatin1String("image/"), Qt::CaseInsensitive))
        return {};

    bool isSvg = (mimeHint.compare(QLatin1String("image/svg+xml"), Qt::CaseInsensitive) == 0) ||
                 looksLikeSvgPayload(bytes);
    if (isSvg) {
        bytes = sanitizeSvgBytes(bytes);
        if (bytes.isEmpty())
            return {};
    }

    QBuffer buf(&bytes);
    if (!buf.open(QIODevice::ReadOnly))
        return {};
    QImageReader reader(&buf);
    const QByteArray detectedFmt = reader.format().toLower();
    if (detectedFmt == "svgz")
        return {};
    if (!isSvg && detectedFmt == "svg") {
        // Defend against MIME-spoofed SVG payloads claiming raster MIME types.
        buf.close();
        bytes = sanitizeSvgBytes(bytes);
        if (bytes.isEmpty() || !buf.open(QIODevice::ReadOnly))
            return {};
        isSvg = true;
        reader.setDevice(&buf);
    }

    reader.setAutoTransform(true);
    const QSize nativeSize = reader.size();

    if (nativeSize.isValid() && !nativeSize.isEmpty()) {
        QSize target = nativeSize;
        if (isSvg) {
            const int desiredMax =
                (requestedSize.width() > 0 || requestedSize.height() > 0)
                    ? qBound(512, qMax(requestedSize.width(), requestedSize.height()), 2048)
                    : 2048;
            if (target.width() < desiredMax && target.height() < desiredMax)
                target = target.scaled(desiredMax, desiredMax, Qt::KeepAspectRatio);
        }
        int maxW = kMaxDecodedDim;
        int maxH = kMaxDecodedDim;
        if (requestedSize.width() > 0)
            maxW = qMin(maxW, qMax(2048, requestedSize.width()));
        if (requestedSize.height() > 0)
            maxH = qMin(maxH, qMax(2048, requestedSize.height()));
        if (target.width() > maxW || target.height() > maxH)
            target = target.scaled(maxW, maxH, Qt::KeepAspectRatio);
        if (qint64(target.width()) * qint64(target.height()) > kMaxDecodedPixels) {
            const double scale =
                std::sqrt(double(kMaxDecodedPixels) / (double(target.width()) * double(target.height())));
            target = QSize(qMax(1, int(std::floor(target.width() * scale))),
                           qMax(1, int(std::floor(target.height() * scale))));
        }
        if (target != nativeSize && target.isValid() && !target.isEmpty())
            reader.setScaledSize(target);
    } else if (isSvg) {
        const int desiredMax =
            (requestedSize.width() > 0 || requestedSize.height() > 0)
                ? qBound(512, qMax(requestedSize.width(), requestedSize.height()), 2048)
                : 2048;
        reader.setScaledSize(QSize(desiredMax, desiredMax));
    }

    QImage img = reader.read();
    if (img.isNull())
        return {};

    // Post-decode size guard (protects against missing/lying header dimensions).
    if (img.width() > kMaxDecodedDim || img.height() > kMaxDecodedDim ||
        qint64(img.width()) * qint64(img.height()) > kMaxDecodedPixels) {
        QSize capped = img.size().scaled(kMaxDecodedDim, kMaxDecodedDim, Qt::KeepAspectRatio);
        if (qint64(capped.width()) * qint64(capped.height()) > kMaxDecodedPixels) {
            const double scale =
                std::sqrt(double(kMaxDecodedPixels) / (double(capped.width()) * double(capped.height())));
            capped = QSize(qMax(1, int(std::floor(capped.width() * scale))),
                           qMax(1, int(std::floor(capped.height() * scale))));
        }
        img = img.scaled(capped, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    return img;
}

QImage ReaderImageProvider::decodeBookImage(const std::shared_ptr<EpubBook> &book, const QString &entry,
                                            const QSize &requestedSize) {
    if (!book || entry.isEmpty())
        return {};
    QString resolvedEntry = entry;
    QString mime, err;
    QByteArray bytes = book->resource(resolvedEntry, &mime, &err);
    if (bytes.isEmpty() && !err.isEmpty()) {
        const QString normalized = EpubBook::resolve(QString(), resolvedEntry);
        if (!normalized.isEmpty() && normalized != resolvedEntry) {
            err.clear();
            bytes = book->resource(normalized, &mime, &err);
            if (!bytes.isEmpty())
                resolvedEntry = normalized;
        }
    }
    if (bytes.isEmpty() || bytes.size() > kMaxResourceBytes)
        return {};
    if (mime.isEmpty())
        mime = EpubBook::mediaTypeForPath(resolvedEntry);
    if (!mime.startsWith(QLatin1String("image/"), Qt::CaseInsensitive))
        return {};
    return decodeImageBytes(std::move(bytes), mime, requestedSize);
}

QQuickImageResponse *ReaderImageProvider::requestImageResponse(const QString &id, const QSize &requestedSize) {
    const QString pathPart = id.section(QLatin1Char('?'), 0, 0);
    const qsizetype slash = pathPart.indexOf(QLatin1Char('/'));
    if (slash <= 0 || slash + 1 >= pathPart.size())
        return new CachedBookImageResponse(QImage());

    const QString token = pathPart.left(slash);
    const QString entry = QUrl::fromPercentEncoding(pathPart.mid(slash + 1).toUtf8());
    if (token.isEmpty() || entry.isEmpty())
        return new CachedBookImageResponse(QImage());

    const QString cacheKey = makeCacheKey(token, entry, requestedSize);
    if (const QImage hit = cached(cacheKey); !hit.isNull())
        return new CachedBookImageResponse(hit);

    if (entry.startsWith(QLatin1String("__inline__/"))) {
        InlineBlob blob;
        if (!inlineBlobFor(token, entry, &blob))
            return new CachedBookImageResponse(QImage());
        auto *response = new BookImageResponse(nullptr, token, entry, cacheKey, requestedSize, true,
                                               std::move(blob.bytes), std::move(blob.mime));
        Clothbound::startPoolRunnable(&m_pool, response, 1);
        return response;
    }

    const std::shared_ptr<EpubBook> book = bookFor(token);
    if (!book)
        return new CachedBookImageResponse(QImage());

    auto *response = new BookImageResponse(book, token, entry, cacheKey, requestedSize);
    Clothbound::startPoolRunnable(&m_pool, response, 1);
    return response;
}
