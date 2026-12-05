#include "formats/coverprovider.h"

#include "formats/bookinfo.h"
#include "formats/pdfpages.h"
#include "formats/tsanhandoff.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QImageIOHandler>
#include <QImageReader>
#include <QImageWriter>
#include <QMetaObject>
#include <QPainter>
#include <QPainterPath>
#include <QRunnable>
#include <QSaveFile>
#include <QStandardPaths>
#include <QThreadPool>
#include <QUrl>
#include <QUrlQuery>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#ifdef Q_OS_UNIX
#include <fcntl.h>
#include <sys/stat.h>
#endif

QMutex CoverProvider::s_mutex;
// Cap at 24 MiB of pre-rounded cover thumbnails (~80-150 covers depending on DPR).
QCache<QString, QImage> CoverProvider::s_cache(24 * 1024 * 1024);

namespace {

constexpr int kMaxCoverDimension = 16384;
constexpr qint64 kMaxCoverPixels = 40ll * 1024 * 1024;
constexpr int kMaxOutputDimension = 2048;
constexpr int kRegeneratedCoverHeight = 900;
constexpr qint64 kLruTouchIntervalSecs = 60;

QString expectedCoverFilenameForBook(const QString &bookPath) {
    return QString::fromLatin1(QCryptographicHash::hash(bookPath.toUtf8(), QCryptographicHash::Sha1).toHex().left(20)) +
           QStringLiteral(".jpg");
}

bool touchCoverMtimeIfStale(const QString &filePath, qint64 existingMtimeSecs, qint64 *updatedMtimeSecs) {
    const qint64 nowSecs = QDateTime::currentSecsSinceEpoch();
    if (nowSecs - existingMtimeSecs <= kLruTouchIntervalSecs)
        return false;
    bool touched = false;
#ifdef Q_OS_UNIX
    touched = (::utimensat(AT_FDCWD, QFile::encodeName(filePath).constData(), nullptr, AT_SYMLINK_NOFOLLOW) == 0);
#else
    QFile f(filePath);
    if (f.open(QIODevice::ReadWrite | QIODevice::ExistingOnly)) {
        touched = f.setFileTime(QDateTime::currentDateTimeUtc(), QFileDevice::FileModificationTime);
        f.close();
    }
#endif
    if (touched && updatedMtimeSecs)
        *updatedMtimeSecs = QFileInfo(filePath).lastModified().toSecsSinceEpoch();
    return touched;
}

bool regenerateCoverIfAllowed(const QString &coverFilePath, const QString &bookPath, const std::atomic_bool &cancelled) {
    if (coverFilePath.isEmpty() || bookPath.isEmpty() || cancelled.load(std::memory_order_relaxed))
        return false;
    const QFileInfo bookFi(bookPath);
    if (!bookFi.exists() || !bookFi.isFile() || !BookFiles::isBook(bookPath))
        return false;
    const QFileInfo coverFi(coverFilePath);
    const QString fileName = coverFi.fileName();
    const QString canonBook = bookFi.canonicalFilePath();
    const bool nameMatches = (fileName == expectedCoverFilenameForBook(bookPath)) ||
                             (!canonBook.isEmpty() && fileName == expectedCoverFilenameForBook(canonBook));
    if (!nameMatches)
        return false;
    const BookInfo info = BookFiles::read(bookPath, kRegeneratedCoverHeight);
    if (cancelled.load(std::memory_order_relaxed) || info.cover.isNull())
        return false;
    if (!QDir().mkpath(coverFi.absolutePath()))
        return false;
    QSaveFile out(coverFilePath);
    if (!out.open(QIODevice::WriteOnly))
        return false;
    QImageWriter writer(&out, "jpeg");
    writer.setQuality(88);
    return writer.write(info.cover) && out.commit();
}

QPainterPath asymmetricCoverPath(qreal w, qreal h, qreal spineR, qreal edgeR) {
    const qreal sr = std::clamp<qreal>(spineR, 0.0, std::min(w, h) * 0.5);
    const qreal er = std::clamp<qreal>(edgeR, 0.0, std::min(w, h) * 0.5);
    QPainterPath path;
    if (sr <= 0.01 && er <= 0.01) {
        path.addRect(0, 0, w, h);
        return path;
    }
    path.moveTo(sr, 0);
    path.lineTo(w - er, 0);
    if (er > 0.01)
        path.arcTo(w - 2 * er, 0, 2 * er, 2 * er, 90, -90);
    path.lineTo(w, h - er);
    if (er > 0.01)
        path.arcTo(w - 2 * er, h - 2 * er, 2 * er, 2 * er, 0, -90);
    path.lineTo(sr, h);
    if (sr > 0.01)
        path.arcTo(0, h - 2 * sr, 2 * sr, 2 * sr, 270, -90);
    path.lineTo(0, sr);
    if (sr > 0.01)
        path.arcTo(0, 0, 2 * sr, 2 * sr, 180, -90);
    path.closeSubpath();
    return path;
}

class CachedCoverResponse : public QQuickImageResponse {
public:
    explicit CachedCoverResponse(QImage image) : m_image(std::move(image)) {
        QMetaObject::invokeMethod(this, &QQuickImageResponse::finished, Qt::QueuedConnection);
    }

    QQuickTextureFactory *textureFactory() const override {
        return m_image.isNull() ? nullptr : QQuickTextureFactory::textureFactoryForImage(m_image);
    }

private:
    QImage m_image;
};

QColor parseHexColorParam(QString raw) {
    raw = raw.trimmed();
    if (raw.isEmpty())
        return {};
    if ((raw.size() == 3 || raw.size() == 6 || raw.size() == 8) && !raw.startsWith(QLatin1Char('#'))) {
        bool hexOnly = true;
        for (const QChar c : raw) {
            if (!c.isDigit() && !(c >= QLatin1Char('a') && c <= QLatin1Char('f')) &&
                !(c >= QLatin1Char('A') && c <= QLatin1Char('F'))) {
                hexOnly = false;
                break;
            }
        }
        if (hexOnly)
            raw.prepend(QLatin1Char('#'));
    }
    const QColor c(raw);
    return c.isValid() ? c : QColor();
}

}  // namespace

class CoverResponse : public QQuickImageResponse, public QRunnable {
public:
    CoverResponse(QString filePath, QString bookPath, QSize requestedSize, qreal radiusPx, qreal spineRadiusPx,
                  qreal boxWidthPx, bool pdfRecolor, QColor bg, QColor fg)
        : m_filePath(std::move(filePath)),
          m_bookPath(std::move(bookPath)),
          m_requestedSize(requestedSize),
          m_radiusPx(radiusPx),
          m_spineRadiusPx(spineRadiusPx),
          m_boxWidthPx(boxWidthPx),
          m_pdfRecolor(pdfRecolor),
          m_bg(bg),
          m_fg(fg) {
        setAutoDelete(false);
    }

    QQuickTextureFactory *textureFactory() const override {
        return m_image.isNull() ? nullptr : QQuickTextureFactory::textureFactoryForImage(m_image);
    }

    void cancel() override { m_cancelled.store(true, std::memory_order_relaxed); }

    void run() override {
        auto finishAsync = [this] {
            QMetaObject::invokeMethod(this, &QQuickImageResponse::finished, Qt::QueuedConnection);
        };
        Clothbound::acquirePoolRunnable(this);
        if (m_cancelled.load(std::memory_order_relaxed)) {
            finishAsync();
            return;
        }
        CoverProvider::maybeScheduleCacheGc();

        QFileInfo fi(m_filePath);
        if (!fi.exists() && !m_bookPath.isEmpty()) {
            if (regenerateCoverIfAllowed(m_filePath, m_bookPath, m_cancelled))
                fi.refresh();
        }
        if (m_cancelled.load(std::memory_order_relaxed) || !fi.exists() || !fi.isFile()) {
            finishAsync();
            return;
        }

        auto makeKey = [&](qint64 mtimeSecs) {
            const bool activeRecolor = m_pdfRecolor && m_bg.isValid() && m_fg.isValid();
            return QStringLiteral("%1|%2|%3x%4|r=%5|sr=%6|bw=%7|pdf=%8|bg=%9|fg=%10")
                .arg(m_filePath)
                .arg(mtimeSecs)
                .arg(m_requestedSize.width())
                .arg(m_requestedSize.height())
                .arg(qRound(m_radiusPx))
                .arg(qRound(m_spineRadiusPx))
                .arg(qRound(m_boxWidthPx))
                .arg(activeRecolor ? 1 : 0)
                .arg(activeRecolor ? m_bg.name(QColor::HexRgb) : QString())
                .arg(activeRecolor ? m_fg.name(QColor::HexRgb) : QString());
        };

        qint64 mtimeSecs = fi.lastModified().toSecsSinceEpoch();
        const QString initialKey = makeKey(mtimeSecs);
        if (const QImage hit = CoverProvider::cached(initialKey); !hit.isNull()) {
            qint64 newMtimeSecs = mtimeSecs;
            if (touchCoverMtimeIfStale(m_filePath, mtimeSecs, &newMtimeSecs) && newMtimeSecs != mtimeSecs)
                CoverProvider::storeCached(makeKey(newMtimeSecs), hit);
            m_image = hit;
            finishAsync();
            return;
        }
        if (touchCoverMtimeIfStale(m_filePath, mtimeSecs, &mtimeSecs)) {
            if (const QImage hit = CoverProvider::cached(makeKey(mtimeSecs)); !hit.isNull()) {
                m_image = hit;
                finishAsync();
                return;
            }
        }
        QImage out = CoverProvider::renderCoverImage(m_filePath, m_requestedSize, m_radiusPx, m_spineRadiusPx,
                                                     m_boxWidthPx, m_pdfRecolor, m_bg, m_fg);
        if (!m_cancelled.load(std::memory_order_relaxed) && !out.isNull()) {
            CoverProvider::storeCached(makeKey(mtimeSecs), out);
            m_image = std::move(out);
        }
        finishAsync();
    }

private:
    QString m_filePath;
    QString m_bookPath;
    QSize m_requestedSize;
    qreal m_radiusPx;
    qreal m_spineRadiusPx;
    qreal m_boxWidthPx;
    bool m_pdfRecolor = false;
    QColor m_bg;
    QColor m_fg;
    std::atomic_bool m_cancelled{false};
    QImage m_image;
};

CoverProvider::CoverProvider() = default;
CoverProvider::~CoverProvider() = default;

QImage CoverProvider::cached(const QString &key) {
    QMutexLocker lock(&s_mutex);
    const QImage *img = s_cache.object(key);
    return img ? *img : QImage();
}

void CoverProvider::storeCached(const QString &key, const QImage &image) {
    if (image.isNull())
        return;
    QMutexLocker lock(&s_mutex);
    const qsizetype bytes = image.sizeInBytes();
    if (bytes <= 0 || bytes > s_cache.maxCost())
        return;
    s_cache.insert(key, new QImage(image), int(bytes));
}

bool CoverProvider::isBrightPaperCover(const QImage &image) {
    if (image.isNull() || image.width() <= 0 || image.height() <= 0)
        return false;
    QImage img = image;
    const QImage::Format fmt = img.format();
    if (fmt != QImage::Format_RGB32 && fmt != QImage::Format_ARGB32 && fmt != QImage::Format_ARGB32_Premultiplied)
        img = img.convertToFormat(QImage::Format_ARGB32);

    const bool checkAlpha = (img.format() != QImage::Format_RGB32);
    const bool premul = (img.format() == QImage::Format_ARGB32_Premultiplied);
    const int w = img.width();
    const int h = img.height();
    const int stepX = qMax(1, w / 32);
    const int stepY = qMax(1, h / 32);

    int total = 0;
    int bright = 0;
    for (int y = stepY / 2; y < h; y += stepY) {
        const auto *line = reinterpret_cast<const QRgb *>(img.constScanLine(y));
        for (int x = stepX / 2; x < w; x += stepX) {
            const QRgb px = line[x];
            int r = int((px >> 16) & 0xFFu);
            int g = int((px >> 8) & 0xFFu);
            int b = int(px & 0xFFu);
            if (checkAlpha) {
                const int a = int((px >> 24) & 0xFFu);
                if (a == 0) {
                    r = g = b = 255;
                } else if (a < 255) {
                    const int inv = 255 - a;
                    if (premul) {
                        r = std::min(255, r + inv);
                        g = std::min(255, g + inv);
                        b = std::min(255, b + inv);
                    } else {
                        r = (r * a + 255 * inv + 127) / 255;
                        g = (g * a + 255 * inv + 127) / 255;
                        b = (b * a + 255 * inv + 127) / 255;
                    }
                }
            }
            const int luma = (r * 19595 + g * 38470 + b * 7471 + 32768) >> 16;
            if (luma > 215)
                ++bright;
            ++total;
        }
    }
    return total > 0 && bright * 100 > total * 65;
}

QImage CoverProvider::renderCoverImage(const QString &filePath, const QSize &requestedSize, qreal radiusPx,
                                       qreal spineRadiusPx, qreal boxWidthPx, bool pdfRecolor, const QColor &bg,
                                       const QColor &fg) {
    if (filePath.isEmpty())
        return {};
    static std::once_flag limitOnce;
    std::call_once(limitOnce, [] { QImageReader::setAllocationLimit(64); });

    QImageReader reader(filePath);
    reader.setAutoTransform(true);

    const bool hasRequested = requestedSize.width() > 0 || requestedSize.height() > 0;
    const int maxW = hasRequested ? (requestedSize.width() > 0 ? qMin(requestedSize.width(), kMaxOutputDimension) : 640)
                                  : kMaxOutputDimension;
    const int maxH = hasRequested ? (requestedSize.height() > 0 ? qMin(requestedSize.height(), kMaxOutputDimension) : 640)
                                  : kMaxOutputDimension;

    const QSize nativeSize = reader.size();
    if (nativeSize.isValid()) {
        if (nativeSize.width() <= 0 || nativeSize.height() <= 0)
            return {};
        const bool transposed = (int(reader.transformation()) & int(QImageIOHandler::TransformationRotate90)) != 0;
        const QSize preTransformBounds = transposed ? QSize(maxH, maxW) : QSize(maxW, maxH);
        const qint64 pixels = qint64(nativeSize.width()) * qint64(nativeSize.height());
        const bool oversized = nativeSize.width() > kMaxCoverDimension || nativeSize.height() > kMaxCoverDimension ||
                               pixels > kMaxCoverPixels;
        const bool needsScale = oversized || nativeSize.width() > preTransformBounds.width() ||
                                nativeSize.height() > preTransformBounds.height();
        if (needsScale) {
            if (reader.supportsOption(QImageIOHandler::ScaledSize)) {
                QSize scaled = nativeSize.scaled(preTransformBounds, Qt::KeepAspectRatio);
                scaled.setWidth(qMax(1, scaled.width()));
                scaled.setHeight(qMax(1, scaled.height()));
                reader.setScaledSize(scaled);
            } else if (oversized) {
                return {};
            }
        }
    }
    QImage decoded = reader.read();
    if (decoded.isNull())
        return {};
    if (decoded.width() <= 0 || decoded.height() <= 0 || decoded.width() > kMaxCoverDimension ||
        decoded.height() > kMaxCoverDimension || qint64(decoded.width()) * qint64(decoded.height()) > kMaxCoverPixels) {
        return {};
    }
    if (decoded.width() > maxW || decoded.height() > maxH)
        decoded = decoded.scaled(maxW, maxH, Qt::KeepAspectRatio, Qt::SmoothTransformation);

    if (pdfRecolor && bg.isValid() && fg.isValid() && isBrightPaperCover(decoded))
        PdfPages::recolor(decoded, bg, fg);

    const int w = decoded.width();
    const int h = decoded.height();
    const qreal scale = (boxWidthPx > 1.0) ? (qreal(w) / boxWidthPx) : 1.0;
    const qreal scaledR = radiusPx > 0.0 ? radiusPx * scale : 0.0;
    const qreal scaledSr = spineRadiusPx > 0.0 ? spineRadiusPx * scale : 0.0;

    QImage out(w, h, scaledR > 0.01 || scaledSr > 0.01 ? QImage::Format_ARGB32_Premultiplied : QImage::Format_RGB32);
    if (out.hasAlphaChannel())
        out.fill(Qt::transparent);

    QPainter painter(&out);
    painter.setRenderHint(QPainter::Antialiasing, scaledR > 0.01 || scaledSr > 0.01);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    if (scaledR > 0.01 || scaledSr > 0.01)
        painter.setClipPath(asymmetricCoverPath(w, h, scaledSr, scaledR));
    painter.drawImage(0, 0, decoded);

    // Subtle left-edge spine crease (inset 3px 0 0 rgba(0,0,0,0.22)).
    const qreal creaseW = std::clamp<qreal>(w * 0.04, 2.0 * scale, 3.0 * scale);
    painter.fillRect(QRectF(0.0, 0.0, creaseW, qreal(h)), QColor(0, 0, 0, 56));
    painter.end();
    return out;
}

int CoverProvider::pruneCoverCacheDirectory(const QString &directory, qint64 maxBytes, int maxFiles) {
    if (directory.isEmpty())
        return 0;
    const QDir dir(directory);
    if (!dir.exists())
        return 0;

    const qint64 byteCap = qMax<qint64>(0, maxBytes);
    const qsizetype fileCap = qsizetype(qMax(0, maxFiles));

    struct Entry {
        QString path;
        qint64 size = 0;
        qint64 mtimeMs = 0;
    };
    QList<Entry> entries;
    qint64 totalBytes = 0;

    QDirIterator it(directory, QDir::Files | QDir::NoDotAndDotDot | QDir::NoSymLinks);
    while (it.hasNext()) {
        if (QCoreApplication::closingDown())
            return 0;
        const QFileInfo info = it.nextFileInfo();
        if (info.fileName().startsWith(QLatin1Char('.')))
            continue;
        const qint64 sz = qMax<qint64>(0, info.size());
        totalBytes += sz;
        entries.append({info.absoluteFilePath(), sz, info.lastModified().toMSecsSinceEpoch()});
    }

    if (totalBytes <= byteCap && entries.size() <= fileCap)
        return 0;

    std::sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) {
        return a.mtimeMs != b.mtimeMs ? a.mtimeMs < b.mtimeMs : a.path < b.path;
    });

    int removed = 0;
    qsizetype remaining = entries.size();
    for (const Entry &entry : std::as_const(entries)) {
        if (QCoreApplication::closingDown())
            break;
        if (totalBytes <= byteCap && remaining <= fileCap)
            break;
        if (QFile::remove(entry.path)) {
            totalBytes -= entry.size;
            --remaining;
            ++removed;
        }
    }
    return removed;
}

void CoverProvider::maybeScheduleCacheGc() {
    static constexpr qint64 kGcIntervalMs = 5ll * 60 * 1000;
    static std::atomic_bool s_gcRunning{false};
    static std::atomic<qint64> s_lastGcMs{0};

    if (QCoreApplication::closingDown() || s_gcRunning.load(std::memory_order_relaxed))
        return;

    const qint64 nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now().time_since_epoch())
                             .count();
    const qint64 lastMs = s_lastGcMs.load(std::memory_order_relaxed);
    if (lastMs != 0 && nowMs - lastMs < kGcIntervalMs)
        return;
    if (s_gcRunning.exchange(true, std::memory_order_acq_rel))
        return;

    // Re-check after winning the single-flight guard to avoid duplicate sweeps.
    const qint64 prevMs = s_lastGcMs.load(std::memory_order_relaxed);
    if (prevMs != 0 && nowMs - prevMs < kGcIntervalMs) {
        s_gcRunning.store(false, std::memory_order_release);
        return;
    }
    s_lastGcMs.store(nowMs, std::memory_order_relaxed);

    const QString cacheRoot = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (cacheRoot.isEmpty()) {
        s_gcRunning.store(false, std::memory_order_release);
        return;
    }
    const QString coversDir = cacheRoot + QStringLiteral("/covers");
    Clothbound::startPoolTask(
        QThreadPool::globalInstance(),
        [coversDir] {
            struct Guard {
                ~Guard() { s_gcRunning.store(false, std::memory_order_release); }
            } guard;
            pruneCoverCacheDirectory(coversDir);
        },
        -1);
}

QQuickImageResponse *CoverProvider::requestImageResponse(const QString &id, const QSize &requestedSize) {
    // Format: "<percent-encoded-path-or-file-url>?r=<px>&sr=<px>&bw=<px>"
    const QString encodedPath = id.section(QLatin1Char('?'), 0, 0);
    const QString rawSource = QUrl::fromPercentEncoding(encodedPath.toUtf8());
    QString filePath = rawSource;
    QString bookPath;
    if (rawSource.startsWith(QLatin1String("file://"), Qt::CaseInsensitive)) {
        const QUrl u(rawSource);
        if (u.isLocalFile()) {
            filePath = u.toLocalFile();
            bookPath = QUrlQuery(u).queryItemValue(QStringLiteral("book"), QUrl::FullyDecoded);
        }
    }
    if (filePath.isEmpty())
        return new CachedCoverResponse(QImage());

    const QUrlQuery query(id.section(QLatin1Char('?'), 1));
    if (bookPath.isEmpty())
        bookPath = query.queryItemValue(QStringLiteral("book"), QUrl::FullyDecoded);
    const qreal radiusPx = query.queryItemValue(QStringLiteral("r")).toDouble();
    const qreal spineRadiusPx = query.queryItemValue(QStringLiteral("sr")).toDouble();
    const qreal boxWidthPx = query.queryItemValue(QStringLiteral("bw")).toDouble();
    const QString pdfVal = query.queryItemValue(QStringLiteral("pdf")).trimmed();
    const bool pdfRecolor =
        (pdfVal == QLatin1String("1") || pdfVal.compare(QLatin1String("true"), Qt::CaseInsensitive) == 0);
    const QColor bg = pdfRecolor ? parseHexColorParam(query.queryItemValue(QStringLiteral("bg"), QUrl::FullyDecoded))
                                 : QColor();
    const QColor fg = pdfRecolor ? parseHexColorParam(query.queryItemValue(QStringLiteral("fg"), QUrl::FullyDecoded))
                                 : QColor();

    // Defer QFileInfo::exists()/stat() and disk decode off the GUI thread.
    auto *response = new CoverResponse(std::move(filePath), std::move(bookPath), requestedSize, radiusPx, spineRadiusPx,
                                       boxWidthPx, pdfRecolor, bg, fg);
    Clothbound::startPoolRunnable(QThreadPool::globalInstance(), response);
    return response;
}
