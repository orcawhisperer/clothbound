#include "library/libraryschema.h"

#include "formats/bookname.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFileDevice>
#include <QFileInfo>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QUrl>
#include <QVariant>
#include <QtGlobal>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

namespace {
thread_local QHash<QString, int> s_savepointDepths;

void setError(QString *errorOut, const QString &message) {
    if (errorOut)
        *errorOut = message;
}

bool execChecked(QSqlQuery &query, QString *errorOut) {
    if (query.exec())
        return true;
    const QString err = query.lastError().text();
    setError(errorOut, err);
    qWarning("Library: %s", qPrintable(err));
    return false;
}
}  // namespace

LibrarySavepoint::LibrarySavepoint(QSqlDatabase database, const char *label)
    : m_db(std::move(database)),
      m_connectionName(m_db.connectionName()),
      m_name(QStringLiteral("%1_%2").arg(QLatin1String(label)).arg(s_savepointDepths.value(m_connectionName, 0) + 1)) {
    Q_ASSERT(s_savepointDepths.value(m_connectionName, 0) >= 0);
    if (!m_db.isOpen())
        return;
    QSqlQuery q(m_db);
    m_active = q.exec(QStringLiteral("SAVEPOINT ") + m_name);
    if (m_active) {
        const int nextDepth = s_savepointDepths.value(m_connectionName, 0) + 1;
        s_savepointDepths.insert(m_connectionName, nextDepth);
        Q_ASSERT(nextDepth > 0);
    } else {
        qWarning("Library: SAVEPOINT %s failed: %s", label, qPrintable(q.lastError().text()));
    }
}

bool LibrarySavepoint::commit() {
    if (!m_active)
        return false;
    const int curDepth = s_savepointDepths.value(m_connectionName, 0);
    Q_ASSERT(curDepth > 0);
    m_active = false;
    if (curDepth <= 1)
        s_savepointDepths.remove(m_connectionName);
    else
        s_savepointDepths.insert(m_connectionName, curDepth - 1);
    QSqlQuery q(m_db);
    if (q.exec(QStringLiteral("RELEASE SAVEPOINT ") + m_name))
        return true;
    qWarning("Library: RELEASE SAVEPOINT %s failed: %s", qPrintable(m_name), qPrintable(q.lastError().text()));
    QSqlQuery rb(m_db);
    rb.exec(QStringLiteral("ROLLBACK TO SAVEPOINT ") + m_name);
    rb.exec(QStringLiteral("RELEASE SAVEPOINT ") + m_name);
    return false;
}

void LibrarySavepoint::rollback() {
    if (!m_active)
        return;
    const int curDepth = s_savepointDepths.value(m_connectionName, 0);
    Q_ASSERT(curDepth > 0);
    m_active = false;
    if (curDepth <= 1)
        s_savepointDepths.remove(m_connectionName);
    else
        s_savepointDepths.insert(m_connectionName, curDepth - 1);
    QSqlQuery q(m_db);
    q.exec(QStringLiteral("ROLLBACK TO SAVEPOINT ") + m_name);
    q.exec(QStringLiteral("RELEASE SAVEPOINT ") + m_name);
}

LibrarySavepoint::~LibrarySavepoint() {
    rollback();
    Q_ASSERT(!m_active);
    Q_ASSERT(s_savepointDepths.value(m_connectionName, 0) >= 0);
}

int LibrarySavepoint::activeDepth(const QString &connectionName) {
    if (!connectionName.isEmpty())
        return s_savepointDepths.value(connectionName, 0);
    int total = 0;
    for (auto it = s_savepointDepths.cbegin(); it != s_savepointDepths.cend(); ++it)
        total += it.value();
    return total;
}

namespace LibrarySchema {

const QString &bookColumns() {
    static const QString cols = QStringLiteral(
        "id, path, format, size, mtime, title, sort_title, author, sort_author, editor, publisher, year, language, "
        "description, subjects, isbn, series, series_index, work_key, chapters, pages, length, cover, problem, "
        "added_at, opened_at, finished_at, progress, position, seconds_read, missing, hidden, loose, want_at, listened_at");
    return cols;
}

bool configureConnection(QSqlDatabase &db, bool readOnly, QString *errorOut) {
    if (!db.isOpen()) {
        setError(errorOut, db.lastError().text());
        return false;
    }
    auto execPragma = [&](const QString &sql, bool required) -> bool {
        QSqlQuery pragma(db);
        if (pragma.exec(sql))
            return true;
        if (required) {
            setError(errorOut, pragma.lastError().text());
            return false;
        }
        qWarning("Library: %s failed: %s", qPrintable(sql), qPrintable(pragma.lastError().text()));
        return true;
    };
    // Set busy_timeout first so journal_mode=WAL (when read-write) or reads
    // wait rather than failing immediately with SQLITE_BUSY.
    if (!execPragma(QStringLiteral("PRAGMA busy_timeout=3000"), true))
        return false;
    if (!readOnly) {
        if (!execPragma(QStringLiteral("PRAGMA journal_mode=WAL"), true))
            return false;
        execPragma(QStringLiteral("PRAGMA synchronous=NORMAL"), false);
        if (!execPragma(QStringLiteral("PRAGMA foreign_keys=ON"), true))
            return false;
    }
    execPragma(QStringLiteral("PRAGMA temp_store=MEMORY"), false);
    execPragma(QStringLiteral("PRAGMA cache_size=-16000"), false);
    execPragma(QStringLiteral("PRAGMA mmap_size=67108864"), false);
    if (readOnly) {
        if (!execPragma(QStringLiteral("PRAGMA query_only=ON"), true))
            return false;
    }
    return true;
}

void closeConnection(const QString &connectionName) {
    if (!QSqlDatabase::contains(connectionName))
        return;
    {
        QSqlDatabase db = QSqlDatabase::database(connectionName, false);
        if (db.isOpen())
            db.close();
    }
    QSqlDatabase::removeDatabase(connectionName);
}

bool openConnection(const QString &connectionName, const QString &dbPath, bool readOnly, QString *errorOut,
                    bool validateSchema) {
    closeConnection(connectionName);
    if (readOnly) {
        if (dbPath.isEmpty() || !QFileInfo::exists(dbPath)) {
            setError(errorOut, QCoreApplication::translate("Library", "%1 doesn't exist.").arg(dbPath));
            return false;
        }
        const QFileInfo dbInfo(dbPath);
        const QFileInfo dirInfo(dbInfo.absolutePath());
        const QFileInfo walInfo(dbPath + QStringLiteral("-wal"));
        const bool hasWalData = walInfo.exists() && walInfo.size() > 0;
        const auto writeBits = QFileDevice::WriteOwner | QFileDevice::WriteGroup | QFileDevice::WriteOther;
        const bool lockedReadOnly = ((dbInfo.permissions() & writeBits) == 0) ||
                                    ((dirInfo.permissions() & writeBits) == 0);

        auto tryOpenReadOnly = [&](const QString &target, const QString &connectOpts) -> bool {
            closeConnection(connectionName);
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
            db.setDatabaseName(target);
            db.setConnectOptions(connectOpts);
            Q_ASSERT(db.connectOptions().contains(QLatin1String("QSQLITE_OPEN_READONLY")));
            if (!db.open()) {
                setError(errorOut, db.lastError().text());
                db = QSqlDatabase();
                closeConnection(connectionName);
                return false;
            }
            if (!configureConnection(db, true, errorOut)) {
                db = QSqlDatabase();
                closeConnection(connectionName);
                return false;
            }
            QSqlQuery probe(db);
            if (!probe.exec(QStringLiteral("SELECT 1 FROM sqlite_master LIMIT 1"))) {
                setError(errorOut, probe.lastError().text());
                probe.finish();
                db = QSqlDatabase();
                closeConnection(connectionName);
                return false;
            }
            return true;
        };

        auto immutableUri = [&]() -> QString {
            return QUrl::fromLocalFile(dbInfo.absoluteFilePath()).toString(QUrl::FullyEncoded) +
                   QStringLiteral("?mode=ro&immutable=1");
        };

        bool opened = false;
        // When the DB file or its parent directory lacks write bits (e.g. 0444/0555)
        // and no non-empty -wal sidecar exists, open immutable first so even root
        // callers (CAP_DAC_OVERRIDE in CI/containers) never create -wal/-shm files.
        if (lockedReadOnly && !hasWalData) {
            opened = tryOpenReadOnly(immutableUri(), QStringLiteral("QSQLITE_OPEN_READONLY;QSQLITE_OPEN_URI"));
        }
        if (!opened) {
            opened = tryOpenReadOnly(dbPath, QStringLiteral("QSQLITE_OPEN_READONLY"));
        }
        // Fallback for WAL-mode SQLite files inside non-writable directories when
        // no non-empty -wal sidecar exists.
        if (!opened && dbInfo.isReadable() && !hasWalData) {
            setError(errorOut, QString());
            opened = tryOpenReadOnly(immutableUri(), QStringLiteral("QSQLITE_OPEN_READONLY;QSQLITE_OPEN_URI"));
        }
        if (!opened)
            return false;
        setError(errorOut, QString());

        if (validateSchema) {
            QSqlDatabase db = QSqlDatabase::database(connectionName, false);
            if (!validateReadOnly(db, errorOut)) {
                db = QSqlDatabase();
                closeConnection(connectionName);
                return false;
            }
        }
        return true;
    }

    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
    db.setDatabaseName(dbPath);
    if (!db.open()) {
        setError(errorOut, db.lastError().text());
        db = QSqlDatabase();
        closeConnection(connectionName);
        return false;
    }
    if (!configureConnection(db, false, errorOut) || !migrate(db, errorOut)) {
        db = QSqlDatabase();
        closeConnection(connectionName);
        return false;
    }
    return true;
}

int schemaVersion(const QSqlDatabase &db) {
    if (!db.isOpen())
        return 0;
    QSqlQuery q(db);
    if (q.exec(QStringLiteral("PRAGMA user_version")) && q.next())
        return q.value(0).toInt();
    return 0;
}

bool hasTable(const QSqlDatabase &db, const QString &table, bool *out, QString *errorOut) {
    Q_ASSERT(out != nullptr);
    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = ? LIMIT 1"));
    q.addBindValue(table);
    if (!q.exec()) {
        setError(errorOut, q.lastError().text());
        return false;
    }
    *out = q.next();
    return true;
}

bool hasColumn(const QSqlDatabase &db, const QString &table, const QString &column, bool *out, QString *errorOut) {
    Q_ASSERT(out != nullptr);
    static const QRegularExpression validTable(QStringLiteral("^[A-Za-z_][A-Za-z0-9_]*$"));
    if (!validTable.match(table).hasMatch()) {
        *out = false;
        setError(errorOut, QStringLiteral("Invalid SQLite table identifier: %1").arg(table));
        return false;
    }
    QSqlQuery cols(db);
    if (!cols.exec(QStringLiteral("PRAGMA table_info(%1)").arg(table))) {
        setError(errorOut, cols.lastError().text());
        return false;
    }
    *out = false;
    while (cols.next()) {
        if (cols.value(1).toString() == column) {
            *out = true;
            break;
        }
    }
    return true;
}

bool validateReadOnly(QSqlDatabase &db, QString *errorOut) {
    int version = 0;
    {
        QSqlQuery vq(db);
        if (!vq.exec(QStringLiteral("PRAGMA user_version")) || !vq.next()) {
            setError(errorOut, vq.lastError().text());
            return false;
        }
        version = vq.value(0).toInt();
    }
    if (version > kLatestVersion) {
        setError(errorOut,
                 QCoreApplication::translate(
                     "Library", "This library was created by a newer version of Clothbound (schema %1; supported up to %2).")
                     .arg(version)
                     .arg(kLatestVersion));
        return false;
    }
    bool booksTable = false;
    if (!hasTable(db, QStringLiteral("books"), &booksTable, errorOut))
        return false;
    if (!booksTable) {
        setError(errorOut, QCoreApplication::translate("Library", "This database does not contain a Clothbound library."));
        return false;
    }
    return true;
}

bool migrate(QSqlDatabase &db, QString *errorOut) {
    int version = 0;
    {
        QSqlQuery vq(db);
        if (!vq.exec(QStringLiteral("PRAGMA user_version")) || !vq.next()) {
            setError(errorOut, vq.lastError().text());
            return false;
        }
        version = vq.value(0).toInt();
    }
    if (version > kLatestVersion) {
        setError(errorOut,
                 QCoreApplication::translate(
                     "Library", "This library was created by a newer version of Clothbound (schema %1; supported up to %2).")
                     .arg(version)
                     .arg(kLatestVersion));
        return false;
    }
    if (version == kLatestVersion)
        return true;

    auto execList = [&](const QStringList &statements) -> bool {
        for (const QString &statement : statements) {
            QSqlQuery query(db);
            if (!query.exec(statement)) {
                setError(errorOut, query.lastError().text());
                return false;
            }
        }
        return true;
    };
    auto setVersion = [&](int nextVersion) -> bool {
        Q_ASSERT(nextVersion > version && nextVersion <= kLatestVersion);
        QSqlQuery vq(db);
        if (!vq.exec(QStringLiteral("PRAGMA user_version = %1").arg(nextVersion))) {
            setError(errorOut, vq.lastError().text());
            return false;
        }
        QSqlQuery mq(db);
        mq.prepare(QStringLiteral("INSERT OR REPLACE INTO meta (key, value) VALUES ('schema', ?)"));
        mq.addBindValue(QString::number(nextVersion));
        if (!mq.exec()) {
            setError(errorOut, mq.lastError().text());
            return false;
        }
        version = nextVersion;
        return true;
    };

    // SQLite ignores PRAGMA foreign_keys inside an active transaction/savepoint,
    // so toggle it outside the migration transaction when rebuilding child tables
    // for v5 ON DELETE CASCADE and unconditionally restore foreign_keys = ON
    // after the transaction finishes (committed or rolled back).
    const bool hasOuterTx = LibrarySavepoint::activeDepth(db.connectionName()) > 0;
    const bool toggleForeignKeys = (version < 5 && !hasOuterTx);
    bool fkNeedsRestore = false;
    if (toggleForeignKeys) {
        QSqlQuery fkOff(db);
        if (!fkOff.exec(QStringLiteral("PRAGMA foreign_keys = OFF"))) {
            setError(errorOut, fkOff.lastError().text());
            return false;
        }
        fkNeedsRestore = true;
    }
    auto restoreFk = qScopeGuard([&] {
        if (fkNeedsRestore) {
            QSqlQuery fkOn(db);
            fkOn.exec(QStringLiteral("PRAGMA foreign_keys = ON"));
        }
    });

    {
        bool immediateTxActive = false;
        auto rollbackImmediate = qScopeGuard([&] {
            if (immediateTxActive) {
                QSqlQuery rb(db);
                rb.exec(QStringLiteral("ROLLBACK"));
                immediateTxActive = false;
            }
        });
        std::unique_ptr<LibrarySavepoint> sp;
        if (!hasOuterTx) {
            // Acquire RESERVED write lock immediately so concurrent processes
            // cannot race through schema migration (eliminates TOCTOU).
            QSqlQuery beginQ(db);
            if (!beginQ.exec(QStringLiteral("BEGIN IMMEDIATE"))) {
                setError(errorOut, beginQ.lastError().text());
                return false;
            }
            immediateTxActive = true;
        } else {
            sp = std::make_unique<LibrarySavepoint>(db, "migrate");
            if (!sp->isActive()) {
                setError(errorOut, db.lastError().text());
                return false;
            }
        }

        // Re-read PRAGMA user_version inside the write lock in case another
        // process migrated while we waited for BEGIN IMMEDIATE.
        {
            QSqlQuery vq(db);
            if (!vq.exec(QStringLiteral("PRAGMA user_version")) || !vq.next()) {
                setError(errorOut, vq.lastError().text());
                return false;
            }
            version = vq.value(0).toInt();
        }
        if (version > kLatestVersion) {
            setError(errorOut,
                     QCoreApplication::translate(
                         "Library", "This library was created by a newer version of Clothbound (schema %1; supported up to %2).")
                         .arg(version)
                         .arg(kLatestVersion));
            return false;
        }

        auto finishTx = [&]() -> bool {
            if (sp) {
                if (!sp->commit()) {
                    setError(errorOut, db.lastError().text());
                    return false;
                }
                return true;
            }
            QSqlQuery commitQ(db);
            if (!commitQ.exec(QStringLiteral("COMMIT"))) {
                setError(errorOut, commitQ.lastError().text());
                return false;
            }
            immediateTxActive = false;
            return true;
        };

        if (version == kLatestVersion) {
            if (!finishTx())
                return false;
        } else {

        // Migration 1: base schema + content fingerprint column/index.
        if (version < 1) {
            const QStringList v1 = {
                QStringLiteral("CREATE TABLE IF NOT EXISTS meta (key TEXT PRIMARY KEY, value TEXT)"),
                QStringLiteral(
                    "CREATE TABLE IF NOT EXISTS folders (id INTEGER PRIMARY KEY, path TEXT UNIQUE NOT NULL, added_at INTEGER NOT NULL)"),
                QStringLiteral(
                    "CREATE TABLE IF NOT EXISTS books ("
                    " id INTEGER PRIMARY KEY, path TEXT UNIQUE NOT NULL, format TEXT NOT NULL,"
                    " size INTEGER NOT NULL DEFAULT 0, mtime INTEGER NOT NULL DEFAULT 0,"
                    " title TEXT NOT NULL DEFAULT '', sort_title TEXT NOT NULL DEFAULT '',"
                    " author TEXT NOT NULL DEFAULT '', sort_author TEXT NOT NULL DEFAULT '',"
                    " editor TEXT NOT NULL DEFAULT '', publisher TEXT NOT NULL DEFAULT '', year INTEGER NOT NULL DEFAULT 0,"
                    " language TEXT NOT NULL DEFAULT '', description TEXT NOT NULL DEFAULT '', subjects TEXT NOT NULL DEFAULT '',"
                    " isbn TEXT NOT NULL DEFAULT '', series TEXT NOT NULL DEFAULT '', series_index REAL NOT NULL DEFAULT 0,"
                    " work_key TEXT NOT NULL DEFAULT '', chapters INTEGER NOT NULL DEFAULT 0, pages INTEGER NOT NULL DEFAULT 0,"
                    " length INTEGER NOT NULL DEFAULT 0, cover TEXT NOT NULL DEFAULT '', problem TEXT NOT NULL DEFAULT '',"
                    " added_at INTEGER NOT NULL DEFAULT 0, opened_at INTEGER NOT NULL DEFAULT 0,"
                    " finished_at INTEGER NOT NULL DEFAULT 0, progress REAL NOT NULL DEFAULT 0, position TEXT NOT NULL DEFAULT '',"
                    " seconds_read INTEGER NOT NULL DEFAULT 0, missing INTEGER NOT NULL DEFAULT 0,"
                    " hidden INTEGER NOT NULL DEFAULT 0, loose INTEGER NOT NULL DEFAULT 0,"
                    " fingerprint TEXT NOT NULL DEFAULT '')"),
                QStringLiteral("CREATE INDEX IF NOT EXISTS books_work ON books (work_key)"),
                QStringLiteral(
                    "CREATE TABLE IF NOT EXISTS chapter_lengths (book_id INTEGER NOT NULL, chapter INTEGER NOT NULL,"
                    " length INTEGER NOT NULL, PRIMARY KEY (book_id, chapter))"),
                QStringLiteral(
                    "CREATE TABLE IF NOT EXISTS annotations ("
                    " id INTEGER PRIMARY KEY, book_id INTEGER NOT NULL, kind TEXT NOT NULL,"
                    " chapter INTEGER NOT NULL DEFAULT 0, start INTEGER NOT NULL DEFAULT 0, finish INTEGER NOT NULL DEFAULT 0,"
                    " text TEXT NOT NULL DEFAULT '', note TEXT NOT NULL DEFAULT '', color TEXT NOT NULL DEFAULT '',"
                    " label TEXT NOT NULL DEFAULT '', created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL)"),
                QStringLiteral("CREATE INDEX IF NOT EXISTS annotations_book ON annotations (book_id)"),
                QStringLiteral(
                    "CREATE TABLE IF NOT EXISTS reading_days (book_id INTEGER NOT NULL, day TEXT NOT NULL,"
                    " seconds INTEGER NOT NULL DEFAULT 0, PRIMARY KEY (book_id, day))"),
                QStringLiteral(
                    "CREATE TABLE IF NOT EXISTS book_settings (book_id INTEGER NOT NULL, key TEXT NOT NULL, value TEXT NOT NULL,"
                    " PRIMARY KEY (book_id, key))"),
            };
            if (!execList(v1))
                return false;
            bool hasFingerprint = false;
            if (!hasColumn(db, QStringLiteral("books"), QStringLiteral("fingerprint"), &hasFingerprint, errorOut))
                return false;
            if (!hasFingerprint &&
                !execList({QStringLiteral("ALTER TABLE books ADD COLUMN fingerprint TEXT NOT NULL DEFAULT ''")}))
                return false;
            if (!execList({QStringLiteral("CREATE INDEX IF NOT EXISTS books_fingerprint ON books (fingerprint)")}))
                return false;
            if (!setVersion(1))
                return false;
        }

        // Migration 2: user collections / shelves.
        if (version < 2) {
            const QStringList v2 = {
                QStringLiteral(
                    "CREATE TABLE IF NOT EXISTS collections ("
                    " id INTEGER PRIMARY KEY, name TEXT UNIQUE NOT NULL COLLATE NOCASE, created_at INTEGER NOT NULL)"),
                QStringLiteral(
                    "CREATE TABLE IF NOT EXISTS book_collections ("
                    " book_id INTEGER NOT NULL, collection_id INTEGER NOT NULL, added_at INTEGER NOT NULL,"
                    " PRIMARY KEY (book_id, collection_id),"
                    " FOREIGN KEY (book_id) REFERENCES books(id) ON DELETE CASCADE,"
                    " FOREIGN KEY (collection_id) REFERENCES collections(id) ON DELETE CASCADE)"),
                QStringLiteral("CREATE INDEX IF NOT EXISTS book_collections_col ON book_collections (collection_id)"),
                QStringLiteral("CREATE INDEX IF NOT EXISTS book_collections_book ON book_collections (book_id)"),
            };
            if (!execList(v2) || !setVersion(2))
                return false;
        }

        // Migration 3: resilient W3C Web Annotation context columns + cross-book recency index.
        if (version < 3) {
            bool hasPrefix = false, hasSuffix = false;
            if (!hasColumn(db, QStringLiteral("annotations"), QStringLiteral("prefix"), &hasPrefix, errorOut) ||
                !hasColumn(db, QStringLiteral("annotations"), QStringLiteral("suffix"), &hasSuffix, errorOut))
                return false;
            if (!hasPrefix &&
                !execList({QStringLiteral("ALTER TABLE annotations ADD COLUMN prefix TEXT NOT NULL DEFAULT ''")}))
                return false;
            if (!hasSuffix &&
                !execList({QStringLiteral("ALTER TABLE annotations ADD COLUMN suffix TEXT NOT NULL DEFAULT ''")}))
                return false;
            if (!execList({QStringLiteral("CREATE INDEX IF NOT EXISTS annotations_updated ON annotations (updated_at DESC)")}))
                return false;
            if (!setVersion(3))
                return false;
        }

        // Migration 4: the Want to read shelf, and books that have been listened to.
        if (version < 4) {
            for (const char *column : {"want_at", "listened_at"}) {
                bool has = false;
                if (!hasColumn(db, QStringLiteral("books"), QString::fromLatin1(column), &has, errorOut))
                    return false;
                if (!has && !execList({QStringLiteral("ALTER TABLE books ADD COLUMN %1 INTEGER NOT NULL DEFAULT 0")
                                           .arg(QString::fromLatin1(column))}))
                    return false;
            }
            if (!setVersion(4))
                return false;
        }

        // Migration 5: enforce FOREIGN KEY (book_id) REFERENCES books(id) ON DELETE CASCADE
        // on chapter_lengths, annotations, reading_days, and book_settings (matching
        // book_collections), pruning any pre-existing orphaned child rows first.
        if (version < 5) {
            const QStringList v5 = {
                QStringLiteral("DELETE FROM chapter_lengths WHERE book_id NOT IN (SELECT id FROM books)"),
                QStringLiteral("DELETE FROM annotations WHERE book_id NOT IN (SELECT id FROM books)"),
                QStringLiteral("DELETE FROM reading_days WHERE book_id NOT IN (SELECT id FROM books)"),
                QStringLiteral("DELETE FROM book_settings WHERE book_id NOT IN (SELECT id FROM books)"),
                QStringLiteral("DELETE FROM book_collections WHERE book_id NOT IN (SELECT id FROM books) "
                               "OR collection_id NOT IN (SELECT id FROM collections)"),

                QStringLiteral("DROP TABLE IF EXISTS chapter_lengths_v5"),
                QStringLiteral(
                    "CREATE TABLE chapter_lengths_v5 ("
                    " book_id INTEGER NOT NULL, chapter INTEGER NOT NULL, length INTEGER NOT NULL,"
                    " PRIMARY KEY (book_id, chapter),"
                    " FOREIGN KEY (book_id) REFERENCES books(id) ON DELETE CASCADE)"),
                QStringLiteral(
                    "INSERT INTO chapter_lengths_v5 (book_id, chapter, length) "
                    "SELECT book_id, chapter, length FROM chapter_lengths"),
                QStringLiteral("DROP TABLE chapter_lengths"),
                QStringLiteral("ALTER TABLE chapter_lengths_v5 RENAME TO chapter_lengths"),

                QStringLiteral("DROP TABLE IF EXISTS annotations_v5"),
                QStringLiteral(
                    "CREATE TABLE annotations_v5 ("
                    " id INTEGER PRIMARY KEY, book_id INTEGER NOT NULL, kind TEXT NOT NULL,"
                    " chapter INTEGER NOT NULL DEFAULT 0, start INTEGER NOT NULL DEFAULT 0, finish INTEGER NOT NULL DEFAULT 0,"
                    " text TEXT NOT NULL DEFAULT '', note TEXT NOT NULL DEFAULT '', color TEXT NOT NULL DEFAULT '',"
                    " label TEXT NOT NULL DEFAULT '', created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL,"
                    " prefix TEXT NOT NULL DEFAULT '', suffix TEXT NOT NULL DEFAULT '',"
                    " FOREIGN KEY (book_id) REFERENCES books(id) ON DELETE CASCADE)"),
                QStringLiteral(
                    "INSERT INTO annotations_v5 ("
                    " id, book_id, kind, chapter, start, finish, text, note, color, label,"
                    " created_at, updated_at, prefix, suffix) "
                    "SELECT id, book_id, kind, chapter, start, finish, text, note, color, label,"
                    " created_at, updated_at, prefix, suffix FROM annotations"),
                QStringLiteral("DROP TABLE annotations"),
                QStringLiteral("ALTER TABLE annotations_v5 RENAME TO annotations"),
                QStringLiteral("CREATE INDEX IF NOT EXISTS annotations_book ON annotations (book_id)"),
                QStringLiteral("CREATE INDEX IF NOT EXISTS annotations_updated ON annotations (updated_at DESC)"),

                QStringLiteral("DROP TABLE IF EXISTS reading_days_v5"),
                QStringLiteral(
                    "CREATE TABLE reading_days_v5 ("
                    " book_id INTEGER NOT NULL, day TEXT NOT NULL, seconds INTEGER NOT NULL DEFAULT 0,"
                    " PRIMARY KEY (book_id, day),"
                    " FOREIGN KEY (book_id) REFERENCES books(id) ON DELETE CASCADE)"),
                QStringLiteral(
                    "INSERT INTO reading_days_v5 (book_id, day, seconds) "
                    "SELECT book_id, day, seconds FROM reading_days"),
                QStringLiteral("DROP TABLE reading_days"),
                QStringLiteral("ALTER TABLE reading_days_v5 RENAME TO reading_days"),

                QStringLiteral("DROP TABLE IF EXISTS book_settings_v5"),
                QStringLiteral(
                    "CREATE TABLE book_settings_v5 ("
                    " book_id INTEGER NOT NULL, key TEXT NOT NULL, value TEXT NOT NULL,"
                    " PRIMARY KEY (book_id, key),"
                    " FOREIGN KEY (book_id) REFERENCES books(id) ON DELETE CASCADE)"),
                QStringLiteral(
                    "INSERT INTO book_settings_v5 (book_id, key, value) "
                    "SELECT book_id, key, value FROM book_settings"),
                QStringLiteral("DROP TABLE book_settings"),
                QStringLiteral("ALTER TABLE book_settings_v5 RENAME TO book_settings"),
            };
            if (!execList(v5))
                return false;
            QSqlQuery fkCheck(db);
            if (!fkCheck.exec(QStringLiteral("PRAGMA foreign_key_check"))) {
                setError(errorOut, fkCheck.lastError().text());
                return false;
            }
            if (fkCheck.next()) {
                setError(errorOut, QStringLiteral("Foreign key check failed on table %1 (rowid %2)")
                                       .arg(fkCheck.value(0).toString(), fkCheck.value(1).toString()));
                return false;
            }
            if (!setVersion(5))
                return false;
        }

        // Migration 6: secondary indexes for startup book_settings key scans
        // and reading_days daily aggregation queries.
        if (version < 6) {
            const QStringList v6 = {
                QStringLiteral("CREATE INDEX IF NOT EXISTS idx_book_settings_key ON book_settings (key)"),
                QStringLiteral("CREATE INDEX IF NOT EXISTS idx_reading_days_day ON reading_days (day)"),
            };
            if (!execList(v6) || !setVersion(6))
                return false;
        }

        // Migration 7: non-destructive user metadata overrides (`book_overrides`),
        // annotation UUIDs for conflict-free cross-device sync, and deletion tombstones.
        if (version < 7) {
            const QStringList v7Tables = {
                QStringLiteral(
                    "CREATE TABLE IF NOT EXISTS book_overrides ("
                    " book_id INTEGER PRIMARY KEY REFERENCES books(id) ON DELETE CASCADE,"
                    " title TEXT, author TEXT, series TEXT, series_index REAL, cover TEXT,"
                    " updated_at INTEGER NOT NULL)"),
                QStringLiteral(
                    "CREATE TABLE IF NOT EXISTS annotation_tombstones ("
                    " book_fingerprint TEXT NOT NULL, uuid TEXT NOT NULL, deleted_at INTEGER NOT NULL,"
                    " PRIMARY KEY (book_fingerprint, uuid))"),
            };
            if (!execList(v7Tables))
                return false;

            bool hasUuid = false;
            if (!hasColumn(db, QStringLiteral("annotations"), QStringLiteral("uuid"), &hasUuid, errorOut))
                return false;
            if (!hasUuid &&
                !execList({QStringLiteral("ALTER TABLE annotations ADD COLUMN uuid TEXT NOT NULL DEFAULT ''")}))
                return false;
            if (!execList({QStringLiteral("CREATE INDEX IF NOT EXISTS idx_annotations_uuid ON annotations (uuid)")}))
                return false;

            // Backfill deterministic UUIDs on any existing annotations so multi-device
            // upgrades converge to identical mark identities without duplication.
            QSet<QString> usedUuids;
            {
                QSqlQuery existing(db);
                if (!existing.exec(QStringLiteral("SELECT uuid FROM annotations WHERE uuid != ''"))) {
                    setError(errorOut, existing.lastError().text());
                    return false;
                }
                while (existing.next())
                    usedUuids.insert(existing.value(0).toString());
            }
            struct BackfillRow {
                int id = 0;
                QString uuid;
            };
            QList<BackfillRow> backfill;
            {
                QSqlQuery scan(db);
                if (!scan.exec(QStringLiteral(
                        "SELECT a.id, a.book_id, COALESCE(b.fingerprint, ''), a.kind, a.chapter, a.start, a.finish, "
                        "a.text, a.created_at FROM annotations a LEFT JOIN books b ON b.id = a.book_id "
                        "WHERE a.uuid = '' ORDER BY a.id ASC"))) {
                    setError(errorOut, scan.lastError().text());
                    return false;
                }
                while (scan.next()) {
                    const int id = scan.value(0).toInt();
                    const int bookId = scan.value(1).toInt();
                    const QString fp = scan.value(2).toString();
                    const QString scope = fp.isEmpty() ? QStringLiteral("book:%1").arg(bookId) : fp;
                    const QString kind = scan.value(3).toString();
                    const int chapter = scan.value(4).toInt();
                    const qint64 start = scan.value(5).toLongLong();
                    const qint64 end = scan.value(6).toLongLong();
                    const QString quote = scan.value(7).toString();
                    const qint64 createdAt = scan.value(8).toLongLong();
                    int attempt = 0;
                    QString generated;
                    do {
                        generated = deterministicAnnotationUuid(scope, kind, chapter, start, end, quote, createdAt, attempt);
                        ++attempt;
                    } while (usedUuids.contains(generated));
                    usedUuids.insert(generated);
                    backfill.append({id, std::move(generated)});
                }
            }
            if (!backfill.isEmpty()) {
                QSqlQuery upd(db);
                upd.prepare(QStringLiteral("UPDATE annotations SET uuid = ? WHERE id = ?"));
                for (const BackfillRow &row : std::as_const(backfill)) {
                    upd.bindValue(0, row.uuid);
                    upd.bindValue(1, row.id);
                    if (!upd.exec()) {
                        setError(errorOut, upd.lastError().text());
                        return false;
                    }
                }
            }
            if (!setVersion(7))
                return false;
        }

        if (!finishTx())
            return false;
        }
    }

    if (fkNeedsRestore) {
        fkNeedsRestore = false;
        QSqlQuery fkOn(db);
        if (!fkOn.exec(QStringLiteral("PRAGMA foreign_keys = ON"))) {
            setError(errorOut, fkOn.lastError().text());
            return false;
        }
    }
    Q_ASSERT(version == kLatestVersion);
    return true;
}

BookRecord readBookRecord(const QSqlQuery &query) {
    BookRecord r;
    int i = 0;
    r.id = query.value(i++).toInt();
    r.path = query.value(i++).toString();
    r.format = query.value(i++).toString();
    r.size = query.value(i++).toLongLong();
    r.mtime = query.value(i++).toLongLong();
    r.title = query.value(i++).toString();
    r.sortTitle = query.value(i++).toString();
    r.author = query.value(i++).toString();
    r.sortAuthor = query.value(i++).toString();
    r.editor = query.value(i++).toString();
    r.publisher = query.value(i++).toString();
    r.year = query.value(i++).toInt();
    r.language = query.value(i++).toString();
    r.description = query.value(i++).toString();
    r.subjects = query.value(i++).toString();
    r.isbn = query.value(i++).toString();
    r.series = query.value(i++).toString();
    const double rawSeriesIndex = query.value(i++).toDouble();
    r.seriesIndex = std::isfinite(rawSeriesIndex) ? rawSeriesIndex : 0.0;
    r.workKey = query.value(i++).toString();
    r.chapters = query.value(i++).toInt();
    r.pages = query.value(i++).toInt();
    r.length = query.value(i++).toLongLong();
    r.cover = query.value(i++).toString();
    r.problem = query.value(i++).toString();
    r.addedAt = query.value(i++).toLongLong();
    r.openedAt = query.value(i++).toLongLong();
    r.finishedAt = query.value(i++).toLongLong();
    const double rawProgress = query.value(i++).toDouble();
    r.progress = std::isfinite(rawProgress) ? std::clamp(rawProgress, 0.0, 1.0) : 0.0;
    r.position = query.value(i++).toString();
    r.secondsRead = query.value(i++).toLongLong();
    r.missing = query.value(i++).toBool();
    r.hidden = query.value(i++).toBool();
    r.loose = query.value(i++).toBool();
    r.wantAt = query.value(i++).toLongLong();
    r.listenedAt = query.value(i++).toLongLong();
    return r;
}

QString deterministicAnnotationUuid(const QString &scope, const QString &kind, int chapter, qint64 start, qint64 end,
                                    const QString &text, qint64 createdAt, int disambiguator) {
    QByteArray payload;
    payload.reserve(128);
    payload.append("clothbound:mark:v1|");
    payload.append(scope.toUtf8());
    payload.append('|');
    payload.append(kind.toUtf8());
    payload.append('|');
    payload.append(QByteArray::number(chapter));
    payload.append('|');
    payload.append(QByteArray::number(start));
    payload.append('|');
    payload.append(QByteArray::number(end));
    payload.append('|');
    payload.append(text.toUtf8());
    payload.append('|');
    payload.append(QByteArray::number(createdAt));
    if (disambiguator > 0) {
        payload.append("|#");
        payload.append(QByteArray::number(disambiguator));
    }
    QByteArray hash = QCryptographicHash::hash(payload, QCryptographicHash::Sha256).left(16);
    hash[6] = static_cast<char>((static_cast<unsigned char>(hash[6]) & 0x0Fu) | 0x50u);
    hash[8] = static_cast<char>((static_cast<unsigned char>(hash[8]) & 0x3Fu) | 0x80u);
    const QByteArray hex = hash.toHex();
    return QString::fromLatin1(hex.mid(0, 8) + '-' + hex.mid(8, 4) + '-' + hex.mid(12, 4) + '-' + hex.mid(16, 4) + '-' +
                               hex.mid(20, 12));
}

void applyBookOverride(BookRecord &record, const BookOverride &ov) {
    if (ov.isEmpty())
        return;
    if (ov.hasTitle)
        record.title = ov.title;
    if (ov.hasAuthor)
        record.author = ov.author;
    if (ov.hasSeries)
        record.series = ov.series;
    if (ov.hasSeriesIndex)
        record.seriesIndex = std::isfinite(ov.seriesIndex) ? ov.seriesIndex : 0.0;
    if (ov.hasCover)
        record.cover = ov.cover;
    if (ov.hasTitle || ov.hasAuthor) {
        const BookIdentity ident = BookName::identify(
            QString(), record.title, record.author.isEmpty() ? QStringList{} : QStringList{record.author}, {}, {}, {});
        record.sortTitle = BookName::sortTitle(record.title);
        record.sortAuthor = !ident.sortAuthor.isEmpty() ? ident.sortAuthor : BookName::sortAuthor(record.author);
        const int vol = BookName::volumeNumber(record.title);
        record.workKey = !ident.workKey.isEmpty() ? ident.workKey : BookName::workKey(record.author, record.title, vol);
    }
}

void loadFolders(const QSqlDatabase &db, QStringList &folders) {
    folders.clear();
    if (!db.isOpen())
        return;
    QSqlQuery query(db);
    if (query.exec(QStringLiteral("SELECT path FROM folders ORDER BY added_at"))) {
        while (query.next())
            folders.append(query.value(0).toString());
    }
}

void loadBooks(const QSqlDatabase &db, QHash<int, BookRecord> &books, QHash<QString, int> &pathToId,
               QHash<int, QString> &fingerprints, QMultiHash<QString, int> &fingerprintToIds,
               QHash<int, BookOverride> *overridesOut) {
    books.clear();
    pathToId.clear();
    fingerprints.clear();
    fingerprintToIds.clear();
    if (overridesOut)
        overridesOut->clear();
    if (!db.isOpen())
        return;

    bool hasWant = true, hasListened = true, hasFingerprint = true, hasOverrides = false;
    hasColumn(db, QStringLiteral("books"), QStringLiteral("want_at"), &hasWant);
    hasColumn(db, QStringLiteral("books"), QStringLiteral("listened_at"), &hasListened);
    hasColumn(db, QStringLiteral("books"), QStringLiteral("fingerprint"), &hasFingerprint);
    hasTable(db, QStringLiteral("book_overrides"), &hasOverrides);

    QString sql = QStringLiteral(
                      "SELECT b.id, b.path, b.format, b.size, b.mtime, b.title, b.sort_title, b.author, b.sort_author, "
                      "b.editor, b.publisher, b.year, b.language, b.description, b.subjects, b.isbn, b.series, "
                      "b.series_index, b.work_key, b.chapters, b.pages, b.length, b.cover, b.problem, b.added_at, "
                      "b.opened_at, b.finished_at, b.progress, b.position, b.seconds_read, b.missing, b.hidden, "
                      "b.loose, %1, %2, %3")
                      .arg(hasWant ? QStringLiteral("b.want_at") : QStringLiteral("0"),
                           hasListened ? QStringLiteral("b.listened_at") : QStringLiteral("0"),
                           hasFingerprint ? QStringLiteral("b.fingerprint") : QStringLiteral("''"));
    if (hasOverrides) {
        sql += QStringLiteral(
            ", o.title, o.author, o.series, o.series_index, o.cover, o.updated_at "
            "FROM books b LEFT JOIN book_overrides o ON o.book_id = b.id");
    } else {
        sql += QStringLiteral(" FROM books b");
    }

    QSqlQuery query(db);
    if (!query.exec(sql))
        return;
    while (query.next()) {
        BookRecord record = readBookRecord(query);
        // Column 35 is always fingerprint right after the 35 columns readBookRecord() consumes.
        const QString fp = query.value(35).toString();
        if (hasOverrides) {
            BookOverride ov;
            ov.bookId = record.id;
            if (!query.value(36).isNull()) {
                ov.hasTitle = true;
                ov.title = query.value(36).toString();
            }
            if (!query.value(37).isNull()) {
                ov.hasAuthor = true;
                ov.author = query.value(37).toString();
            }
            if (!query.value(38).isNull()) {
                ov.hasSeries = true;
                ov.series = query.value(38).toString();
            }
            if (!query.value(39).isNull()) {
                ov.hasSeriesIndex = true;
                const double rawIdx = query.value(39).toDouble();
                ov.seriesIndex = std::isfinite(rawIdx) ? rawIdx : 0.0;
            }
            if (!query.value(40).isNull()) {
                ov.hasCover = true;
                ov.cover = query.value(40).toString();
            }
            if (!query.value(41).isNull())
                ov.updatedAt = query.value(41).toLongLong();
            if (!ov.isEmpty()) {
                applyBookOverride(record, ov);
                if (overridesOut)
                    overridesOut->insert(record.id, ov);
            }
        }
        books.insert(record.id, record);
        pathToId.insert(record.path, record.id);
        if (!fp.isEmpty()) {
            fingerprints.insert(record.id, fp);
            fingerprintToIds.insert(fp, record.id);
        }
    }
}

bool loadBookRaw(const QSqlDatabase &db, int bookId, BookRecord *out) {
    if (!db.isOpen() || bookId <= 0 || !out)
        return false;
    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT %1 FROM books WHERE id = ? LIMIT 1").arg(bookColumns()));
    q.addBindValue(bookId);
    if (!q.exec() || !q.next())
        return false;
    *out = readBookRecord(q);
    return true;
}

BookOverride readBookOverride(const QSqlDatabase &db, int bookId) {
    BookOverride ov;
    if (!db.isOpen() || bookId <= 0)
        return ov;
    bool hasOverrides = false;
    if (!hasTable(db, QStringLiteral("book_overrides"), &hasOverrides) || !hasOverrides)
        return ov;
    QSqlQuery q(db);
    q.prepare(QStringLiteral(
        "SELECT title, author, series, series_index, cover, updated_at FROM book_overrides WHERE book_id = ? LIMIT 1"));
    q.addBindValue(bookId);
    if (!q.exec() || !q.next())
        return ov;
    ov.bookId = bookId;
    if (!q.value(0).isNull()) {
        ov.hasTitle = true;
        ov.title = q.value(0).toString();
    }
    if (!q.value(1).isNull()) {
        ov.hasAuthor = true;
        ov.author = q.value(1).toString();
    }
    if (!q.value(2).isNull()) {
        ov.hasSeries = true;
        ov.series = q.value(2).toString();
    }
    if (!q.value(3).isNull()) {
        ov.hasSeriesIndex = true;
        const double rawIdx = q.value(3).toDouble();
        ov.seriesIndex = std::isfinite(rawIdx) ? rawIdx : 0.0;
    }
    if (!q.value(4).isNull()) {
        ov.hasCover = true;
        ov.cover = q.value(4).toString();
    }
    ov.updatedAt = q.value(5).toLongLong();
    return ov;
}

bool writeBookOverride(QSqlDatabase &db, const BookOverride &ov, QString *errorOut) {
    if (!db.isOpen() || ov.bookId <= 0)
        return false;
    if (ov.isEmpty())
        return deleteBookOverride(db, ov.bookId, errorOut);
    QSqlQuery q(db);
    q.prepare(QStringLiteral(
        "INSERT INTO book_overrides (book_id, title, author, series, series_index, cover, updated_at) "
        "VALUES (?, ?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(book_id) DO UPDATE SET "
        "title = excluded.title, author = excluded.author, series = excluded.series, "
        "series_index = excluded.series_index, cover = excluded.cover, updated_at = excluded.updated_at"));
    q.addBindValue(ov.bookId);
    q.addBindValue(ov.hasTitle ? QVariant(ov.title.isNull() ? QStringLiteral("") : ov.title) : QVariant());
    q.addBindValue(ov.hasAuthor ? QVariant(ov.author.isNull() ? QStringLiteral("") : ov.author) : QVariant());
    q.addBindValue(ov.hasSeries ? QVariant(ov.series.isNull() ? QStringLiteral("") : ov.series) : QVariant());
    q.addBindValue(ov.hasSeriesIndex ? QVariant(std::isfinite(ov.seriesIndex) ? ov.seriesIndex : 0.0) : QVariant());
    q.addBindValue(ov.hasCover ? QVariant(ov.cover.isNull() ? QStringLiteral("") : ov.cover) : QVariant());
    q.addBindValue(ov.updatedAt);
    return execChecked(q, errorOut);
}

bool deleteBookOverride(QSqlDatabase &db, int bookId, QString *errorOut) {
    if (!db.isOpen() || bookId <= 0)
        return false;
    QSqlQuery q(db);
    q.prepare(QStringLiteral("DELETE FROM book_overrides WHERE book_id = ?"));
    q.addBindValue(bookId);
    return execChecked(q, errorOut);
}

bool recordAnnotationTombstone(QSqlDatabase &db, const QString &bookFingerprint, const QString &uuid, qint64 deletedAt,
                               QString *errorOut) {
    if (!db.isOpen() || bookFingerprint.isEmpty() || uuid.isEmpty())
        return true;
    bool hasTbl = false;
    if (!hasTable(db, QStringLiteral("annotation_tombstones"), &hasTbl, errorOut))
        return false;
    if (!hasTbl)
        return true;
    QSqlQuery q(db);
    q.prepare(QStringLiteral(
        "INSERT INTO annotation_tombstones (book_fingerprint, uuid, deleted_at) VALUES (?, ?, ?) "
        "ON CONFLICT(book_fingerprint, uuid) DO UPDATE SET deleted_at = MAX(deleted_at, excluded.deleted_at)"));
    q.addBindValue(bookFingerprint);
    q.addBindValue(uuid);
    q.addBindValue(deletedAt);
    return execChecked(q, errorOut);
}

bool removeAnnotationTombstone(QSqlDatabase &db, const QString &bookFingerprint, const QString &uuid,
                               QString *errorOut) {
    if (!db.isOpen() || bookFingerprint.isEmpty() || uuid.isEmpty())
        return true;
    bool hasTbl = false;
    if (!hasTable(db, QStringLiteral("annotation_tombstones"), &hasTbl, errorOut))
        return false;
    if (!hasTbl)
        return true;
    QSqlQuery q(db);
    q.prepare(QStringLiteral("DELETE FROM annotation_tombstones WHERE book_fingerprint = ? AND uuid = ?"));
    q.addBindValue(bookFingerprint);
    q.addBindValue(uuid);
    return execChecked(q, errorOut);
}

QHash<QString, qint64> loadAnnotationTombstones(const QSqlDatabase &db, const QString &bookFingerprint,
                                                QString *errorOut) {
    QHash<QString, qint64> out;
    if (!db.isOpen() || bookFingerprint.isEmpty())
        return out;
    bool hasTbl = false;
    if (!hasTable(db, QStringLiteral("annotation_tombstones"), &hasTbl, errorOut) || !hasTbl)
        return out;
    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT uuid, deleted_at FROM annotation_tombstones WHERE book_fingerprint = ?"));
    q.addBindValue(bookFingerprint);
    if (!execChecked(q, errorOut))
        return out;
    while (q.next())
        out.insert(q.value(0).toString(), q.value(1).toLongLong());
    if (q.lastError().isValid() && errorOut)
        *errorOut = q.lastError().text();
    return out;
}

void loadCollections(const QSqlDatabase &db, QHash<int, LibraryCollectionRow> &collections,
                     QHash<int, QSet<int>> &collectionBooks, QHash<int, QSet<int>> &bookCollections) {
    collections.clear();
    collectionBooks.clear();
    bookCollections.clear();
    if (!db.isOpen())
        return;
    QSqlQuery colQuery(db);
    if (colQuery.exec(QStringLiteral("SELECT id, name, created_at FROM collections ORDER BY name COLLATE NOCASE"))) {
        while (colQuery.next()) {
            LibraryCollectionRow c;
            c.id = colQuery.value(0).toInt();
            c.name = colQuery.value(1).toString();
            c.createdAt = colQuery.value(2).toLongLong();
            collections.insert(c.id, c);
        }
    }
    QSqlQuery linkQuery(db);
    if (linkQuery.exec(QStringLiteral("SELECT book_id, collection_id FROM book_collections"))) {
        while (linkQuery.next()) {
            const int bookId = linkQuery.value(0).toInt();
            const int colId = linkQuery.value(1).toInt();
            if (collections.contains(colId)) {
                collectionBooks[colId].insert(bookId);
                bookCollections[bookId].insert(colId);
            }
        }
    }
}

void loadAudioBadges(const QSqlDatabase &db, QSet<int> &downloadedBooks, QSet<int> &audiobookBooks) {
    downloadedBooks.clear();
    audiobookBooks.clear();
    if (!db.isOpen())
        return;
    QSqlQuery q(db);
    if (!q.exec(QStringLiteral("SELECT book_id, key, value FROM book_settings "
                               "WHERE key IN ('audio_downloaded', 'audiobook_saved')")))
        return;
    while (q.next()) {
        const int bookId = q.value(0).toInt();
        const QString key = q.value(1).toString();
        const QString val = q.value(2).toString().trimmed().toLower();
        const bool truthy = !val.isEmpty() && val != QLatin1String("0") && val != QLatin1String("false");
        if (!truthy)
            continue;
        if (key == QLatin1String("audio_downloaded"))
            downloadedBooks.insert(bookId);
        else if (key == QLatin1String("audiobook_saved"))
            audiobookBooks.insert(bookId);
    }
}

void loadOnlineMeta(const QSqlDatabase &db, QSet<int> &articleSettingIds, QHash<int, QString> &sourceUrls,
                    QHash<int, QString> &voiceNames) {
    articleSettingIds.clear();
    sourceUrls.clear();
    voiceNames.clear();
    if (!db.isOpen())
        return;
    QSqlQuery q(db);
    if (!q.exec(QStringLiteral("SELECT book_id, key, value FROM book_settings "
                               "WHERE key IN ('content_kind', 'source_url', 'voiceName')")))
        return;
    while (q.next()) {
        const int bookId = q.value(0).toInt();
        const QString key = q.value(1).toString();
        const QString val = q.value(2).toString();
        if (key == QLatin1String("content_kind")) {
            if (val.trimmed().compare(QLatin1String("article"), Qt::CaseInsensitive) == 0)
                articleSettingIds.insert(bookId);
        } else if (key == QLatin1String("source_url")) {
            if (!val.trimmed().isEmpty())
                sourceUrls.insert(bookId, val.trimmed());
        } else if (key == QLatin1String("voiceName")) {
            if (!val.isEmpty())
                voiceNames.insert(bookId, val);
        }
    }
}

void loadHighlightCounts(const QSqlDatabase &db, QHash<int, int> &highlightCounts) {
    highlightCounts.clear();
    if (!db.isOpen())
        return;
    QSqlQuery q(db);
    if (!q.exec(QStringLiteral("SELECT book_id, COUNT(*) FROM annotations WHERE kind = 'highlight' GROUP BY book_id")))
        return;
    while (q.next())
        highlightCounts.insert(q.value(0).toInt(), q.value(1).toInt());
}

void loadAll(const QSqlDatabase &db, LibrarySnapshot &out) {
    loadFolders(db, out.folders);
    loadBooks(db, out.books, out.pathToId, out.fingerprints, out.fingerprintToIds, &out.overrides);
    loadCollections(db, out.collections, out.collectionBooks, out.bookCollections);
    loadAudioBadges(db, out.downloadedBooks, out.audiobookBooks);
    loadOnlineMeta(db, out.articleSettingIds, out.sourceUrls, out.voiceNames);
    loadHighlightCounts(db, out.highlightCounts);
}

QList<int> readChapterLengths(const QSqlDatabase &db, int bookId) {
    QList<int> lengths;
    if (!db.isOpen() || bookId <= 0)
        return lengths;
    QSqlQuery query(db);
    query.prepare(QStringLiteral("SELECT length FROM chapter_lengths WHERE book_id = ? ORDER BY chapter"));
    query.addBindValue(bookId);
    if (query.exec()) {
        while (query.next())
            lengths.append(query.value(0).toInt());
    }
    return lengths;
}

bool writeChapterLengths(QSqlDatabase &db, int bookId, const QList<int> &lengths, qint64 *totalOut, QString *errorOut) {
    QSqlQuery remove(db);
    remove.prepare(QStringLiteral("DELETE FROM chapter_lengths WHERE book_id = ?"));
    remove.addBindValue(bookId);
    if (!execChecked(remove, errorOut))
        return false;
    QVariantList ids, chapters, values;
    qint64 total = 0;
    if (!lengths.isEmpty()) {
        QSqlQuery insert(db);
        insert.prepare(QStringLiteral("INSERT INTO chapter_lengths (book_id, chapter, length) VALUES (?, ?, ?)"));
        ids.reserve(lengths.size());
        chapters.reserve(lengths.size());
        values.reserve(lengths.size());
        for (int i = 0; i < lengths.size(); ++i) {
            ids << bookId;
            chapters << i;
            values << lengths[i];
            total += lengths[i];
        }
        insert.addBindValue(ids);
        insert.addBindValue(chapters);
        insert.addBindValue(values);
        if (!insert.execBatch()) {
            const QString err = insert.lastError().text();
            setError(errorOut, err);
            qWarning("Library: %s", qPrintable(err));
            return false;
        }
    }
    {
        QSqlQuery update(db);
        update.prepare(QStringLiteral("UPDATE books SET length = ? WHERE id = ?"));
        update.addBindValue(total);
        update.addBindValue(bookId);
        if (!execChecked(update, errorOut))
            return false;
    }
    if (totalOut)
        *totalOut = total;
    return true;
}

bool upsertBook(QSqlDatabase &db, BookRecord &record, int existingId, bool relinked, const QString &fingerprint,
                QString *errorOut) {
    QSqlQuery query(db);
    const QString fields = QStringLiteral(
        "format = ?, size = ?, mtime = ?, title = ?, sort_title = ?, author = ?, sort_author = ?, editor = ?, "
        "publisher = ?, year = ?, language = ?, description = ?, subjects = ?, isbn = ?, series = ?, series_index = ?, "
        "work_key = ?, chapters = ?, pages = ?, length = ?, cover = ?, problem = ?, fingerprint = ?, missing = 0");
    if (relinked) {
        Q_ASSERT(existingId > 0);
        query.prepare(QStringLiteral("UPDATE books SET %1, path = ?, loose = ? WHERE id = ?").arg(fields));
    } else if (existingId > 0) {
        query.prepare(QStringLiteral("UPDATE books SET %1 WHERE id = ?").arg(fields));
    } else {
        query.prepare(QStringLiteral(
            "INSERT INTO books (format, size, mtime, title, sort_title, author, sort_author, "
            "editor, publisher, year, language, description, subjects, isbn, series, "
            "series_index, work_key, chapters, pages, length, cover, problem, fingerprint, missing, "
            "path, added_at, loose) "
            "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, 0, ?, ?, ?)"));
    }

    for (const QVariant &value :
         QVariantList{record.format, record.size, record.mtime, record.title, record.sortTitle, record.author,
                      record.sortAuthor, record.editor, record.publisher, record.year, record.language,
                      record.description, record.subjects, record.isbn, record.series, record.seriesIndex,
                      record.workKey, record.chapters, record.pages, record.length, record.cover, record.problem,
                      fingerprint}) {
        // A null QString binds as SQL NULL; the columns hold empty text instead.
        query.addBindValue(value.typeId() == QMetaType::QString && value.toString().isNull()
                               ? QVariant(QStringLiteral(""))
                               : value);
    }
    if (relinked) {
        query.addBindValue(record.path);
        query.addBindValue(record.loose ? 1 : 0);
        query.addBindValue(existingId);
    } else if (existingId > 0) {
        query.addBindValue(existingId);
    } else {
        query.addBindValue(record.path);
        query.addBindValue(record.addedAt);
        query.addBindValue(record.loose ? 1 : 0);
    }
    if (!execChecked(query, errorOut))
        return false;
    record.id = existingId > 0 ? existingId : query.lastInsertId().toInt();
    Q_ASSERT(record.id > 0);
    return true;
}

QString readBookSetting(const QSqlDatabase &db, int bookId, const QString &key) {
    if (!db.isOpen() || bookId <= 0 || key.isEmpty())
        return {};
    QSqlQuery query(db);
    query.prepare(QStringLiteral("SELECT value FROM book_settings WHERE book_id = ? AND key = ?"));
    query.addBindValue(bookId);
    query.addBindValue(key);
    return query.exec() && query.next() ? query.value(0).toString() : QString();
}

bool writeBookSetting(QSqlDatabase &db, int bookId, const QString &key, const QString &value, QString *errorOut) {
    QSqlQuery query(db);
    query.prepare(QStringLiteral("INSERT OR REPLACE INTO book_settings (book_id, key, value) VALUES (?, ?, ?)"));
    query.addBindValue(bookId);
    query.addBindValue(key);
    // An empty setting is "", never NULL (which the table refuses).
    query.addBindValue(value.isNull() ? QStringLiteral("") : value);
    return execChecked(query, errorOut);
}

bool insertFolder(QSqlDatabase &db, const QString &folder, qint64 addedAt, QString *errorOut) {
    QSqlQuery query(db);
    query.prepare(QStringLiteral("INSERT OR IGNORE INTO folders (path, added_at) VALUES (?, ?)"));
    query.addBindValue(folder);
    query.addBindValue(addedAt);
    return execChecked(query, errorOut);
}

bool removeFolderAndMarkMissing(QSqlDatabase &db, const QString &folder, const QList<int> &idsToMarkMissing,
                                QString *errorOut) {
    LibrarySavepoint sp(db, "remove_folder");
    if (!sp.isActive()) {
        setError(errorOut, db.lastError().text());
        return false;
    }
    QSqlQuery del(db);
    del.prepare(QStringLiteral("DELETE FROM folders WHERE path = ?"));
    del.addBindValue(folder);
    if (!execChecked(del, errorOut))
        return false;
    if (!idsToMarkMissing.isEmpty()) {
        QSqlQuery update(db);
        update.prepare(QStringLiteral("UPDATE books SET missing = 1 WHERE id = ?"));
        for (const int id : idsToMarkMissing) {
            update.bindValue(0, id);
            if (!execChecked(update, errorOut))
                return false;
        }
    }
    if (!sp.commit()) {
        setError(errorOut, db.lastError().text());
        return false;
    }
    return true;
}

bool updateMissingFlags(QSqlDatabase &db, const QList<QPair<int, bool>> &updates, QString *errorOut) {
    if (updates.isEmpty())
        return true;
    LibrarySavepoint sp(db, "mark_listed");
    if (!sp.isActive()) {
        setError(errorOut, db.lastError().text());
        return false;
    }
    QSqlQuery update(db);
    update.prepare(QStringLiteral("UPDATE books SET missing = ? WHERE id = ?"));
    for (const auto &[id, missing] : updates) {
        update.bindValue(0, missing ? 1 : 0);
        update.bindValue(1, id);
        if (!execChecked(update, errorOut))
            return false;
    }
    if (!sp.commit()) {
        setError(errorOut, db.lastError().text());
        return false;
    }
    return true;
}

bool setBookIntColumn(QSqlDatabase &db, int bookId, const char *column, qint64 value, QString *errorOut) {
    const bool valid = std::strcmp(column, "want_at") == 0 || std::strcmp(column, "listened_at") == 0 ||
                       std::strcmp(column, "finished_at") == 0 || std::strcmp(column, "hidden") == 0 ||
                       std::strcmp(column, "opened_at") == 0 || std::strcmp(column, "seconds_read") == 0;
    Q_ASSERT(valid);
    if (!valid)
        return false;
    QSqlQuery query(db);
    query.prepare(QStringLiteral("UPDATE books SET %1 = ? WHERE id = ?").arg(QLatin1String(column)));
    query.addBindValue(value);
    query.addBindValue(bookId);
    return execChecked(query, errorOut);
}

bool updateBookPosition(QSqlDatabase &db, int bookId, const QString &position, double progress, QString *errorOut) {
    QSqlQuery query(db);
    query.prepare(QStringLiteral("UPDATE books SET position = ?, progress = ? WHERE id = ?"));
    query.addBindValue(position.isNull() ? QStringLiteral("") : position);
    query.addBindValue(progress);
    query.addBindValue(bookId);
    return execChecked(query, errorOut);
}

int insertCollection(QSqlDatabase &db, const QString &name, qint64 createdAt, QString *errorOut) {
    QSqlQuery query(db);
    query.prepare(QStringLiteral("INSERT INTO collections (name, created_at) VALUES (?, ?)"));
    query.addBindValue(name);
    query.addBindValue(createdAt);
    if (!execChecked(query, errorOut))
        return 0;
    const int id = query.lastInsertId().toInt();
    Q_ASSERT(id > 0);
    return id;
}

bool renameCollection(QSqlDatabase &db, int id, const QString &name, QString *errorOut) {
    QSqlQuery query(db);
    query.prepare(QStringLiteral("UPDATE collections SET name = ? WHERE id = ?"));
    query.addBindValue(name);
    query.addBindValue(id);
    return execChecked(query, errorOut);
}

bool deleteCollection(QSqlDatabase &db, int id, QString *errorOut) {
    LibrarySavepoint sp(db, "delete_collection");
    if (!sp.isActive()) {
        setError(errorOut, db.lastError().text());
        return false;
    }
    {
        QSqlQuery delLinks(db);
        delLinks.prepare(QStringLiteral("DELETE FROM book_collections WHERE collection_id = ?"));
        delLinks.addBindValue(id);
        if (!execChecked(delLinks, errorOut))
            return false;
    }
    {
        QSqlQuery delCol(db);
        delCol.prepare(QStringLiteral("DELETE FROM collections WHERE id = ?"));
        delCol.addBindValue(id);
        if (!execChecked(delCol, errorOut))
            return false;
    }
    if (!sp.commit()) {
        setError(errorOut, db.lastError().text());
        return false;
    }
    return true;
}

bool addBookToCollection(QSqlDatabase &db, int bookId, int collectionId, qint64 addedAt, QString *errorOut) {
    QSqlQuery query(db);
    query.prepare(QStringLiteral("INSERT OR IGNORE INTO book_collections (book_id, collection_id, added_at) VALUES (?, ?, ?)"));
    query.addBindValue(bookId);
    query.addBindValue(collectionId);
    query.addBindValue(addedAt);
    return execChecked(query, errorOut);
}

bool addBooksToCollection(QSqlDatabase &db, const QList<QPair<int, int>> &bookCollectionPairs, qint64 addedAt,
                          QString *errorOut) {
    if (bookCollectionPairs.isEmpty())
        return true;
    LibrarySavepoint sp(db, "batch_collection_add");
    if (!sp.isActive()) {
        setError(errorOut, db.lastError().text());
        return false;
    }
    QSqlQuery query(db);
    query.prepare(
        QStringLiteral("INSERT OR IGNORE INTO book_collections (book_id, collection_id, added_at) VALUES (?, ?, ?)"));
    for (const auto &[bookId, collectionId] : bookCollectionPairs) {
        query.bindValue(0, bookId);
        query.bindValue(1, collectionId);
        query.bindValue(2, addedAt);
        if (!execChecked(query, errorOut))
            return false;
    }
    if (!sp.commit()) {
        setError(errorOut, db.lastError().text());
        return false;
    }
    return true;
}

bool removeBookFromCollection(QSqlDatabase &db, int bookId, int collectionId, QString *errorOut) {
    QSqlQuery query(db);
    query.prepare(QStringLiteral("DELETE FROM book_collections WHERE book_id = ? AND collection_id = ?"));
    query.addBindValue(bookId);
    query.addBindValue(collectionId);
    return execChecked(query, errorOut);
}

}  // namespace LibrarySchema
