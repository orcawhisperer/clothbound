#include "library/libraryindex.h"

#include "formats/epubbook.h"
#include "formats/pdfbook.h"
#include "formats/tsanhandoff.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMetaObject>
#include <QPair>
#include <QRegularExpression>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QThread>
#include <QUuid>
#include <functional>
#include <mutex>
#ifdef Q_OS_UNIX
#include <sys/stat.h>
#endif

namespace {
QString defaultPath() {
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/index.sqlite");
}

void applyPragmas(QSqlDatabase &db) {
    QSqlQuery pragma(db);
    // Set busy_timeout first so WAL configuration and concurrent writes wait
    // instead of failing immediately with SQLITE_BUSY.
    pragma.exec(QStringLiteral("PRAGMA busy_timeout = 4000"));
    pragma.exec(QStringLiteral("PRAGMA journal_mode = WAL"));
    pragma.exec(QStringLiteral("PRAGMA synchronous = NORMAL"));
    pragma.exec(QStringLiteral("PRAGMA temp_store = MEMORY"));
    pragma.exec(QStringLiteral("PRAGMA cache_size = -16000"));
    pragma.exec(QStringLiteral("PRAGMA mmap_size = 67108864"));
}

// RAII SQLite write-transaction guard using BEGIN IMMEDIATE so concurrent
// connections serialize cleanly without read->write upgrade deadlocks and
// commit/rollback is balanced on every exit path.
class ScopedTransaction {
public:
    explicit ScopedTransaction(QSqlDatabase &db) : m_db(db) {
        QSqlQuery q(m_db);
        m_active = q.exec(QStringLiteral("BEGIN IMMEDIATE"));
    }
    ScopedTransaction(const ScopedTransaction &) = delete;
    ScopedTransaction &operator=(const ScopedTransaction &) = delete;
    bool isActive() const { return m_active; }
    bool commit() {
        Q_ASSERT(m_active);
        m_active = false;
        QSqlQuery q(m_db);
        if (q.exec(QStringLiteral("COMMIT")))
            return true;
        QSqlQuery rb(m_db);
        rb.exec(QStringLiteral("ROLLBACK"));
        return false;
    }
    void rollback() {
        if (!m_active)
            return;
        m_active = false;
        QSqlQuery rb(m_db);
        rb.exec(QStringLiteral("ROLLBACK"));
    }
    ~ScopedTransaction() {
        rollback();
        Q_ASSERT(!m_active);
    }

private:
    QSqlDatabase &m_db;
    bool m_active = false;
};

// One connection per thread and purpose, closed when done.
struct Connection {
    QString name;
    QSqlDatabase db;
    explicit Connection(const QString &path) : name(QUuid::createUuid().toString()) {
        QDir().mkpath(QFileInfo(path).absolutePath());
        db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
        db.setDatabaseName(path);
        if (db.open())
            applyPragmas(db);
    }
    ~Connection() {
        db.close();
        db = QSqlDatabase();
        QSqlDatabase::removeDatabase(name);
    }
};

bool createSchema(QSqlDatabase &db) {
    QSqlQuery q(db);
    if (!q.exec(QStringLiteral("CREATE VIRTUAL TABLE IF NOT EXISTS chapter_text USING fts5("
                               "body, book UNINDEXED, chapter UNINDEXED, tokenize = 'unicode61 remove_diacritics 2')")) ||
        !q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS indexed (book INTEGER PRIMARY KEY, mtime INTEGER NOT NULL, "
                               "path TEXT NOT NULL)")) ||
        !q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS chapter_rows (book INTEGER NOT NULL, chapter INTEGER NOT NULL, "
                               "fts_rowid INTEGER NOT NULL, PRIMARY KEY (book, chapter))"))) {
        return false;
    }
    // One-time backfill for pre-existing index.sqlite databases created before
    // chapter_rows existed, giving O(log N) indexed deletes and passage lookups.
    QSqlQuery hasRows(db);
    QSqlQuery hasIndexed(db);
    if (hasRows.exec(QStringLiteral("SELECT 1 FROM chapter_rows LIMIT 1")) && !hasRows.next() &&
        hasIndexed.exec(QStringLiteral("SELECT 1 FROM indexed LIMIT 1")) && hasIndexed.next()) {
        ScopedTransaction tx(db);
        if (tx.isActive()) {
            QSqlQuery backfill(db);
            if (backfill.exec(QStringLiteral("INSERT OR REPLACE INTO chapter_rows (book, chapter, fts_rowid) "
                                             "SELECT book, chapter, rowid FROM chapter_text"))) {
                tx.commit();
            }
        }
    }
    return true;
}

bool deleteBookChapters(QSqlDatabase &db, int bookId) {
    QSqlQuery check(db);
    check.prepare(QStringLiteral("SELECT 1 FROM chapter_rows WHERE book = ? LIMIT 1"));
    check.addBindValue(bookId);
    if (!check.exec())
        return false;
    if (check.next()) {
        QSqlQuery delFts(db);
        delFts.prepare(QStringLiteral(
            "DELETE FROM chapter_text WHERE rowid IN (SELECT fts_rowid FROM chapter_rows WHERE book = ?)"));
        delFts.addBindValue(bookId);
        if (!delFts.exec())
            return false;
        QSqlQuery delMap(db);
        delMap.prepare(QStringLiteral("DELETE FROM chapter_rows WHERE book = ?"));
        delMap.addBindValue(bookId);
        return delMap.exec();
    }
    // Fallback for legacy or manually inserted rows without chapter_rows entries.
    QSqlQuery delFts(db);
    delFts.prepare(QStringLiteral("DELETE FROM chapter_text WHERE book = ?"));
    delFts.addBindValue(bookId);
    return delFts.exec();
}
bool indexBookIntoDb(QSqlDatabase &db, const LibraryIndex::Source &book, const QStringList &chapters,
                     const std::function<bool()> &isCancelled, const std::function<bool()> &canCommit) {
    if (isCancelled() || !db.isOpen() || !createSchema(db))
        return false;
    ScopedTransaction tx(db);
    if (!tx.isActive())
        return false;
    // Re-check removal/cancellation INSIDE BEGIN IMMEDIATE so any concurrent
    // GUI-thread removal that committed before our write lock prevents zombie inserts.
    if (isCancelled() || (canCommit && !canCommit()))
        return false;
    if (!deleteBookChapters(db, book.id))
        return false;
    QSqlQuery insFts(db);
    insFts.prepare(QStringLiteral("INSERT INTO chapter_text (body, book, chapter) VALUES (?, ?, ?)"));
    QSqlQuery insMap(db);
    insMap.prepare(QStringLiteral("INSERT OR REPLACE INTO chapter_rows (book, chapter, fts_rowid) VALUES (?, ?, ?)"));
    for (int i = 0; i < chapters.size(); ++i) {
        if (isCancelled())
            return false;
        if (chapters[i].trimmed().isEmpty())
            continue;
        insFts.bindValue(0, chapters[i]);
        insFts.bindValue(1, book.id);
        insFts.bindValue(2, i);
        if (!insFts.exec())
            return false;
        const qint64 rowId = insFts.lastInsertId().toLongLong();
        insMap.bindValue(0, book.id);
        insMap.bindValue(1, i);
        insMap.bindValue(2, rowId);
        if (!insMap.exec())
            return false;
    }
    QSqlQuery insIdx(db);
    insIdx.prepare(QStringLiteral("INSERT OR REPLACE INTO indexed (book, mtime, path) VALUES (?, ?, ?)"));
    insIdx.bindValue(0, book.id);
    insIdx.bindValue(1, book.mtime);
    insIdx.bindValue(2, book.path);
    if (isCancelled() || (canCommit && !canCommit()) || !insIdx.exec())
        return false;
    return tx.commit();
}

bool extractChapters(const LibraryIndex::Source &book, QStringList &chapters, const std::function<bool()> &isCancelled) {
    if (isCancelled())
        return false;
    if (book.format.compare(QLatin1String("pdf"), Qt::CaseInsensitive) == 0) {
        PdfBook pdf(book.path);
        if (!pdf.open())
            return false;
        for (int page = 0; page < pdf.pageCount() && !isCancelled(); ++page)
            chapters.append(pdf.pageText(page));
    } else {
        EpubBook epub(book.path);
        if (!epub.open())
            return false;
        for (int chapter = 0; chapter < int(epub.spine().size()) && !isCancelled(); ++chapter)
            chapters.append(epub.chapterText(chapter));
    }
    return !isCancelled();
}
}  // namespace

struct LibraryIndex::WorkerState {
    // Persistent worker-affine connection (touched ONLY on the 1-thread m_pool).
    QString connName = QStringLiteral("libraryindex-worker-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
    QSqlDatabase db;
    QString openPath;
    bool hasFileId = false;
    quint64 openDev = 0;
    quint64 openIno = 0;

    // Cross-thread removal/freshness fence checked inside BEGIN IMMEDIATE.
    std::mutex guardMutex;
    QHash<int, QPair<qint64, QString>> allowedBooks;

    bool ensureWorkerDb(const QString &path) {
        if (path.isEmpty())
            return false;
        bool needReopen = !db.isOpen() || openPath != path;
#ifdef Q_OS_UNIX
        if (!needReopen) {
            struct stat st {};
            if (::stat(QFile::encodeName(path).constData(), &st) != 0 || !hasFileId ||
                quint64(st.st_dev) != openDev || quint64(st.st_ino) != openIno) {
                needReopen = true;
            }
        }
#else
        if (!needReopen && !QFileInfo::exists(path))
            needReopen = true;
#endif
        if (!needReopen)
            return true;

        closeWorkerDb();
        QDir().mkpath(QFileInfo(path).absolutePath());
        db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connName);
        db.setDatabaseName(path);
        if (!db.open()) {
            closeWorkerDb();
            return false;
        }
        applyPragmas(db);
        if (!createSchema(db)) {
            closeWorkerDb();
            return false;
        }
        openPath = path;
        hasFileId = false;
#ifdef Q_OS_UNIX
        struct stat st {};
        if (::stat(QFile::encodeName(path).constData(), &st) == 0) {
            openDev = quint64(st.st_dev);
            openIno = quint64(st.st_ino);
            hasFileId = true;
        }
#endif
        return true;
    }

    void closeWorkerDb() {
        if (db.isOpen())
            db.close();
        db = QSqlDatabase();
        if (QSqlDatabase::contains(connName))
            QSqlDatabase::removeDatabase(connName);
        openPath.clear();
        hasFileId = false;
        openDev = 0;
        openIno = 0;
    }

    bool isBookAllowed(const LibraryIndex::Source &book) {
        std::lock_guard<std::mutex> lock(guardMutex);
        const auto it = allowedBooks.constFind(book.id);
        return it != allowedBooks.cend() && it->first == book.mtime && it->second == book.path;
    }
};

LibraryIndex::LibraryIndex(const QString &path, QObject *parent)
    : QObject(parent),
      m_path(path.isEmpty() ? defaultPath() : path),
      m_cancel(std::make_shared<std::atomic<bool>>(false)),
      m_activeTaskCancel(std::make_shared<std::atomic<bool>>(false)),
      m_worker(std::make_shared<WorkerState>()) {
    m_pool.setMaxThreadCount(1);
    // Keep the single index worker thread alive so the persistent worker
    // QSqlDatabase connection stays strictly thread-affine.
    m_pool.setExpiryTimeout(-1);
    QDir().mkpath(QFileInfo(m_path).absolutePath());
    m_connection = QStringLiteral("libraryindex-") + QUuid::createUuid().toString();
    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connection);
    db.setDatabaseName(m_path);
    // Without FTS5 in SQLite, search across books says it isn't available
    // rather than quietly finding nothing.
    if (db.open()) {
        applyPragmas(db);
        m_available = createSchema(db);
    }
}

LibraryIndex::~LibraryIndex() {
    cancel();
    const auto worker = m_worker;
    Clothbound::startPoolTask(&m_pool, [worker] { worker->closeWorkerDb(); });
    m_pool.waitForDone();
    {
        QSqlDatabase db = QSqlDatabase::database(m_connection, false);
        db.close();
    }
    QSqlDatabase::removeDatabase(m_connection);
}

bool LibraryIndex::ensureDatabase() const {
    Q_ASSERT(QThread::currentThread() == thread());
    if (m_path.isEmpty())
        return m_available;
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (m_available && db.isOpen() && QFileInfo::exists(m_path))
        return true;
    // Self-heal if ~/.cache/clothbound (and index.sqlite) was deleted while running:
    // reopen a fresh file instead of remaining attached to an unlinked inode.
    if (db.isOpen())
        db.close();
    QDir().mkpath(QFileInfo(m_path).absolutePath());
    if (!db.isValid())
        db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connection);
    db.setDatabaseName(m_path);
    m_available = false;
    if (db.open()) {
        applyPragmas(db);
        m_available = createSchema(db);
    }
    return m_available;
}

int LibraryIndex::bookCount() const {
    Q_ASSERT(QThread::currentThread() == thread());
    if (!ensureDatabase())
        return 0;
    QSqlQuery q(QSqlDatabase::database(m_connection));
    return q.exec(QStringLiteral("SELECT count(*) FROM indexed")) && q.next() ? q.value(0).toInt() : 0;
}

double LibraryIndex::megabytes() const {
    qint64 bytes = 0;
    for (const QString &suffix : {QString(), QStringLiteral("-wal")})
        bytes += QFileInfo(m_path + suffix).size();
    return bytes / (1024.0 * 1024.0);
}

QString LibraryIndex::matchExpression(const QString &query) {
    static const QRegularExpression words(QStringLiteral("[\\p{L}\\p{N}][\\p{L}\\p{N}\\p{M}'’]*"));
    QStringList terms;
    auto it = words.globalMatch(query);
    while (it.hasNext())
        terms.append(it.next().captured(0).replace(QLatin1Char('"'), QString()));
    if (terms.isEmpty())
        return {};
    QStringList quoted;
    for (int i = 0; i < terms.size(); ++i)
        quoted.append(QLatin1Char('"') + terms[i] + QLatin1Char('"') + (i == terms.size() - 1 ? QStringLiteral("*") : QString()));
    return quoted.join(QLatin1Char(' '));
}

bool LibraryIndex::indexBook(const QString &databasePath, const Source &book, const std::atomic<bool> *cancel) {
    const auto isCancelled = [cancel] { return cancel && cancel->load(std::memory_order_relaxed); };
    QStringList chapters;
    if (!extractChapters(book, chapters, isCancelled))
        return false;
    Connection c(databasePath);
    return indexBookIntoDb(c.db, book, chapters, isCancelled, {});
}

void LibraryIndex::update(const QList<Source> &books) {
    Q_ASSERT(QThread::currentThread() == thread());
    Q_ASSERT(m_queueHead >= 0 && m_queueHead <= m_queue.size());
    if (!ensureDatabase())
        return;
    m_last = books;

    // Publish authoritative allowed book state BEFORE deleting removed rows so
    // any in-flight worker checking inside BEGIN IMMEDIATE cannot commit a zombie.
    // Also record any previously-allowed or currently-active book IDs dropped
    // from `books` so we still acquire BEGIN IMMEDIATE and purge them even if a
    // worker passed canCommit() right before this swap and committed afterward.
    QSet<int> listed;
    listed.reserve(books.size());
    QSet<int> removedIdSet;
    {
        QHash<int, QPair<qint64, QString>> allowed;
        allowed.reserve(books.size());
        for (const Source &book : books) {
            listed.insert(book.id);
            allowed.insert(book.id, {book.mtime, book.path});
        }
        std::lock_guard<std::mutex> lock(m_worker->guardMutex);
        for (auto it = m_worker->allowedBooks.cbegin(); it != m_worker->allowedBooks.cend(); ++it) {
            if (!listed.contains(it.key()))
                removedIdSet.insert(it.key());
        }
        m_worker->allowedBooks = std::move(allowed);
    }
    if (m_activeBookId > 0 && !listed.contains(m_activeBookId))
        removedIdSet.insert(m_activeBookId);

    // If a non-blocking rebuild wipe is still in flight on the worker pool,
    // wait for it to finish; its completion callback will re-invoke update(m_last).
    if (m_rebuilding) {
        m_total = int(m_last.size());
        emit progressChanged();
        return;
    }

    // Cancel the active worker immediately if its book was removed or changed.
    if (m_indexing && m_activeBookId > 0) {
        bool activeStillValid = false;
        for (const Source &book : books) {
            if (book.id == m_activeBookId) {
                activeStillValid = (book.mtime == m_activeMtime && book.path == m_activePath);
                break;
            }
        }
        if (!activeStillValid && m_activeTaskCancel)
            m_activeTaskCancel->store(true, std::memory_order_release);
    }

    // Prune any queued books that are no longer in `books` (or whose metadata changed).
    if (m_queueHead < m_queue.size()) {
        QHash<int, QPair<qint64, QString>> freshById;
        freshById.reserve(books.size());
        for (const Source &book : books)
            freshById.insert(book.id, {book.mtime, book.path});
        QList<Source> filtered;
        filtered.reserve(m_queue.size() - m_queueHead);
        QSet<int> keptIds;
        keptIds.reserve(m_queue.size() - m_queueHead);
        for (qsizetype i = m_queueHead; i < m_queue.size(); ++i) {
            const Source &queued = m_queue[i];
            const auto it = freshById.constFind(queued.id);
            if (it != freshById.cend() && it->first == queued.mtime && it->second == queued.path) {
                filtered.append(queued);
                keptIds.insert(queued.id);
            }
        }
        m_queue = std::move(filtered);
        m_queueHead = 0;
        m_queuedIds = std::move(keptIds);
    }

    QSqlDatabase db = QSqlDatabase::database(m_connection);
    QHash<int, QPair<qint64, QString>> have;
    {
        QSqlQuery q(db);
        if (!q.exec(QStringLiteral("SELECT book, mtime, path FROM indexed")))
            return;
        while (q.next())
            have.insert(q.value(0).toInt(), {q.value(1).toLongLong(), q.value(2).toString()});
    }
    // Books gone from the library leave the index in a single batched transaction.
    // Unioning previously-allowed/active IDs guarantees BEGIN IMMEDIATE waits
    // for any worker that passed canCommit() just prior to our guard swap and
    // deletes its freshly committed rows immediately.
    for (auto it = have.cbegin(); it != have.cend(); ++it) {
        if (!listed.contains(it.key()))
            removedIdSet.insert(it.key());
    }
    if (!removedIdSet.isEmpty()) {
        ScopedTransaction tx(db);
        if (tx.isActive()) {
            bool ok = true;
            QSqlQuery delIndexed(db);
            delIndexed.prepare(QStringLiteral("DELETE FROM indexed WHERE book = ?"));
            for (const int removedId : std::as_const(removedIdSet)) {
                if (!deleteBookChapters(db, removedId)) {
                    ok = false;
                    break;
                }
                delIndexed.bindValue(0, removedId);
                if (!delIndexed.exec()) {
                    ok = false;
                    break;
                }
            }
            if (ok)
                tx.commit();
        }
    }
    // New or changed books join the queue in O(1) per book.
    for (const Source &book : books) {
        const auto found = have.constFind(book.id);
        const bool fresh = found != have.cend() && found->first == book.mtime && found->second == book.path;
        const bool inFlight =
            m_indexing && m_activeBookId == book.id && m_activeMtime == book.mtime && m_activePath == book.path &&
            m_activeTaskCancel && !m_activeTaskCancel->load(std::memory_order_acquire);
        if (!fresh && !m_queuedIds.contains(book.id) && !inFlight) {
            m_queue.append(book);
            m_queuedIds.insert(book.id);
        }
    }
    Q_ASSERT(m_queueHead >= 0 && m_queueHead <= m_queue.size());
    const int remaining = int(m_queue.size() - m_queueHead);
    if (!m_indexing && remaining > 0) {
        m_done = 0;
        m_total = remaining;
        m_indexing = true;
        ++m_generation;
        m_cancel = std::make_shared<std::atomic<bool>>(false);
        emit progressChanged();
        next();
    } else if (m_indexing) {
        m_total = m_done + remaining + (m_activeBookId > 0 ? 1 : 0);
        emit progressChanged();
    } else {
        emit progressChanged();
    }
}

void LibraryIndex::next() {
    Q_ASSERT(QThread::currentThread() == thread());
    Q_ASSERT(m_queueHead >= 0 && m_queueHead <= m_queue.size());
    if (m_queueHead >= m_queue.size() || !m_cancel || m_cancel->load(std::memory_order_acquire)) {
        m_queue.clear();
        m_queuedIds.clear();
        m_queueHead = 0;
        m_activeBookId = 0;
        m_activeMtime = 0;
        m_activePath.clear();
        m_indexing = false;
        emit progressChanged();
        return;
    }
    const Source book = m_queue[m_queueHead++];
    m_queuedIds.remove(book.id);
    if (m_queueHead >= m_queue.size()) {
        m_queue.clear();
        m_queueHead = 0;
    }
    Q_ASSERT(m_queueHead >= 0 && m_queueHead <= m_queue.size());
    m_activeBookId = book.id;
    m_activeMtime = book.mtime;
    m_activePath = book.path;
    m_activeTaskCancel = std::make_shared<std::atomic<bool>>(false);

    const QString path = m_path;
    const auto cancelToken = m_cancel;
    const auto taskCancel = m_activeTaskCancel;
    const auto worker = m_worker;
    const quint64 gen = m_generation;
    Clothbound::startPoolTask(&m_pool, [this, path, book, cancelToken, taskCancel, worker, gen] {
        // Gently: one book at a time, at low priority, never in the reader's way.
        QThread::currentThread()->setPriority(QThread::LowPriority);
        auto isCancelled = [&] {
            return cancelToken->load(std::memory_order_acquire) || taskCancel->load(std::memory_order_acquire);
        };
        if (!isCancelled() && worker->isBookAllowed(book)) {
            QStringList chapters;
            if (extractChapters(book, chapters, isCancelled) && worker->ensureWorkerDb(path)) {
                indexBookIntoDb(worker->db, book, chapters, isCancelled,
                                [&] { return worker->isBookAllowed(book); });
            }
        }
        QMetaObject::invokeMethod(
            this,
            [this, gen, cancelToken] {
                if (gen != m_generation || cancelToken->load(std::memory_order_acquire))
                    return;
                m_activeBookId = 0;
                m_activeMtime = 0;
                m_activePath.clear();
                ++m_done;
                emit progressChanged();
                next();
            },
            Qt::QueuedConnection);
    });
}

void LibraryIndex::cancel() {
    Q_ASSERT(QThread::currentThread() == thread());
    ++m_generation;
    if (m_cancel)
        m_cancel->store(true, std::memory_order_release);
    if (m_activeTaskCancel)
        m_activeTaskCancel->store(true, std::memory_order_release);
    m_cancel = std::make_shared<std::atomic<bool>>(false);
    m_activeTaskCancel = std::make_shared<std::atomic<bool>>(false);
    m_rebuilding = false;
    m_queue.clear();
    m_queuedIds.clear();
    m_queueHead = 0;
    m_activeBookId = 0;
    m_activeMtime = 0;
    m_activePath.clear();
    if (m_indexing) {
        m_indexing = false;
        emit progressChanged();
    }
}

void LibraryIndex::rebuild() {
    Q_ASSERT(QThread::currentThread() == thread());
    if (!ensureDatabase())
        return;
    cancel();
    // Run the wipe asynchronously on the dedicated 1-thread pool so it is
    // strictly ordered after any cancelled in-flight worker without ever
    // blocking the GUI thread in waitForDone().
    m_rebuilding = true;
    m_indexing = true;
    m_done = 0;
    m_total = int(m_last.size());
    ++m_generation;
    m_cancel = std::make_shared<std::atomic<bool>>(false);
    emit progressChanged();

    const QString path = m_path;
    const quint64 gen = m_generation;
    const auto cancelToken = m_cancel;
    const auto worker = m_worker;
    Clothbound::startPoolTask(&m_pool, [this, path, gen, cancelToken, worker] {
        if (!cancelToken->load(std::memory_order_acquire) && worker->ensureWorkerDb(path)) {
            ScopedTransaction tx(worker->db);
            if (tx.isActive()) {
                QSqlQuery q(worker->db);
                const bool ok = q.exec(QStringLiteral("DELETE FROM chapter_text")) &&
                                q.exec(QStringLiteral("DELETE FROM chapter_rows")) &&
                                q.exec(QStringLiteral("DELETE FROM indexed"));
                if (ok)
                    tx.commit();
            }
        }
        QMetaObject::invokeMethod(
            this,
            [this, gen, cancelToken] {
                if (gen != m_generation || cancelToken->load(std::memory_order_acquire))
                    return;
                m_rebuilding = false;
                m_indexing = false;
                update(m_last);
            },
            Qt::QueuedConnection);
    });
}

QVariantList LibraryIndex::search(const QString &query, int limit, int bookId) const {
    Q_ASSERT(QThread::currentThread() == thread());
    QVariantList results;
    const QString match = matchExpression(query);
    if (!ensureDatabase() || match.isEmpty())
        return results;
    QSqlQuery q(QSqlDatabase::database(m_connection));
    if (bookId > 0) {
        q.prepare(QStringLiteral("SELECT book, chapter, snippet(chapter_text, 0, '‹', '›', '…', 14), body "
                                 "FROM chapter_text WHERE chapter_text MATCH ? AND book = ? ORDER BY rank LIMIT ?"));
        q.addBindValue(match);
        q.addBindValue(bookId);
        q.addBindValue(qMax(1, limit));
    } else {
        q.prepare(QStringLiteral("SELECT book, chapter, snippet(chapter_text, 0, '‹', '›', '…', 14), body "
                                 "FROM chapter_text WHERE chapter_text MATCH ? ORDER BY rank LIMIT ?"));
        q.addBindValue(match);
        q.addBindValue(qMax(1, limit));
    }
    if (!q.exec())
        return results;
    // The first word searched for, to find where in the chapter to open.
    static const QRegularExpression firstWord(QStringLiteral("[\\p{L}\\p{N}]+"));
    const QString first = firstWord.match(query).captured(0);
    while (q.next()) {
        const QString body = q.value(3).toString();
        qint64 offset = first.isEmpty() ? 0 : body.indexOf(first, 0, Qt::CaseInsensitive);
        if (offset < 0) {
            // Accents differ ("cafe" found "café"): look for the marked words instead.
            const QString snippet = q.value(2).toString();
            const qsizetype a = snippet.indexOf(QStringLiteral("‹")), b = snippet.indexOf(QStringLiteral("›"));
            offset = a >= 0 && b > a ? qMax<qint64>(0, body.indexOf(snippet.mid(a + 1, b - a - 1), 0, Qt::CaseInsensitive)) : 0;
        }
        results.append(QVariantMap{{"bookId", q.value(0).toInt()},
                                   {"chapter", q.value(1).toInt()},
                                   {"offset", double(offset)},
                                   {"snippet", q.value(2).toString().simplified()}});
    }
    return results;
}

QString LibraryIndex::passage(int bookId, int chapter, qint64 start, qint64 end) const {
    Q_ASSERT(QThread::currentThread() == thread());
    if (!ensureDatabase() || end <= start)
        return {};
    QSqlDatabase db = QSqlDatabase::database(m_connection);
    // Indexed O(log N) lookup via chapter_rows -> FTS5 rowid B-tree lookup.
    {
        QSqlQuery rowQ(db);
        rowQ.prepare(QStringLiteral("SELECT fts_rowid FROM chapter_rows WHERE book = ? AND chapter = ?"));
        rowQ.addBindValue(bookId);
        rowQ.addBindValue(chapter);
        if (rowQ.exec() && rowQ.next()) {
            const qint64 rowId = rowQ.value(0).toLongLong();
            QSqlQuery textQ(db);
            textQ.prepare(QStringLiteral("SELECT substr(body, ?, ?) FROM chapter_text WHERE rowid = ?"));
            textQ.addBindValue(start + 1);
            textQ.addBindValue(end - start);
            textQ.addBindValue(rowId);
            return textQ.exec() && textQ.next() ? textQ.value(0).toString().simplified() : QString();
        }
    }
    // Fallback for rows inserted directly into chapter_text without chapter_rows.
    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT substr(body, ?, ?) FROM chapter_text WHERE book = ? AND chapter = ?"));
    q.addBindValue(start + 1);
    q.addBindValue(end - start);
    q.addBindValue(bookId);
    q.addBindValue(chapter);
    return q.exec() && q.next() ? q.value(0).toString().simplified() : QString();
}
