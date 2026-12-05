#pragma once

#include <QByteArray>
#include <QCache>
#include <QHash>
#include <QImage>
#include <QList>
#include <QMutex>
#include <QPair>
#include <QQuickAsyncImageProvider>
#include <QSet>
#include <QString>
#include <QThreadPool>
#include <atomic>
#include <memory>

class EpubBook;

// Async EPUB image provider for the reader lightbox:
//   image://bookimg/<token>/<percent-encoded-entry>
//   image://bookimg/<token>/__inline__/<seq>
// Inflates, sanitizes (SVG), and decodes EPUB and inline/data:image/ lightbox
// images off the GUI thread with a bounded 64 MiB decoder allocation cap,
// 4096x4096 / 16M pixel ceiling, and a 32 MiB decoded LRU cache evicted
// whenever a book closes.
class ReaderImageProvider : public QQuickAsyncImageProvider {
public:
    static constexpr qsizetype kMaxResourceBytes = 20 * 1024 * 1024;
    static constexpr qsizetype kMaxInlineSvgBytes = 4 * 1024 * 1024;
    static constexpr int kMaxDecodedDim = 4096;
    static constexpr qint64 kMaxDecodedPixels = 16LL * 1024 * 1024;
    static constexpr int kMaxInlineItemsPerToken = 8;

    ReaderImageProvider();
    ~ReaderImageProvider() override;

    static void add(const QString &token, const std::shared_ptr<EpubBook> &book);
    static void remove(const QString &token);
    static bool isRegistered();
    static QString imageUrl(const QString &token, const QString &entry);
    static QString addInline(const QString &token, const QByteArray &bytes, const QString &mime);

    QQuickImageResponse *requestImageResponse(const QString &id, const QSize &requestedSize) override;

    // Strips dangerous SVG constructs (<script>, <foreignObject>, external
    // <image>/<feImage>/href/CSS url(), event handlers, oversized root dims).
    static QByteArray sanitizeSvgBytes(const QByteArray &svgBytes);

    // Bounded off-thread-safe decode for raw image bytes (including SVG sanitization).
    static QImage decodeImageBytes(QByteArray bytes, const QString &mimeHint, const QSize &requestedSize = {});

    // Decodes an image resource from an open EPUB (safe to call off the GUI thread).
    static QImage decodeBookImage(const std::shared_ptr<EpubBook> &book, const QString &entry,
                                  const QSize &requestedSize = {});

private:
    friend class ClothboundTests;
    friend class BookImageResponse;

    struct InlineBlob {
        QByteArray bytes;
        QString mime;
    };

    static QString makeCacheKey(const QString &token, const QString &entry, const QSize &requestedSize);
    static std::shared_ptr<EpubBook> bookFor(const QString &token);
    static bool inlineBlobFor(const QString &token, const QString &entry, InlineBlob *out);
    static QImage cached(const QString &key);
    static void storeCached(const QString &token, const QString &key, const QImage &image);

    QThreadPool m_pool;

    static QMutex s_mutex;
    static std::atomic<int> s_registeredCount;
    static std::atomic<quint64> s_inlineSeq;
    static QHash<QString, std::shared_ptr<EpubBook>> s_books;
    static QCache<QString, QImage> s_cache;
    static QHash<QString, QSet<QString>> s_tokenKeys;
    static QHash<QString, InlineBlob> s_inlineBlobs;
    static QHash<QString, QList<QString>> s_tokenInlineKeys;
};
