#include "library/palettesearch.h"

#include "formats/tsanhandoff.h"
#include "library/librarymodel.h"

#include <QDateTime>
#include <QFileInfo>
#include <QMetaObject>
#include <QRegularExpression>
#include <QThread>
#include <QVariantList>
#include <algorithm>

namespace {

// Matches CommandPalette.qml's norm(): NFD decomposition, strip combining
// diacritic marks, lowercase. Pure & thread-safe.
QString normalizePaletteText(const QString &text) {
    if (text.isEmpty())
        return {};
    const QString decomposed = text.normalized(QString::NormalizationForm_D);
    QString out;
    out.reserve(decomposed.size());
    for (const QChar c : decomposed) {
        if (c.category() != QChar::Mark_NonSpacing)
            out.append(c);
    }
    return out.toLower();
}

// Matches CommandPalette.qml's fuzzyScoreNormalized() scoring contract.
double fuzzyScorePalette(const QString &q, const QStringList &tokens, const QString &p, const QString &s,
                         const QString &full) {
    if (q.isEmpty())
        return 1.0;

    const qsizetype pIdx = p.indexOf(q);
    if (pIdx == 0)
        return 1000.0 - double(p.size()) * 0.2;
    if (pIdx > 0) {
        const QChar prev = p.at(pIdx - 1);
        const bool boundary = prev == QLatin1Char(' ') || prev == QLatin1Char(':') || prev == QLatin1Char('-');
        return (boundary ? 860.0 : 720.0) - double(pIdx);
    }
    const qsizetype sIdx = s.indexOf(q);
    if (sIdx >= 0)
        return (sIdx == 0 ? 640.0 : 540.0) - double(sIdx) * 0.5;

    if (tokens.size() > 1) {
        double tokenScore = 0.0;
        bool allHit = true;
        for (const QString &tok : tokens) {
            const qsizetype tp = p.indexOf(tok);
            const qsizetype ts = s.indexOf(tok);
            if (tp >= 0)
                tokenScore += (tp == 0 ? 180.0 : 120.0);
            else if (ts >= 0)
                tokenScore += 70.0;
            else {
                allHit = false;
                break;
            }
        }
        if (allHit)
            return 320.0 + tokenScore;
    }

    qsizetype qi = 0;
    double score = 0.0;
    int consecutive = 0;
    for (qsizetype i = 0; i < full.size() && qi < q.size(); ++i) {
        if (full.at(i) == q.at(qi)) {
            const bool isStart = i == 0 || full.at(i - 1) == QLatin1Char(' ') || full.at(i - 1) == QLatin1Char(':');
            consecutive += 1;
            score += (i < p.size() ? 16.0 : 8.0) + double(consecutive) * 6.0 + (isStart ? 24.0 : 0.0);
            qi += 1;
        } else {
            consecutive = 0;
        }
    }
    return qi == q.size() ? score : -1.0;
}

}  // namespace

PaletteSearchService::PaletteSearchService(QObject *parent) : QObject(parent) {
    m_pool.setMaxThreadCount(qBound(1, QThread::idealThreadCount() / 2, 2));
}

PaletteSearchService::~PaletteSearchService() {
    m_shuttingDown.store(true, std::memory_order_release);
    m_generation.fetch_add(1, std::memory_order_acq_rel);
    m_pool.clear();
    m_pool.waitForDone();
}

void PaletteSearchService::invalidateBooks() {
    Q_ASSERT(QThread::currentThread() == thread());
    m_bookSnapshot.reset();
    invalidateMarks();
}

void PaletteSearchService::invalidateMarks() {
    m_marksRevision.fetch_add(1, std::memory_order_acq_rel);
}

void PaletteSearchService::cancel() {
    Q_ASSERT(QThread::currentThread() == thread());
    m_generation.fetch_add(1, std::memory_order_acq_rel);
}

std::shared_ptr<const PaletteSearchService::BookSnapshot> PaletteSearchService::bookSnapshot(
    const QHash<int, BookRecord> &books, const std::function<QString(int)> &coverUrlFor) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (m_bookSnapshot)
        return m_bookSnapshot;

    auto snap = std::make_shared<BookSnapshot>();
    snap->books.reserve(books.size());
    for (const BookRecord &r : books) {
        if (!r.visible())
            continue;
        BookEntry entry;
        entry.id = r.id;
        entry.title = r.title;
        entry.sortTitle = r.sortTitle;
        entry.author = r.author;
        entry.series = r.series;
        entry.seriesIndex = r.seriesIndex;
        entry.format = r.format;
        entry.cover = coverUrlFor ? coverUrlFor(r.id) : QString();
        entry.editionLine = r.editionLine();
        entry.progress = r.progress;
        entry.finished = r.finishedAt > 0;
        entry.openedAt = r.openedAt;
        entry.addedAt = r.addedAt;
        snap->books.append(std::move(entry));
    }
    std::sort(snap->books.begin(), snap->books.end(), [](const BookEntry &a, const BookEntry &b) {
        if (a.openedAt != b.openedAt)
            return a.openedAt > b.openedAt;
        if (a.addedAt != b.addedAt)
            return a.addedAt > b.addedAt;
        return a.sortTitle.localeAwareCompare(b.sortTitle) < 0;
    });
    snap->indexById.reserve(snap->books.size());
    for (int i = 0; i < snap->books.size(); ++i)
        snap->indexById.insert(snap->books[i].id, i);

    m_bookSnapshot = snap;
    return snap;
}

std::shared_ptr<const PaletteSearchService::MarksSnapshot> PaletteSearchService::loadOrReuseMarksSnapshot(
    const QString &dbPath, const std::function<bool()> &isCancelled) {
    if (dbPath.isEmpty())
        return {};
    auto statFiles = [&dbPath]() -> FileStamp {
        FileStamp s;
        const QFileInfo dbFi(dbPath);
        if (dbFi.exists()) {
            s.dbMtimeMs = dbFi.lastModified().toMSecsSinceEpoch();
            s.dbSize = dbFi.size();
        }
        const QFileInfo walFi(dbPath + QStringLiteral("-wal"));
        if (walFi.exists()) {
            s.walMtimeMs = walFi.lastModified().toMSecsSinceEpoch();
            s.walSize = walFi.size();
        }
        return s;
    };

    const quint64 rev = m_marksRevision.load(std::memory_order_acquire);
    const FileStamp stamp = statFiles();
    {
        std::lock_guard<std::mutex> lock(m_marksCacheMutex);
        if (m_marksCache && m_marksCache->dbPath == dbPath && m_marksCache->revision == rev &&
            m_marksCache->stamp == stamp) {
            return m_marksCache;
        }
    }

    LibraryReadStore::ScopedReadOnlyConnection libConn(dbPath, false, QStringLiteral("palette-lib-ro-"));
    if (!libConn.isOpen() || (isCancelled && isCancelled()))
        return {};

    QList<LibraryReadStore::AnnotationRow> rows =
        LibraryReadStore::loadVisibleAnnotations(libConn.database(), 0, isCancelled);
    if (isCancelled && isCancelled())
        return {};

    auto snap = std::make_shared<MarksSnapshot>();
    snap->dbPath = dbPath;
    snap->stamp = stamp;
    snap->revision = rev;
    snap->marks.reserve(rows.size());
    for (int i = 0; i < rows.size(); ++i) {
        if ((i & 63) == 0 && isCancelled && isCancelled())
            return {};
        LibraryReadStore::AnnotationRow &row = rows[i];
        NormalizedMark entry;
        entry.hayNote = row.note.isEmpty() ? QString() : WorksModel::searchable(row.note);
        entry.hayText = row.quote.isEmpty() ? QString() : WorksModel::searchable(row.quote);
        entry.hayMeta = WorksModel::searchable(row.label + QLatin1Char(' ') + row.bookTitle + QLatin1Char(' ') +
                                               row.bookAuthor);
        entry.row = std::move(row);
        snap->marks.append(std::move(entry));
    }

    m_marksCacheLoads.fetch_add(1, std::memory_order_acq_rel);
    if (m_marksRevision.load(std::memory_order_acquire) == rev) {
        std::lock_guard<std::mutex> lock(m_marksCacheMutex);
        m_marksCache = snap;
    }
    return snap;
}

int PaletteSearchService::searchAsync(const QString &query, int currentBookId, int maxBooks, int maxPassages,
                                      int maxMarks, int scopeBookId, const QString &mode, const QString &dbPath,
                                      const QString &indexPath, const QHash<int, BookRecord> &books,
                                      const std::function<QString(int)> &coverUrlFor) {
    Q_ASSERT(QThread::currentThread() == thread());
    const int requestId = m_generation.fetch_add(1, std::memory_order_acq_rel) + 1;
    const QString trimmedQuery = query.trimmed();
    const QString effectiveMode = mode.isEmpty() ? QStringLiteral("all") : mode;
    const auto snap = bookSnapshot(books, coverUrlFor);

    Clothbound::startPoolTask(
        &m_pool,
        [this, requestId, snap, trimmedQuery, currentBookId, maxBooks, maxPassages, maxMarks, scopeBookId,
         effectiveMode, dbPath, indexPath]() mutable {
            auto stale = [&] {
                return m_shuttingDown.load(std::memory_order_acquire) ||
                       m_generation.load(std::memory_order_acquire) != requestId;
            };
            if (stale())
                return;

            // 1. Normalized fuzzy book scoring completely off the GUI thread.
            QVariantList bookResults;
            if (effectiveMode == QLatin1String("all") && scopeBookId <= 0 && maxBooks > 0 && snap &&
                !snap->books.isEmpty()) {
                const QString normQ = normalizePaletteText(trimmedQuery).trimmed();
                auto toBookVariant = [](const BookEntry &b, double score) {
                    return QVariantMap{
                        {QStringLiteral("id"), b.id},
                        {QStringLiteral("title"), b.title},
                        {QStringLiteral("author"), b.author},
                        {QStringLiteral("series"), b.series},
                        {QStringLiteral("seriesIndex"), b.seriesIndex},
                        {QStringLiteral("format"), b.format},
                        {QStringLiteral("cover"), b.cover},
                        {QStringLiteral("editionLine"), b.editionLine},
                        {QStringLiteral("progress"), b.progress},
                        {QStringLiteral("finished"), b.finished},
                        {QStringLiteral("score"), score},
                    };
                };

                if (normQ.isEmpty()) {
                    const int take = qMin(maxBooks, int(snap->books.size()));
                    bookResults.reserve(take);
                    for (int i = 0; i < take; ++i)
                        bookResults.append(toBookVariant(snap->books[i], 1.0));
                } else {
                    std::call_once(snap->normOnce, [&snap] {
                        snap->normalized.reserve(snap->books.size());
                        for (const BookEntry &b : snap->books) {
                            QStringList metaParts;
                            if (!b.author.isEmpty())
                                metaParts.append(b.author);
                            if (!b.series.isEmpty())
                                metaParts.append(b.series);
                            if (!b.format.isEmpty())
                                metaParts.append(b.format);
                            if (!b.editionLine.isEmpty())
                                metaParts.append(b.editionLine);
                            NormalizedBookEntry norm;
                            norm.normTitle = normalizePaletteText(b.title);
                            norm.normMeta = normalizePaletteText(metaParts.join(QLatin1Char(' ')));
                            norm.normFull = norm.normMeta.isEmpty()
                                                ? norm.normTitle
                                                : (norm.normTitle + QLatin1Char(' ') + norm.normMeta);
                            snap->normalized.append(std::move(norm));
                        }
                    });
                    if (stale())
                        return;

                    static const QRegularExpression wsRe(QStringLiteral("\\s+"));
                    const QStringList qTokens = normQ.split(wsRe, Qt::SkipEmptyParts);
                    struct ScoredBook {
                        double score = 0.0;
                        int order = 0;
                    };
                    QList<ScoredBook> matched;
                    for (int i = 0; i < snap->books.size(); ++i) {
                        if ((i & 255) == 0 && stale())
                            return;
                        const NormalizedBookEntry &norm = snap->normalized[i];
                        const double sc = fuzzyScorePalette(normQ, qTokens, norm.normTitle, norm.normMeta, norm.normFull);
                        if (sc >= 0.0)
                            matched.append({sc, i});
                    }
                    const int take = qMin(maxBooks, int(matched.size()));
                    if (take > 0) {
                        std::partial_sort(matched.begin(), matched.begin() + take, matched.end(),
                                          [](const ScoredBook &a, const ScoredBook &b) {
                                              return a.score != b.score ? a.score > b.score : a.order < b.order;
                                          });
                        bookResults.reserve(take);
                        for (int i = 0; i < take; ++i)
                            bookResults.append(toBookVariant(snap->books[matched[i].order], matched[i].score));
                    }
                }
            }

            if (stale())
                return;

            // 2. Read-only FTS5 index.sqlite passage search via shared LibraryReadStore.
            QVariantList passageResults;
            if (effectiveMode == QLatin1String("all") && trimmedQuery.size() >= 3 && maxPassages > 0 &&
                !indexPath.isEmpty()) {
                LibraryReadStore::ScopedReadOnlyConnection idxConn(indexPath, false, QStringLiteral("palette-idx-ro-"));
                if (idxConn.isOpen() && !stale()) {
                    const int sqlLimit = qMin(64, qMax(maxPassages * 2, maxPassages));
                    const QList<LibraryReadStore::FtsHit> ftsHits =
                        LibraryReadStore::searchFts(idxConn.database(), trimmedQuery, sqlLimit, scopeBookId, stale);
                    if (stale())
                        return;
                    for (const LibraryReadStore::FtsHit &hit : ftsHits) {
                        if (passageResults.size() >= maxPassages)
                            break;
                        const auto idxIt =
                            snap ? snap->indexById.constFind(hit.bookId) : QHash<int, int>::const_iterator{};
                        if (!snap || idxIt == snap->indexById.cend())
                            continue;
                        const BookEntry &book = snap->books[*idxIt];
                        passageResults.append(QVariantMap{
                            {QStringLiteral("bookId"), hit.bookId},
                            {QStringLiteral("chapter"), hit.chapter},
                            {QStringLiteral("offset"), double(hit.offset)},
                            {QStringLiteral("snippet"), hit.snippet},
                            {QStringLiteral("bookTitle"), book.title},
                            {QStringLiteral("author"), book.author},
                            {QStringLiteral("cover"), book.cover},
                            {QStringLiteral("format"), book.format},
                        });
                    }
                }
            }

            if (stale())
                return;

            // 3. Cached normalized annotations search off the GUI thread.
            QVariantList markResults;
            if ((effectiveMode == QLatin1String("all") || effectiveMode == QLatin1String("marks")) && maxMarks > 0 &&
                !dbPath.isEmpty()) {
                const auto marksSnap = loadOrReuseMarksSnapshot(dbPath, stale);
                if (marksSnap && !stale()) {
                    const QStringList tokens =
                        WorksModel::searchable(trimmedQuery).split(QLatin1Char(' '), Qt::SkipEmptyParts);
                    struct ScoredMark {
                        int score = 0;
                        qint64 updatedAt = 0;
                        int idx = 0;
                    };
                    QList<ScoredMark> hits;
                    for (int i = 0; i < marksSnap->marks.size(); ++i) {
                        if ((i & 127) == 0 && stale())
                            return;
                        const NormalizedMark &m = marksSnap->marks[i];
                        if (scopeBookId > 0 && m.row.bookId != scopeBookId)
                            continue;
                        int score = (m.row.bookId == currentBookId && currentBookId > 0) ? 20 : 0;
                        if (!tokens.isEmpty()) {
                            bool ok = true;
                            for (const QString &tok : tokens) {
                                const bool inNote = !m.hayNote.isEmpty() && m.hayNote.contains(tok);
                                const bool inText = !m.hayText.isEmpty() && m.hayText.contains(tok);
                                const bool inMeta = !m.hayMeta.isEmpty() && m.hayMeta.contains(tok);
                                if (!inNote && !inText && !inMeta) {
                                    ok = false;
                                    break;
                                }
                                if (inNote)
                                    score += 30;
                                if (inText)
                                    score += 20;
                                if (inMeta)
                                    score += 10;
                            }
                            if (!ok)
                                continue;
                            if (!trimmedQuery.isEmpty()) {
                                if (m.row.note.contains(trimmedQuery, Qt::CaseInsensitive))
                                    score += 40;
                                if (m.row.quote.contains(trimmedQuery, Qt::CaseInsensitive))
                                    score += 30;
                            }
                        }
                        hits.append({score, m.row.updatedAt, i});
                        if (tokens.isEmpty() && hits.size() >= maxMarks)
                            break;
                    }
                    if (!tokens.isEmpty()) {
                        std::sort(hits.begin(), hits.end(), [](const ScoredMark &a, const ScoredMark &b) {
                            return a.score != b.score ? a.score > b.score : a.updatedAt > b.updatedAt;
                        });
                    }
                    const int take = qMin(maxMarks, int(hits.size()));
                    markResults.reserve(take);
                    for (int i = 0; i < take; ++i) {
                        const LibraryReadStore::AnnotationRow &r = marksSnap->marks[hits[i].idx].row;
                        markResults.append(QVariantMap{
                            {QStringLiteral("id"), r.id},
                            {QStringLiteral("bookId"), r.bookId},
                            {QStringLiteral("bookTitle"), r.bookTitle},
                            {QStringLiteral("bookAuthor"), r.bookAuthor},
                            {QStringLiteral("kind"), r.kind},
                            {QStringLiteral("chapter"), r.chapter},
                            {QStringLiteral("start"), r.start},
                            {QStringLiteral("end"), r.end},
                            {QStringLiteral("text"), r.quote},
                            {QStringLiteral("note"), r.note},
                            {QStringLiteral("color"), r.color},
                            {QStringLiteral("label"), r.label},
                            {QStringLiteral("created"), QDateTime::fromSecsSinceEpoch(r.createdAt)},
                            {QStringLiteral("updated"), QDateTime::fromSecsSinceEpoch(r.updatedAt)},
                        });
                    }
                }
            }

            if (stale())
                return;

            QVariantMap payload{
                {QStringLiteral("requestId"), requestId},
                {QStringLiteral("query"), trimmedQuery},
                {QStringLiteral("mode"), effectiveMode},
                {QStringLiteral("scopeBookId"), scopeBookId},
                {QStringLiteral("books"), std::move(bookResults)},
                {QStringLiteral("passages"), std::move(passageResults)},
                {QStringLiteral("marks"), std::move(markResults)},
            };
            {
                std::lock_guard<std::mutex> lock(m_deliveryMutex);
                m_deliveries.push_back({requestId, std::move(payload)});
            }
            QMetaObject::invokeMethod(this, &PaletteSearchService::drainDeliveries, Qt::QueuedConnection);
        });

    return requestId;
}

void PaletteSearchService::drainDeliveries() {
    Q_ASSERT(QThread::currentThread() == thread());
    std::vector<PendingDelivery> batch;
    {
        std::lock_guard<std::mutex> lock(m_deliveryMutex);
        batch.swap(m_deliveries);
    }
    if (m_shuttingDown.load(std::memory_order_acquire))
        return;
    const int latest = m_generation.load(std::memory_order_acquire);
    for (PendingDelivery &item : batch) {
        if (item.requestId != latest)
            continue;
        emit searchReady(item.requestId, item.payload);
    }
}
