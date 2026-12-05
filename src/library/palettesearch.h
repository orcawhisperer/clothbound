#pragma once

#include "formats/bookrecord.h"
#include "library/libraryreadstore.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QString>
#include <QThreadPool>
#include <QVariantMap>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

// Off-GUI-thread CommandPalette search engine owned internally by Library:
// normalized fuzzy book scoring + read-only FTS5 index.sqlite passage search +
// cached normalized annotations search, with atomic generation cancellation and
// coalesced QueuedConnection delivery. Strictly clothbound_headless-safe.
class PaletteSearchService : public QObject {
    Q_OBJECT

public:
    struct BookEntry {
        int id = 0;
        QString title;
        QString sortTitle;
        QString author;
        QString series;
        double seriesIndex = 0.0;
        QString format;
        QString cover;
        QString editionLine;
        double progress = 0.0;
        bool finished = false;
        qint64 openedAt = 0;
        qint64 addedAt = 0;
    };

    explicit PaletteSearchService(QObject *parent = nullptr);
    ~PaletteSearchService() override;

    PaletteSearchService(const PaletteSearchService &) = delete;
    PaletteSearchService &operator=(const PaletteSearchService &) = delete;

    // Invalidates the cached visible-book snapshot (and bumps marks revision so
    // overridden titles/authors propagate to mark results immediately).
    void invalidateBooks();
    // Invalidates the worker-side normalized marks cache on annotation writes.
    void invalidateMarks();
    void cancel();

    int searchAsync(const QString &query, int currentBookId, int maxBooks, int maxPassages, int maxMarks,
                    int scopeBookId, const QString &mode, const QString &dbPath, const QString &indexPath,
                    const QHash<int, BookRecord> &books, const std::function<QString(int)> &coverUrlFor);

    quint64 marksCacheLoadCount() const { return m_marksCacheLoads.load(std::memory_order_acquire); }

signals:
    void searchReady(int requestId, QVariantMap results);

private:
    struct NormalizedBookEntry {
        QString normTitle;
        QString normMeta;
        QString normFull;
    };
    struct BookSnapshot {
        QList<BookEntry> books;
        QHash<int, int> indexById;
        mutable std::once_flag normOnce;
        mutable QList<NormalizedBookEntry> normalized;
    };
    struct FileStamp {
        qint64 dbMtimeMs = -1;
        qint64 dbSize = -1;
        qint64 walMtimeMs = -1;
        qint64 walSize = -1;
        bool operator==(const FileStamp &other) const = default;
    };
    struct NormalizedMark {
        LibraryReadStore::AnnotationRow row;
        QString hayNote;
        QString hayText;
        QString hayMeta;
    };
    struct MarksSnapshot {
        QString dbPath;
        FileStamp stamp;
        quint64 revision = 0;
        QList<NormalizedMark> marks;
    };
    struct PendingDelivery {
        int requestId = 0;
        QVariantMap payload;
    };

    std::shared_ptr<const BookSnapshot> bookSnapshot(const QHash<int, BookRecord> &books,
                                                     const std::function<QString(int)> &coverUrlFor);
    std::shared_ptr<const MarksSnapshot> loadOrReuseMarksSnapshot(const QString &dbPath,
                                                                  const std::function<bool()> &isCancelled);
    void drainDeliveries();

    std::shared_ptr<const BookSnapshot> m_bookSnapshot;
    QThreadPool m_pool;
    std::atomic<int> m_generation{0};
    std::atomic_bool m_shuttingDown{false};
    std::atomic<quint64> m_marksRevision{1};
    std::atomic<quint64> m_marksCacheLoads{0};
    std::mutex m_marksCacheMutex;
    std::shared_ptr<const MarksSnapshot> m_marksCache;
    std::mutex m_deliveryMutex;
    std::vector<PendingDelivery> m_deliveries;
};
