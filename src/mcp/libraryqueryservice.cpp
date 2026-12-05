#include "mcp/libraryqueryservice.h"

#include "ai/aiservices.h"
#include "ai/localmodels.h"
#include "ai/passageindex.h"
#include "formats/epubbook.h"
#include "library/library.h"
#include "library/libraryindex.h"
#include "library/librarymodel.h"
#include "library/libraryreadstore.h"
#include "library/libraryschema.h"
#include "mcp/mcpprotocol.h"

#include <QDateTime>
#include <QEventLoop>
#include <QJsonArray>
#include <QPair>
#include <QPointer>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QTimer>
#include <QUuid>

#include <algorithm>
#include <cmath>

namespace {

QJsonArray collectionNamesFromList(const QVariantList &cols) {
    QJsonArray names;
    for (const QVariant &v : cols) {
        const QString name = v.toMap().value(QStringLiteral("name")).toString();
        if (!name.isEmpty())
            names.append(name);
    }
    return names;
}

QJsonObject annotationRowToJson(const LibraryReadStore::AnnotationRow &row) {
    const bool isPdf = row.bookFormat.compare(QLatin1String("pdf"), Qt::CaseInsensitive) == 0;
    return QJsonObject{
        {QStringLiteral("id"), row.id},
        {QStringLiteral("book_id"), row.bookId},
        {QStringLiteral("book_title"), row.bookTitle},
        {QStringLiteral("book_author"), row.bookAuthor},
        {QStringLiteral("kind"), row.kind},
        {QStringLiteral("chapter"), row.chapter},
        {QStringLiteral("page"), isPdf ? QJsonValue(row.chapter + 1) : QJsonValue(QJsonValue::Null)},
        {QStringLiteral("label"), row.label},
        {QStringLiteral("quote"), row.quote},
        {QStringLiteral("note"), row.note},
        {QStringLiteral("color"), row.color},
        {QStringLiteral("start"), double(row.start)},
        {QStringLiteral("end"), double(row.end)},
        {QStringLiteral("created"), QDateTime::fromSecsSinceEpoch(row.createdAt).toString(Qt::ISODate)},
    };
}

}  // namespace

LibraryQueryService::LibraryQueryService(Library *library,
                                         LibraryIndex *index,
                                         AiServices *ai,
                                         const Options &options)
    : m_library(library),
      m_index(index),
      m_ai(ai),
      m_indexPath(options.indexPath),
      m_libraryPath(options.libraryPath) {}

LibraryQueryService::~LibraryQueryService() {
    m_passageIndex.reset();
    m_roIndex.close();
    if (!m_roLibraryConn.isEmpty()) {
        LibrarySchema::closeConnection(m_roLibraryConn);
        m_roLibraryConn.clear();
        m_roLibraryOpen = false;
    }
}

QString LibraryQueryService::defaultSettingsFile() {
    return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + QStringLiteral("/settings.ini");
}

QString LibraryQueryService::defaultIndexFile() {
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/index.sqlite");
}

QString LibraryQueryService::defaultLibraryFile() {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/library.sqlite");
}

bool LibraryQueryService::openSqliteReadOnly(const QString &dbPath,
                                             const QString &connName,
                                             QSqlDatabase *outDb,
                                             QString *errorOut) {
    if (!LibrarySchema::openConnection(connName, dbPath, true, errorOut, false))
        return false;
    QSqlDatabase db = QSqlDatabase::database(connName, false);
    if (!db.isOpen()) {
        LibrarySchema::closeConnection(connName);
        return false;
    }
    Q_ASSERT(db.connectOptions().contains(QLatin1String("QSQLITE_OPEN_READONLY")));
    if (outDb)
        *outDb = db;
    return true;
}

bool LibraryQueryService::openReadOnlyLibrary(QString *errorOut) {
    if (m_library)
        return true;
    if (m_roLibraryOpen)
        return ensureReadOnlyLibraryLoaded();
    const QString path = m_libraryPath.isEmpty() ? defaultLibraryFile() : m_libraryPath;
    m_roLibraryConn = QStringLiteral("mcp-lib-ro-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
    QSqlDatabase db;
    if (!openSqliteReadOnly(path, m_roLibraryConn, &db, errorOut)) {
        m_roLibraryConn.clear();
        m_roLibraryOpen = false;
        return false;
    }
    m_libraryPath = path;
    m_roLibraryOpen = true;
    m_roDataVersion = -1;
    m_roSnapshotLoaded = false;
    return ensureReadOnlyLibraryLoaded();
}

bool LibraryQueryService::ensureReadOnlyLibraryLoaded() const {
    if (m_library)
        return true;
    if (!m_roLibraryOpen && !m_libraryPath.isEmpty()) {
        m_roLibraryConn = QStringLiteral("mcp-lib-ro-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
        QSqlDatabase db;
        if (!openSqliteReadOnly(m_libraryPath, m_roLibraryConn, &db)) {
            m_roLibraryConn.clear();
            return false;
        }
        m_roLibraryOpen = true;
        m_roDataVersion = -1;
        m_roSnapshotLoaded = false;
    }
    if (!m_roLibraryOpen)
        return false;
    QSqlDatabase db = QSqlDatabase::database(m_roLibraryConn, false);
    if (!db.isOpen())
        return false;
    Q_ASSERT(db.connectOptions().contains(QLatin1String("QSQLITE_OPEN_READONLY")));

    qint64 dataVersion = -1;
    {
        QSqlQuery dv(db);
        if (dv.exec(QStringLiteral("PRAGMA data_version")) && dv.next())
            dataVersion = dv.value(0).toLongLong();
    }
    if (m_roSnapshotLoaded && dataVersion >= 0 && dataVersion == m_roDataVersion)
        return true;

    m_roBooks.clear();
    m_roCollections.clear();
    m_roBookCollections.clear();
    m_chapterTitleCache.clear();

    QHash<QString, int> pathToId;
    QHash<int, QString> fingerprints;
    QMultiHash<QString, int> fingerprintToIds;
    LibrarySchema::loadBooks(db, m_roBooks, pathToId, fingerprints, fingerprintToIds);

    bool hasColTable = false;
    if (LibrarySchema::hasTable(db, QStringLiteral("collections"), &hasColTable) && hasColTable) {
        QHash<int, LibraryCollectionRow> colMap;
        QHash<int, QSet<int>> colBooks;
        LibrarySchema::loadCollections(db, colMap, colBooks, m_roBookCollections);
        m_roCollections = colMap.values();
        std::sort(m_roCollections.begin(), m_roCollections.end(),
                  [](const LibraryCollectionRow &a, const LibraryCollectionRow &b) {
                      const int c = a.name.compare(b.name, Qt::CaseInsensitive);
                      return c != 0 ? c < 0 : a.id < b.id;
                  });
    }

    m_roDataVersion = dataVersion;
    m_roSnapshotLoaded = true;
    return true;
}

bool LibraryQueryService::hasLibraryData() const {
    return m_library != nullptr || ensureReadOnlyLibraryLoaded();
}

QSqlDatabase LibraryQueryService::activeLibraryDb() const {
    if (m_library)
        return m_library->database();
    if (!ensureReadOnlyLibraryLoaded())
        return {};
    return QSqlDatabase::database(m_roLibraryConn, false);
}

QString LibraryQueryService::libraryDatabasePath() const {
    if (m_library)
        return m_library->database().databaseName();
    return m_libraryPath;
}

QString LibraryQueryService::resolvedIndexPath() const {
    return m_indexPath.isEmpty() ? defaultIndexFile() : m_indexPath;
}

bool LibraryQueryService::hasPassageVectors() const {
    return LibraryReadStore::databaseHasPassageVectors(activeLibraryDb());
}

QVariantList LibraryQueryService::searchFtsReadOnly(const QString &query, int limit, int bookId) const {
    QVariantList out;
    QSqlDatabase db;
    if (!m_roIndex.ensureOpen(resolvedIndexPath(), &db))
        return out;
    const QList<LibraryReadStore::FtsHit> hits = LibraryReadStore::searchFts(db, query, limit, bookId);
    out.reserve(hits.size());
    for (const LibraryReadStore::FtsHit &h : hits) {
        out.append(QVariantMap{{QStringLiteral("bookId"), h.bookId},
                               {QStringLiteral("chapter"), h.chapter},
                               {QStringLiteral("offset"), double(h.offset)},
                               {QStringLiteral("snippet"), h.snippet}});
    }
    return out;
}

QList<BookRecord> LibraryQueryService::visibleRecords() const {
    if (m_library)
        return m_library->visibleRecords();
    if (!ensureReadOnlyLibraryLoaded())
        return {};
    QList<BookRecord> list;
    for (const BookRecord &r : std::as_const(m_roBooks))
        if (r.visible())
            list.append(r);
    return list;
}

BookRecord LibraryQueryService::bookRecord(int bookId) const {
    if (m_library)
        return m_library->record(bookId);
    if (!ensureReadOnlyLibraryLoaded())
        return {};
    return m_roBooks.value(bookId);
}

QVariantList LibraryQueryService::allCollections() const {
    if (m_library)
        return m_library->collections();
    if (!ensureReadOnlyLibraryLoaded())
        return {};
    QVariantList out;
    out.reserve(m_roCollections.size());
    for (const LibraryCollectionRow &c : std::as_const(m_roCollections))
        out.append(QVariantMap{{QStringLiteral("id"), c.id}, {QStringLiteral("name"), c.name}});
    return out;
}

QVariantList LibraryQueryService::collectionsForBook(int bookId) const {
    if (m_library)
        return m_library->collectionsForBook(bookId);
    if (!ensureReadOnlyLibraryLoaded())
        return {};
    QVariantList out;
    const QSet<int> cols = m_roBookCollections.value(bookId);
    for (const LibraryCollectionRow &c : std::as_const(m_roCollections)) {
        if (cols.contains(c.id))
            out.append(QVariantMap{{QStringLiteral("id"), c.id}, {QStringLiteral("name"), c.name}});
    }
    return out;
}

bool LibraryQueryService::isBookInCollection(int bookId, int colId) const {
    if (m_library)
        return m_library->isInCollection(bookId, colId);
    if (!ensureReadOnlyLibraryLoaded())
        return false;
    return m_roBookCollections.value(bookId).contains(colId);
}

int LibraryQueryService::resolveCollectionId(const QVariantList &collections, const QString &collectionArg) {
    const QString trimmed = collectionArg.trimmed();
    if (trimmed.isEmpty())
        return 0;
    bool okNum = false;
    const int asId = trimmed.toInt(&okNum);
    for (const QVariant &v : collections) {
        const QVariantMap m = v.toMap();
        const int id = m.value(QStringLiteral("id")).toInt();
        const QString name = m.value(QStringLiteral("name")).toString();
        if (name.compare(trimmed, Qt::CaseInsensitive) == 0)
            return id;
        if (okNum && asId > 0 && id == asId)
            return id;
    }
    return -1;
}

QList<BookRecord> LibraryQueryService::matchBooks(const QString &selector) const {
    if (!hasLibraryData())
        return {};
    return LibraryReadStore::matchBooks(visibleRecords(), selector, [this](int id) { return bookRecord(id); });
}

QString LibraryQueryService::chapterTitleFor(const BookRecord &rec, int chapter) const {
    if (rec.id <= 0 || rec.format.compare(QLatin1String("epub"), Qt::CaseInsensitive) != 0)
        return {};
    auto it = m_chapterTitleCache.constFind(rec.id);
    if (it == m_chapterTitleCache.cend() || it->mtime != rec.mtime || it->path != rec.path) {
        CachedChapterTitles entry;
        entry.mtime = rec.mtime;
        entry.path = rec.path;
        EpubBook epub(rec.path);
        if (epub.open() && !epub.isDrmProtected()) {
            for (const EpubTocEntry &tocEntry : epub.toc()) {
                if (tocEntry.spine >= 0 && !tocEntry.title.isEmpty() && !entry.titles.contains(tocEntry.spine))
                    entry.titles.insert(tocEntry.spine, tocEntry.title);
            }
        }
        it = m_chapterTitleCache.insert(rec.id, std::move(entry));
    }
    return it->titles.value(chapter);
}

QString LibraryQueryService::extractPassageText(int bookId, int chapter, qint64 start, qint64 end) const {
    if (end > start) {
        QSqlDatabase idxDb;
        if (m_roIndex.ensureOpen(resolvedIndexPath(), &idxDb)) {
            const QString fromIndex = LibraryReadStore::readPassageFromIndex(idxDb, bookId, chapter, start, end);
            if (!fromIndex.isEmpty())
                return fromIndex;
        }
        if (m_indexPath.isEmpty() && m_index && m_index->available()) {
            const QString fromInjected = m_index->passage(bookId, chapter, start, end);
            if (!fromInjected.isEmpty())
                return fromInjected;
        }
    }
    if (!hasLibraryData())
        return {};
    return LibraryReadStore::extractBookPassage(bookRecord(bookId), chapter, start, end);
}

QJsonObject LibraryQueryService::listBooks(const QString &query,
                                           const QString &format,
                                           const QString &collection,
                                           int limit) const {
    QJsonArray out;
    int totalMatched = 0;
    if (!hasLibraryData())
        return QJsonObject{{QStringLiteral("books"), out}, {QStringLiteral("count"), 0}, {QStringLiteral("total"), 0}};

    const int colId = collection.trimmed().isEmpty() ? 0 : resolveCollectionId(allCollections(), collection);
    const QString fmt = format.trimmed().toLower();
    const QStringList tokens = WorksModel::searchable(query).split(QLatin1Char(' '), Qt::SkipEmptyParts);

    QList<BookRecord> books = visibleRecords();
    std::sort(books.begin(), books.end(), [](const BookRecord &a, const BookRecord &b) {
        if (a.openedAt != b.openedAt)
            return a.openedAt > b.openedAt;
        if (a.addedAt != b.addedAt)
            return a.addedAt > b.addedAt;
        return a.sortTitle.localeAwareCompare(b.sortTitle) < 0;
    });

    if (colId >= 0) {
        for (const BookRecord &book : std::as_const(books)) {
            if (!fmt.isEmpty() && book.format.compare(fmt, Qt::CaseInsensitive) != 0)
                continue;
            if (colId > 0 && !isBookInCollection(book.id, colId))
                continue;
            if (!tokens.isEmpty()) {
                const QString hay = WorksModel::searchable(
                    book.title + QLatin1Char(' ') + book.author + QLatin1Char(' ') + book.series + QLatin1Char(' ') +
                    book.subjects + QLatin1Char(' ') + book.publisher + QLatin1Char(' ') + book.isbn);
                bool matchesAll = true;
                for (const QString &tok : tokens) {
                    if (!hay.contains(tok)) {
                        matchesAll = false;
                        break;
                    }
                }
                if (!matchesAll)
                    continue;
            }
            ++totalMatched;
            if (out.size() >= limit)
                continue;

            QJsonObject item{
                {QStringLiteral("id"), book.id},
                {QStringLiteral("title"), book.title},
                {QStringLiteral("author"), book.author},
                {QStringLiteral("format"), book.format},
                {QStringLiteral("progress"), book.progress},
                {QStringLiteral("pages"), book.pages},
                {QStringLiteral("chapters"), book.chapters},
                {QStringLiteral("collections"), collectionNamesFromList(collectionsForBook(book.id))},
                {QStringLiteral("filePath"), book.path},
                {QStringLiteral("finished"), book.finishedAt > 0},
            };
            if (!book.series.isEmpty())
                item.insert(QStringLiteral("series"), book.series);
            if (book.year > 0)
                item.insert(QStringLiteral("year"), book.year);
            out.append(item);
        }
    }

    return QJsonObject{
        {QStringLiteral("books"), out},
        {QStringLiteral("count"), int(out.size())},
        {QStringLiteral("total"), totalMatched},
        {QStringLiteral("truncated"), totalMatched > int(out.size())},
    };
}

QJsonObject LibraryQueryService::searchLibrary(const QString &query, int bookId, int limit, QString *errorOut) const {
    const QString trimmed = query.trimmed();
    if (trimmed.isEmpty()) {
        if (errorOut)
            *errorOut = QStringLiteral("Missing required parameter 'query'.");
        return {};
    }
    if (bookId > 0 && (!hasLibraryData() || !bookRecord(bookId).visible())) {
        if (errorOut)
            *errorOut = QStringLiteral("Book %1 not found in the library.").arg(bookId);
        return {};
    }
    limit = qBound(1, limit, 50);

    QSqlDatabase idxDb;
    const QHash<int, QPair<qint64, QString>> indexedMap =
        m_roIndex.ensureOpen(resolvedIndexPath(), &idxDb) ? LibraryReadStore::readIndexedMap(idxDb)
                                                          : QHash<int, QPair<qint64, QString>>{};
    QVariantList hits = searchFtsReadOnly(trimmed, limit, bookId);
    if (hits.isEmpty() && m_indexPath.isEmpty() && m_index && m_index->available())
        hits = m_index->search(trimmed, limit, bookId);
    if (hits.size() < limit && hasLibraryData()) {
        QList<BookRecord> candidates;
        if (bookId > 0)
            candidates.append(bookRecord(bookId));
        else
            candidates = visibleRecords();
        hits.append(LibraryReadStore::searchUnindexedBooksLexical(candidates, indexedMap, trimmed,
                                                                  limit - int(hits.size())));
    }

    QJsonArray results;
    QSet<QPair<int, int>> seenResults;
    for (const QVariant &v : std::as_const(hits)) {
        const QVariantMap hit = v.toMap();
        const int hitBookId = hit.value(QStringLiteral("bookId")).toInt();
        const BookRecord rec = hasLibraryData() ? bookRecord(hitBookId) : BookRecord{};
        if (!rec.visible())
            continue;
        const int chapter = hit.value(QStringLiteral("chapter")).toInt();
        if (seenResults.contains({rec.id, chapter}))
            continue;
        seenResults.insert({rec.id, chapter});
        const bool isPdf = rec.format.compare(QLatin1String("pdf"), Qt::CaseInsensitive) == 0;
        QJsonObject item{
            {QStringLiteral("book_id"), rec.id},
            {QStringLiteral("title"), rec.title},
            {QStringLiteral("author"), rec.author},
            {QStringLiteral("format"), rec.format},
            {QStringLiteral("chapter"), chapter},
            {QStringLiteral("offset"), hit.value(QStringLiteral("offset")).toDouble()},
            {QStringLiteral("snippet"), LibraryReadStore::cleanSnippet(hit.value(QStringLiteral("snippet")).toString())},
        };
        if (isPdf) {
            item.insert(QStringLiteral("page"), chapter + 1);
        } else {
            const QString chTitle = chapterTitleFor(rec, chapter);
            if (!chTitle.isEmpty())
                item.insert(QStringLiteral("chapter_title"), chTitle);
        }
        results.append(item);
        if (results.size() >= limit)
            break;
    }

    return QJsonObject{
        {QStringLiteral("query"), trimmed},
        {QStringLiteral("count"), int(results.size())},
        {QStringLiteral("results"), results},
    };
}

QJsonObject LibraryQueryService::searchPassages(const QString &query,
                                                int bookId,
                                                const QString &collection,
                                                int limit,
                                                QString *errorOut,
                                                bool *hadContentOut) const {
    if (hadContentOut)
        *hadContentOut = false;

    const QString trimmed = query.trimmed();
    if (trimmed.isEmpty()) {
        if (errorOut)
            *errorOut = QStringLiteral("Missing required parameter 'query'.");
        return {};
    }
    if (bookId > 0 && (!hasLibraryData() || !bookRecord(bookId).visible())) {
        if (errorOut)
            *errorOut = QStringLiteral("Book %1 not found in the library.").arg(bookId);
        return {};
    }
    limit = qBound(1, limit, 25);

    const QString colTrimmed = collection.trimmed();
    int colId = 0;
    if (!colTrimmed.isEmpty()) {
        if (!hasLibraryData()) {
            if (errorOut)
                *errorOut = QStringLiteral("Library is not available.");
            return {};
        }
        colId = resolveCollectionId(allCollections(), colTrimmed);
        if (colId < 0) {
            return QJsonObject{{QStringLiteral("query"), trimmed},
                               {QStringLiteral("mode"), QStringLiteral("lexical")},
                               {QStringLiteral("count"), 0},
                               {QStringLiteral("passages"), QJsonArray{}}};
        }
    }

    QSet<int> allowedBooks;
    if (hasLibraryData()) {
        if (bookId > 0) {
            if (colId == 0 || isBookInCollection(bookId, colId))
                allowedBooks.insert(bookId);
        } else {
            for (const BookRecord &rec : visibleRecords()) {
                if (colId > 0 && !isBookInCollection(rec.id, colId))
                    continue;
                allowedBooks.insert(rec.id);
            }
        }
    }

    if (allowedBooks.isEmpty()) {
        return QJsonObject{{QStringLiteral("query"), trimmed},
                           {QStringLiteral("mode"), QStringLiteral("lexical")},
                           {QStringLiteral("count"), 0},
                           {QStringLiteral("passages"), QJsonArray{}}};
    }

    struct FusedPassage {
        int bookId = 0;
        int chapter = 0;
        qint64 start = 0;
        qint64 end = 0;
        QString text;
        bool hasSemantic = false;
        bool hasLexical = false;
        int semRank = -1;
        int lexRank = -1;
        double semScore = 0.0;
        double lexScore = 0.0;
        double rrfScore = 0.0;
    };

    QList<FusedPassage> fused;
    const bool singleBookScope = (allowedBooks.size() == 1);

    // 1. Strictly local, read-only semantic search when local loopback embeddings exist.
    if (hasPassageVectors()) {
        QList<PassageIndex::LibraryHit> semHits;
        const int askCount = qMin(60, qMax(20, limit * 4));
        if (m_localEmbedder && m_localEmbedder->embedder() && m_localEmbedder->isLocal()) {
            const QString dbPath = libraryDatabasePath();
            const QString modelKey = QStringLiteral("local/") + m_localEmbedder->embeddingModelName();
            if (!dbPath.isEmpty() && dbPath != QLatin1String(":memory:")) {
                struct EmbedWaitState {
                    QPointer<QEventLoop> loop;
                    bool done = false;
                    bool ok = false;
                    QList<QList<float>> vectors;
                };
                auto state = std::make_shared<EmbedWaitState>();
                QPointer<Ai::Reply> reply = m_localEmbedder->embedder()->embed({trimmed}, true);
                if (reply) {
                    QEventLoop loop;
                    state->loop = &loop;
                    QTimer timeout;
                    timeout.setSingleShot(true);
                    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
                    QObject::connect(reply, &Ai::Reply::finished, &loop, [state, reply]() {
                        state->done = true;
                        if (reply && !reply->error()) {
                            state->ok = true;
                            state->vectors = reply->vectors();
                        }
                        if (state->loop)
                            state->loop->quit();
                    });
                    if (!reply->isFinished() && !state->done) {
                        timeout.start(10000);
                        loop.exec(QEventLoop::ExcludeUserInputEvents);
                    }
                    state->loop.clear();
                    if (reply) {
                        if (!reply->isFinished())
                            reply->abort();
                        if (!state->done && !reply->error()) {
                            state->ok = true;
                            state->vectors = reply->vectors();
                        }
                        reply->deleteLater();
                    }
                    if (state->ok && !state->vectors.isEmpty()) {
                        semHits = PassageIndex::rankLibrary(dbPath, modelKey, state->vectors.first(), askCount,
                                                            PassageIndex::minSemanticScore, allowedBooks);
                    }
                }
            }
        } else if (m_ai && m_library) {
            Ai::Provider *embProvider = m_ai->embedderProvider();
            if (embProvider && embProvider->id() == QLatin1String("local") && embProvider->isLocal()) {
                Q_ASSERT(embProvider->isLocal());
                if (!m_passageIndex) {
                    m_passageIndex =
                        std::make_unique<PassageIndex>(m_ai, m_library->database().connectionName(), nullptr, true);
                }
                if (m_passageIndex->booksPrepared() > 0) {
                    struct SearchWaitState {
                        QPointer<QEventLoop> loop;
                        bool finished = false;
                        QList<PassageIndex::LibraryHit> hits;
                    };
                    auto state = std::make_shared<SearchWaitState>();
                    QEventLoop loop;
                    state->loop = &loop;
                    QTimer timeout;
                    timeout.setSingleShot(true);
                    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
                    m_passageIndex->searchLibrary(
                        trimmed, askCount,
                        [state](const QList<PassageIndex::LibraryHit> &hits) {
                            state->hits = hits;
                            state->finished = true;
                            if (state->loop)
                                state->loop->quit();
                        },
                        allowedBooks);
                    if (!state->finished) {
                        timeout.start(10000);
                        loop.exec(QEventLoop::ExcludeUserInputEvents);
                    }
                    state->loop.clear();
                    if (!state->finished)
                        m_passageIndex->cancel();
                    else
                        semHits = std::move(state->hits);
                }
            }
        }

        QSet<QPair<int, int>> seenSemChapters;
        int semRank = 0;
        for (const PassageIndex::LibraryHit &h : std::as_const(semHits)) {
            if (!allowedBooks.contains(h.bookId))
                continue;
            if (!singleBookScope && seenSemChapters.contains({h.bookId, h.chapter}))
                continue;
            const QString text = extractPassageText(h.bookId, h.chapter, h.start, h.end);
            if (text.isEmpty())
                continue;
            seenSemChapters.insert({h.bookId, h.chapter});
            FusedPassage fp;
            fp.bookId = h.bookId;
            fp.chapter = h.chapter;
            fp.start = h.start;
            fp.end = h.end;
            fp.text = text;
            fp.hasSemantic = true;
            fp.semRank = semRank++;
            fp.semScore = std::isfinite(h.score) ? h.score : 0.0;
            fused.append(std::move(fp));
            if (semRank >= askCount)
                break;
        }
    }

    // 2. Always run read-only FTS5 + BM25 lexical search for true RRF fusion.
    {
        QSqlDatabase idxDb;
        const bool indexReady = m_roIndex.ensureOpen(resolvedIndexPath(), &idxDb);
        const QHash<int, QPair<qint64, QString>> indexedMap =
            indexReady ? LibraryReadStore::readIndexedMap(idxDb) : QHash<int, QPair<qint64, QString>>{};

        QList<QPair<int, int>> candidates =
            indexedMap.isEmpty() ? QList<QPair<int, int>>{}
                                 : LibraryReadStore::findCandidateChapters(idxDb, trimmed, limit, bookId, allowedBooks);
        QSet<QPair<int, int>> seenCand(candidates.cbegin(), candidates.cend());
        for (const FusedPassage &fp : std::as_const(fused)) {
            if (candidates.size() >= 32)
                break;
            if (allowedBooks.contains(fp.bookId) && !seenCand.contains({fp.bookId, fp.chapter})) {
                seenCand.insert({fp.bookId, fp.chapter});
                candidates.append({fp.bookId, fp.chapter});
            }
        }

        struct CandidatePassage {
            int bookId = 0;
            PassageIndex::Passage passage;
        };
        QList<CandidatePassage> pool;
        QList<PassageIndex::Passage> bm25Input;

        auto appendChaptersFor = [&](int bId, const QList<int> &chaptersToRead) {
            LibraryReadStore::readBookChapters(
                idxDb, indexReady, indexedMap, bookRecord(bId), chaptersToRead, [&](int ch, const QString &text) {
                    if (text.trimmed().isEmpty())
                        return;
                    for (const PassageIndex::Passage &psg : PassageIndex::split(ch, text, 1100)) {
                        pool.append({bId, psg});
                        bm25Input.append(psg);
                    }
                });
        };

        if (!candidates.isEmpty()) {
            QHash<int, QList<int>> byBook;
            const int maxCand = qMin(int(candidates.size()), 24);
            for (int i = 0; i < maxCand; ++i)
                byBook[candidates[i].first].append(candidates[i].second);
            for (auto it = byBook.cbegin(); it != byBook.cend(); ++it)
                appendChaptersFor(it.key(), it.value());
        } else if (allowedBooks.size() <= 8) {
            for (int allowedId : std::as_const(allowedBooks))
                appendChaptersFor(allowedId, {});
        }

        if (!bm25Input.isEmpty()) {
            QList<PassageIndex::Passage> tagged = bm25Input;
            for (int i = 0; i < tagged.size(); ++i)
                tagged[i].chapter = i;
            const QList<PassageIndex::Hit> bmHits = PassageIndex::byWords(tagged, trimmed, qMax(24, limit * 4));
            QSet<QPair<int, int>> seenLexChapters;
            int lexRank = 0;
            for (const PassageIndex::Hit &h : bmHits) {
                const int poolIdx = h.passage.chapter;
                if (poolIdx < 0 || poolIdx >= pool.size())
                    continue;
                const CandidatePassage &cp = pool[poolIdx];
                if (!singleBookScope && seenLexChapters.contains({cp.bookId, cp.passage.chapter}))
                    continue;
                seenLexChapters.insert({cp.bookId, cp.passage.chapter});
                const double bmScore = std::isfinite(h.lexical) && h.lexical > 0.0
                                           ? h.lexical
                                           : (std::isfinite(h.score) ? h.score : 0.0);
                int mergeIdx = -1;
                for (int i = 0; i < fused.size(); ++i) {
                    const FusedPassage &ex = fused[i];
                    if (ex.bookId != cp.bookId || ex.chapter != cp.passage.chapter)
                        continue;
                    const bool overlaps = (cp.passage.start < ex.end && cp.passage.end > ex.start) ||
                                          (ex.start == cp.passage.start && ex.end == cp.passage.end);
                    if (!singleBookScope || overlaps) {
                        mergeIdx = i;
                        break;
                    }
                }
                if (mergeIdx >= 0) {
                    if (!fused[mergeIdx].hasLexical) {
                        fused[mergeIdx].hasLexical = true;
                        fused[mergeIdx].lexRank = lexRank;
                        fused[mergeIdx].lexScore = bmScore;
                    }
                } else {
                    FusedPassage fp;
                    fp.bookId = cp.bookId;
                    fp.chapter = cp.passage.chapter;
                    fp.start = cp.passage.start;
                    fp.end = cp.passage.end;
                    fp.text = cp.passage.text;
                    fp.hasLexical = true;
                    fp.lexRank = lexRank;
                    fp.lexScore = bmScore;
                    fused.append(std::move(fp));
                }
                ++lexRank;
            }
        }
    }

    // 3. Reciprocal Rank Fusion (RRF) scoring and total ordering.
    constexpr double kRrfK = 60.0;
    constexpr double kWeightSem = 1.0;
    constexpr double kWeightLex = 0.7;
    for (FusedPassage &fp : fused) {
        double rrf = 0.0;
        if (fp.hasSemantic && fp.semRank >= 0)
            rrf += kWeightSem / (kRrfK + double(fp.semRank + 1));
        if (fp.hasLexical && fp.lexRank >= 0)
            rrf += kWeightLex / (kRrfK + double(fp.lexRank + 1));
        fp.rrfScore = std::isfinite(rrf) ? rrf : 0.0;
    }

    std::sort(fused.begin(), fused.end(), [](const FusedPassage &a, const FusedPassage &b) {
        if (a.rrfScore != b.rrfScore)
            return a.rrfScore > b.rrfScore;
        if (a.semScore != b.semScore)
            return a.semScore > b.semScore;
        if (a.lexScore != b.lexScore)
            return a.lexScore > b.lexScore;
        if (a.bookId != b.bookId)
            return a.bookId < b.bookId;
        if (a.chapter != b.chapter)
            return a.chapter < b.chapter;
        if (a.start != b.start)
            return a.start < b.start;
        return a.end < b.end;
    });

    bool usedSemantic = false;
    bool usedLexical = false;
    QJsonArray passagesJson;
    for (const FusedPassage &p : std::as_const(fused)) {
        if (passagesJson.size() >= limit)
            break;
        const BookRecord rec = bookRecord(p.bookId);
        if (!rec.visible())
            continue;
        const bool isPdf = rec.format.compare(QLatin1String("pdf"), Qt::CaseInsensitive) == 0;
        const QString matchKind = (p.hasSemantic && p.hasLexical) ? QStringLiteral("hybrid")
                                  : p.hasSemantic                 ? QStringLiteral("semantic")
                                                                  : QStringLiteral("lexical");
        usedSemantic = usedSemantic || p.hasSemantic;
        usedLexical = usedLexical || p.hasLexical;
        const double displayScore = (p.hasSemantic && p.hasLexical) ? p.rrfScore
                                    : p.hasSemantic                 ? p.semScore
                                                                    : p.lexScore;
        passagesJson.append(QJsonObject{
            {QStringLiteral("book_id"), rec.id},
            {QStringLiteral("title"), rec.title},
            {QStringLiteral("author"), rec.author},
            {QStringLiteral("format"), rec.format},
            {QStringLiteral("chapter"), p.chapter},
            {QStringLiteral("page"), isPdf ? QJsonValue(p.chapter + 1) : QJsonValue(QJsonValue::Null)},
            {QStringLiteral("start"), double(p.start)},
            {QStringLiteral("end"), double(p.end)},
            {QStringLiteral("text"), p.text},
            {QStringLiteral("score"), std::round(displayScore * 10000.0) / 10000.0},
            {QStringLiteral("match"), matchKind},
        });
    }

    if (hadContentOut)
        *hadContentOut = true;

    const QString mode = (usedSemantic && usedLexical) ? QStringLiteral("hybrid")
                         : usedSemantic                ? QStringLiteral("semantic")
                                                       : QStringLiteral("lexical");

    return QJsonObject{{QStringLiteral("query"), trimmed},
                       {QStringLiteral("mode"), mode},
                       {QStringLiteral("count"), int(passagesJson.size())},
                       {QStringLiteral("passages"), passagesJson}};
}

QJsonObject LibraryQueryService::bookOutline(int bookId, QString *errorOut) const {
    if (!hasLibraryData() || bookId <= 0) {
        if (errorOut)
            *errorOut = QStringLiteral("Book %1 not found in the library.").arg(bookId);
        return {};
    }
    const BookRecord rec = bookRecord(bookId);
    if (!rec.visible()) {
        if (errorOut)
            *errorOut = QStringLiteral("Book %1 not found in the library.").arg(bookId);
        return {};
    }
    return LibraryReadStore::buildBookOutline(rec, collectionsForBook(rec.id), errorOut);
}

LibraryQueryService::ReadPassageResult LibraryQueryService::readPassage(const ReadPassageRequest &req) const {
    if (!hasLibraryData()) {
        ReadPassageResult res;
        res.error = QStringLiteral("Library is not available.");
        return res;
    }
    return LibraryReadStore::readBookPassage(bookRecord(req.bookId), req, McpProtocol::kMinReadMaxChars,
                                             McpProtocol::kHardCapReadMaxChars);
}

QList<LibraryReadStore::AnnotationRow> LibraryQueryService::queryAnnotations(int bookId, const QString &query,
                                                                             int limit, QString *errorOut) const {
    QSqlDatabase db = activeLibraryDb();
    if (!db.isOpen()) {
        if (errorOut)
            *errorOut = QStringLiteral("Library is not available.");
        return {};
    }
    if (!m_library)
        Q_ASSERT(db.connectOptions().contains(QLatin1String("QSQLITE_OPEN_READONLY")));

    if (bookId > 0) {
        const BookRecord rec = bookRecord(bookId);
        if (!rec.visible()) {
            if (errorOut)
                *errorOut = QStringLiteral("Book %1 not found in the library.").arg(bookId);
            return {};
        }
        return LibraryReadStore::listBookAnnotations(db, rec, query, limit);
    }
    return LibraryReadStore::searchAnnotations(db, query, limit);
}

QJsonObject LibraryQueryService::listMarks(int bookId, const QString &query, int limit, QString *errorOut) const {
    QString err;
    const QList<LibraryReadStore::AnnotationRow> rows = queryAnnotations(bookId, query, limit, &err);
    if (!err.isEmpty()) {
        if (errorOut)
            *errorOut = err;
        return {};
    }
    QJsonArray arr;
    for (const LibraryReadStore::AnnotationRow &row : rows)
        arr.append(annotationRowToJson(row));

    if (bookId > 0) {
        const BookRecord rec = bookRecord(bookId);
        return QJsonObject{
            {QStringLiteral("book_id"), rec.id},
            {QStringLiteral("book_title"), rec.title},
            {QStringLiteral("count"), int(arr.size())},
            {QStringLiteral("marks"), arr},
        };
    }
    return QJsonObject{{QStringLiteral("count"), int(arr.size())}, {QStringLiteral("marks"), arr}};
}

QString LibraryQueryService::formatMarksMarkdown(int bookId,
                                                 const QString &query,
                                                 int limit,
                                                 QString *errorOut,
                                                 int *markCountOut) const {
    QString err;
    const QList<LibraryReadStore::AnnotationRow> rows = queryAnnotations(bookId, query, limit, &err);
    if (!err.isEmpty()) {
        if (errorOut)
            *errorOut = err;
        if (markCountOut)
            *markCountOut = 0;
        return {};
    }
    if (markCountOut)
        *markCountOut = int(rows.size());
    if (rows.isEmpty())
        return {};
    if (bookId > 0) {
        const BookRecord rec = bookRecord(bookId);
        return LibraryReadStore::formatAnnotationsMarkdown(rec.title, rec.author, rows, false);
    }
    return LibraryReadStore::formatGroupedAnnotationsMarkdown(rows, false);
}
