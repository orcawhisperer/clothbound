#include <QtTest>

#include "tsan_shims.h"

#include "ai/aiservices.h"
#include "ai/booksearch.h"
#include "ai/companion.h"
#include "ai/gemini.h"
#include "ai/illustrator.h"
#include "ai/keystore.h"
#include "ai/localsetup.h"
#include "app/qmlsingletons.h"
#include "app/theme.h"
#include "app/translator.h"
#include "audio/audiocache.h"
#include "audio/narration.h"
#include "formats/bookscheme.h"
#include "formats/coverprovider.h"
#include "library/library.h"
#include "library/libraryindex.h"
#include "library/librarymodel.h"
#include "library/libraryschema.h"
#include "library/marks.h"
#include "library/syncbridge.h"
#include "mcp/libraryqueryservice.h"
#include "reader/reader.h"
#include "testbooks.h"

#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlError>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QUrl>
#include <memory>

namespace {

QByteArray makeNamedEpub(const QByteArray &title, const QByteArray &author, const QByteArray &body,
                         const QByteArray &series = {}, double seriesIndex = 0.0) {
    QByteArray seriesMeta;
    if (!series.isEmpty()) {
        seriesMeta = "<meta name=\"calibre:series\" content=\"" + series + "\"/>"
                     "<meta name=\"calibre:series_index\" content=\"" + QByteArray::number(seriesIndex) + "\"/>";
    }
    const QByteArray opf =
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
        "<package version=\"2.0\" xmlns=\"http://www.idpf.org/opf\">\n"
        "  <metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">\n"
        "    <dc:title>" + title + "</dc:title>\n"
        "    <dc:creator>" + author + "</dc:creator>\n"
        "    <dc:language>en</dc:language>\n" +
        seriesMeta +
        "  </metadata>\n"
        "  <manifest>\n"
        "    <item id=\"ch1\" href=\"ch1.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
        "  </manifest>\n"
        "  <spine><itemref idref=\"ch1\"/></spine>\n"
        "</package>";
    return TestBooks::epub({
        {QStringLiteral("OEBPS/content.opf"), opf},
        {QStringLiteral("OEBPS/ch1.xhtml"), TestBooks::chapter(title, body)},
    });
}

int countRows(QSqlDatabase &db, const QString &table, int bookId = -1) {
    QSqlQuery q(db);
    if (bookId >= 0) {
        q.prepare(QStringLiteral("SELECT COUNT(*) FROM %1 WHERE book_id = ?").arg(table));
        q.addBindValue(bookId);
        return q.exec() && q.next() ? q.value(0).toInt() : -1;
    }
    return q.exec(QStringLiteral("SELECT COUNT(*) FROM %1").arg(table)) && q.next() ? q.value(0).toInt() : -1;
}

bool hasCascadeFkToBooks(QSqlDatabase &db, const QString &table) {
    QSqlQuery q(db);
    if (!q.exec(QStringLiteral("PRAGMA foreign_key_list(%1)").arg(table)))
        return false;
    while (q.next()) {
        const QString refTable = q.value(2).toString();
        const QString fromCol = q.value(3).toString();
        const QString toCol = q.value(4).toString();
        const QString onDelete = q.value(6).toString();
        if (refTable == QLatin1String("books") && fromCol == QLatin1String("book_id") &&
            toCol == QLatin1String("id") && onDelete.compare(QLatin1String("CASCADE"), Qt::CaseInsensitive) == 0) {
            return true;
        }
    }
    return false;
}

bool hasIndex(QSqlDatabase &db, const QString &indexName) {
    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT 1 FROM sqlite_master WHERE type = 'index' AND name = ?"));
    q.addBindValue(indexName);
    return q.exec() && q.next();
}

}  // namespace

class W8StoragePaletteTests : public QObject {
    Q_OBJECT

private:
    QTemporaryDir m_xdgConfigDir;

private slots:
    void initTestCase() {
        QVERIFY(m_xdgConfigDir.isValid());
        // Isolate process env once before any worker threads spawn (TSan-safe:
        // never call qputenv/qunsetenv after background pools exist).
        qputenv("CLOTHBOUND_MUTE", "1");
        qputenv("XDG_CONFIG_HOME", m_xdgConfigDir.path().toUtf8());
    }

    // 1. SQLite v4 -> v5 migration: orphan pruning, data preservation, index
    //    recreation, ON DELETE CASCADE across all 5 child tables, FK enforcement.
    void v4ToV5MigrationCascadeAndOrphanCleanup() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dataDir = dir.filePath(QStringLiteral("data"));
        const QString cacheDir = dir.filePath(QStringLiteral("cache"));
        QVERIFY(QDir().mkpath(dataDir));
        const QString dbPath = dataDir + QStringLiteral("/library.sqlite");

        // Seed an exact v4 database (NO foreign keys on the 4 child tables) with
        // valid rows for books 1 & 2 PLUS orphaned rows pointing to nonexistent book 9999.
        const QString seedConn = QStringLiteral("w8-seed-v4");
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), seedConn);
            db.setDatabaseName(dbPath);
            QVERIFY(db.open());
            QSqlQuery q(db);
            QVERIFY(q.exec(QStringLiteral("PRAGMA foreign_keys = OFF")));
            QVERIFY(q.exec(QStringLiteral("CREATE TABLE meta (key TEXT PRIMARY KEY, value TEXT)")));
            QVERIFY(q.exec(QStringLiteral(
                "CREATE TABLE folders (id INTEGER PRIMARY KEY, path TEXT UNIQUE NOT NULL, added_at INTEGER NOT NULL)")));
            QVERIFY(q.exec(QStringLiteral(
                "CREATE TABLE books ("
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
                " fingerprint TEXT NOT NULL DEFAULT '', want_at INTEGER NOT NULL DEFAULT 0, listened_at INTEGER NOT NULL DEFAULT 0)")));
            QVERIFY(q.exec(QStringLiteral("CREATE INDEX books_work ON books (work_key)")));
            QVERIFY(q.exec(QStringLiteral("CREATE INDEX books_fingerprint ON books (fingerprint)")));
            QVERIFY(q.exec(QStringLiteral(
                "CREATE TABLE chapter_lengths (book_id INTEGER NOT NULL, chapter INTEGER NOT NULL,"
                " length INTEGER NOT NULL, PRIMARY KEY (book_id, chapter))")));
            QVERIFY(q.exec(QStringLiteral(
                "CREATE TABLE annotations ("
                " id INTEGER PRIMARY KEY, book_id INTEGER NOT NULL, kind TEXT NOT NULL,"
                " chapter INTEGER NOT NULL DEFAULT 0, start INTEGER NOT NULL DEFAULT 0, finish INTEGER NOT NULL DEFAULT 0,"
                " text TEXT NOT NULL DEFAULT '', note TEXT NOT NULL DEFAULT '', color TEXT NOT NULL DEFAULT '',"
                " label TEXT NOT NULL DEFAULT '', created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL,"
                " prefix TEXT NOT NULL DEFAULT '', suffix TEXT NOT NULL DEFAULT '')")));
            QVERIFY(q.exec(QStringLiteral("CREATE INDEX annotations_book ON annotations (book_id)")));
            QVERIFY(q.exec(QStringLiteral("CREATE INDEX annotations_updated ON annotations (updated_at DESC)")));
            QVERIFY(q.exec(QStringLiteral(
                "CREATE TABLE reading_days (book_id INTEGER NOT NULL, day TEXT NOT NULL,"
                " seconds INTEGER NOT NULL DEFAULT 0, PRIMARY KEY (book_id, day))")));
            QVERIFY(q.exec(QStringLiteral(
                "CREATE TABLE book_settings (book_id INTEGER NOT NULL, key TEXT NOT NULL, value TEXT NOT NULL,"
                " PRIMARY KEY (book_id, key))")));
            QVERIFY(q.exec(QStringLiteral(
                "CREATE TABLE collections (id INTEGER PRIMARY KEY, name TEXT UNIQUE NOT NULL COLLATE NOCASE, created_at INTEGER NOT NULL)")));
            QVERIFY(q.exec(QStringLiteral(
                "CREATE TABLE book_collections ("
                " book_id INTEGER NOT NULL, collection_id INTEGER NOT NULL, added_at INTEGER NOT NULL,"
                " PRIMARY KEY (book_id, collection_id),"
                " FOREIGN KEY (book_id) REFERENCES books(id) ON DELETE CASCADE,"
                " FOREIGN KEY (collection_id) REFERENCES collections(id) ON DELETE CASCADE)")));
            QVERIFY(q.exec(QStringLiteral("CREATE INDEX book_collections_col ON book_collections (collection_id)")));
            QVERIFY(q.exec(QStringLiteral("CREATE INDEX book_collections_book ON book_collections (book_id)")));

            // Insert 2 real books and 1 collection.
            QVERIFY(q.exec(QStringLiteral(
                "INSERT INTO books (id, path, format, title, sort_title, author, sort_author, work_key, added_at) "
                "VALUES (1, '/v4/book1.epub', 'epub', 'Book One', 'book one', 'Author A', 'a, author', 'wk1', 100)")));
            QVERIFY(q.exec(QStringLiteral(
                "INSERT INTO books (id, path, format, title, sort_title, author, sort_author, work_key, added_at) "
                "VALUES (2, '/v4/book2.epub', 'epub', 'Book Two', 'book two', 'Author B', 'b, author', 'wk2', 200)")));
            QVERIFY(q.exec(QStringLiteral("INSERT INTO collections (id, name, created_at) VALUES (10, 'Favorites', 100)")));

            // Seed valid child rows for book 1 & book 2, plus orphaned rows for book 9999.
            for (const int bid : {1, 2, 9999}) {
                QVERIFY(q.exec(QStringLiteral("INSERT INTO chapter_lengths (book_id, chapter, length) VALUES (%1, 0, 1200), (%1, 1, 2400)").arg(bid)));
                QVERIFY(q.exec(QStringLiteral(
                    "INSERT INTO annotations (id, book_id, kind, chapter, start, finish, text, note, color, label, created_at, updated_at, prefix, suffix) "
                    "VALUES (%1, %2, 'highlight', 0, 10, 30, 'quote %2', 'note %2', 'yellow', 'Ch 1', 100, 200, 'pre %2', 'suf %2')")
                                   .arg(bid == 9999 ? 99 : bid * 10)
                                   .arg(bid)));
                QVERIFY(q.exec(QStringLiteral("INSERT INTO reading_days (book_id, day, seconds) VALUES (%1, '2026-07-01', 300)").arg(bid)));
                QVERIFY(q.exec(QStringLiteral("INSERT INTO book_settings (book_id, key, value) VALUES (%1, 'voiceName', 'Kokoro')").arg(bid)));
                QVERIFY(q.exec(QStringLiteral("INSERT INTO book_collections (book_id, collection_id, added_at) VALUES (%1, 10, 100)").arg(bid)));
            }

            QVERIFY(q.exec(QStringLiteral("INSERT INTO meta (key, value) VALUES ('schema', '4')")));
            QVERIFY(q.exec(QStringLiteral("PRAGMA user_version = 4")));
            db.close();
        }
        QSqlDatabase::removeDatabase(seedConn);

        // Open via Library -> must atomically migrate v4 -> v7 (v5 FK cascade + v6 indexes + v7 overrides/UUIDs).
        Library lib(dataDir, cacheDir);
        QVERIFY2(lib.open(), qPrintable(lib.errorString()));
        QCOMPARE(LibrarySchema::kLatestVersion, 7);
        QCOMPARE(lib.schemaVersion(), 7);
        QCOMPARE(LibrarySavepoint::activeDepth(), 0);

        QSqlDatabase db = lib.database();
        {
            QSqlQuery fkOn(db);
            QVERIFY(fkOn.exec(QStringLiteral("PRAGMA foreign_keys")) && fkOn.next());
            QCOMPARE(fkOn.value(0).toInt(), 1);
        }
        {
            QSqlQuery fkChk(db);
            QVERIFY(fkChk.exec(QStringLiteral("PRAGMA foreign_key_check")));
            QVERIFY(!fkChk.next());
        }
        {
            QSqlQuery metaQ(db);
            QVERIFY(metaQ.exec(QStringLiteral("SELECT value FROM meta WHERE key = 'schema'")) && metaQ.next());
            QCOMPARE(metaQ.value(0).toString(), QStringLiteral("7"));
        }

        // Verify CASCADE foreign keys exist on all 6 child tables (including v7 book_overrides)
        // and all v5/v6/v7 indexes exist.
        const QStringList childTables = {
            QStringLiteral("annotations"),
            QStringLiteral("chapter_lengths"),
            QStringLiteral("reading_days"),
            QStringLiteral("book_settings"),
            QStringLiteral("book_collections"),
        };
        for (const QString &table : childTables)
            QVERIFY2(hasCascadeFkToBooks(db, table), qPrintable(table));
        QVERIFY(hasCascadeFkToBooks(db, QStringLiteral("book_overrides")));
        QVERIFY(hasIndex(db, QStringLiteral("annotations_book")));
        QVERIFY(hasIndex(db, QStringLiteral("annotations_updated")));
        QVERIFY(hasIndex(db, QStringLiteral("idx_book_settings_key")));
        QVERIFY(hasIndex(db, QStringLiteral("idx_reading_days_day")));
        QVERIFY(hasIndex(db, QStringLiteral("idx_annotations_uuid")));

        // Verify all orphans (book_id = 9999) were pruned, while valid data for books 1 & 2 survived intact
        // and v7 backfilled deterministic non-empty RFC 4122 UUIDs on legacy annotations.
        for (const QString &table : childTables) {
            QCOMPARE(countRows(db, table, 9999), 0);
            QVERIFY2(countRows(db, table, 1) > 0, qPrintable(table));
            QVERIFY2(countRows(db, table, 2) > 0, qPrintable(table));
        }
        {
            QSqlQuery ann(db);
            QVERIFY(ann.exec(QStringLiteral("SELECT id, text, note, prefix, suffix, uuid FROM annotations WHERE book_id = 2")));
            QVERIFY(ann.next());
            QCOMPARE(ann.value(0).toInt(), 20);
            QCOMPARE(ann.value(1).toString(), QStringLiteral("quote 2"));
            QCOMPARE(ann.value(2).toString(), QStringLiteral("note 2"));
            QCOMPARE(ann.value(3).toString(), QStringLiteral("pre 2"));
            QCOMPARE(ann.value(4).toString(), QStringLiteral("suf 2"));
            const QString uuid = ann.value(5).toString();
            static const QRegularExpression uuidRe(
                QStringLiteral("^[0-9a-f]{8}-[0-9a-f]{4}-5[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$"));
            QVERIFY2(uuidRe.match(uuid).hasMatch(), qPrintable(uuid));
        }

        // Direct SQL delete of book 1 must cascade across ALL 5 child tables without touching book 2.
        {
            QSqlQuery del(db);
            QVERIFY2(del.exec(QStringLiteral("DELETE FROM books WHERE id = 1")), qPrintable(del.lastError().text()));
        }
        for (const QString &table : childTables) {
            QCOMPARE(countRows(db, table, 1), 0);
            QVERIFY2(countRows(db, table, 2) > 0, qPrintable(table));
        }

        // Foreign key enforcement rejects inserting child rows for a nonexistent book_id.
        {
            QSqlQuery bad(db);
            QVERIFY(!bad.exec(QStringLiteral("INSERT INTO book_settings (book_id, key, value) VALUES (7777, 'k', 'v')")));
            QVERIFY(!bad.exec(QStringLiteral("INSERT INTO chapter_lengths (book_id, chapter, length) VALUES (7777, 0, 10)")));
            QVERIFY(!bad.exec(QStringLiteral("INSERT INTO reading_days (book_id, day, seconds) VALUES (7777, '2026-07-02', 10)")));
            QVERIFY(!bad.exec(QStringLiteral(
                "INSERT INTO annotations (book_id, kind, text, created_at, updated_at) VALUES (7777, 'bookmark', 'x', 1, 1)")));
        }
    }

    // 2. Fail-closed user_version > 7 (8 and 99) for both open() and openReadOnly(),
    //    plus pre-v1 -> v7 full migration chain.
    void failClosedFutureVersionAndLegacyUpgrade() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dataDir = dir.filePath(QStringLiteral("data"));
        const QString cacheDir = dir.filePath(QStringLiteral("cache"));
        const QString dbPath = dataDir + QStringLiteral("/library.sqlite");

        {
            Library lib(dataDir, cacheDir);
            QVERIFY(lib.open());
            QCOMPARE(lib.schemaVersion(), 7);
        }

        // Bump user_version to 8 (immediately above kLatestVersion = 7): must fail closed.
        for (const int futureVer : {8, 99}) {
            const QString conn = QStringLiteral("w8-future-%1").arg(futureVer);
            {
                QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
                db.setDatabaseName(dbPath);
                QVERIFY(db.open());
                QSqlQuery q(db);
                QVERIFY(q.exec(QStringLiteral("PRAGMA user_version = %1").arg(futureVer)));
                db.close();
            }
            QSqlDatabase::removeDatabase(conn);

            Library rw(dataDir, cacheDir);
            QVERIFY(!rw.open());
            QVERIFY2(rw.errorString().contains(QString::number(futureVer)), qPrintable(rw.errorString()));
            QVERIFY2(rw.errorString().contains(QStringLiteral("7")), qPrintable(rw.errorString()));

            Library ro(dataDir, cacheDir);
            QVERIFY(!ro.openReadOnly(dbPath));
            QVERIFY2(ro.errorString().contains(QString::number(futureVer)), qPrintable(ro.errorString()));
            QVERIFY2(ro.errorString().contains(QStringLiteral("7")), qPrintable(ro.errorString()));
        }

        // Reset back to 7 and confirm openReadOnly succeeds.
        {
            const QString conn = QStringLiteral("w8-reset-v7");
            {
                QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
                db.setDatabaseName(dbPath);
                QVERIFY(db.open());
                QSqlQuery q(db);
                QVERIFY(q.exec(QStringLiteral("PRAGMA user_version = 7")));
                db.close();
            }
            QSqlDatabase::removeDatabase(conn);

            Library ro(dataDir, cacheDir);
            QVERIFY2(ro.openReadOnly(dbPath), qPrintable(ro.errorString()));
            QCOMPARE(ro.schemaVersion(), 7);
        }

        // Pre-v1 (user_version = 0) legacy DB migrates cleanly 0 -> 1 -> 2 -> 3 -> 4 -> 5 -> 6 -> 7
        // preserving legacy rows, enforcing ON DELETE CASCADE, creating v6/v7 indexes, and backfilling UUIDs.
        const QString legData = dir.filePath(QStringLiteral("legacy-data"));
        const QString legCache = dir.filePath(QStringLiteral("legacy-cache"));
        QVERIFY(QDir().mkpath(legData));
        const QString legDb = legData + QStringLiteral("/library.sqlite");
        {
            const QString conn = QStringLiteral("w8-legacy-v0");
            {
                QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
                db.setDatabaseName(legDb);
                QVERIFY(db.open());
                QSqlQuery q(db);
                QVERIFY(q.exec(QStringLiteral("CREATE TABLE meta (key TEXT PRIMARY KEY, value TEXT)")));
                QVERIFY(q.exec(QStringLiteral(
                    "CREATE TABLE folders (id INTEGER PRIMARY KEY, path TEXT UNIQUE NOT NULL, added_at INTEGER NOT NULL)")));
                QVERIFY(q.exec(QStringLiteral(
                    "CREATE TABLE books ("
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
                    " hidden INTEGER NOT NULL DEFAULT 0, loose INTEGER NOT NULL DEFAULT 0)")));
                QVERIFY(q.exec(QStringLiteral(
                    "CREATE TABLE annotations ("
                    " id INTEGER PRIMARY KEY, book_id INTEGER NOT NULL, kind TEXT NOT NULL,"
                    " chapter INTEGER NOT NULL DEFAULT 0, start INTEGER NOT NULL DEFAULT 0, finish INTEGER NOT NULL DEFAULT 0,"
                    " text TEXT NOT NULL DEFAULT '', note TEXT NOT NULL DEFAULT '', color TEXT NOT NULL DEFAULT '',"
                    " label TEXT NOT NULL DEFAULT '', created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL)")));
                QVERIFY(q.exec(QStringLiteral(
                    "INSERT INTO books (id, path, format, title, sort_title, work_key, added_at) "
                    "VALUES (1, '/v0/a.epub', 'epub', 'Legacy V0', 'legacy v0', 'wk0', 100)")));
                QVERIFY(q.exec(QStringLiteral(
                    "INSERT INTO annotations (id, book_id, kind, text, note, created_at, updated_at) "
                    "VALUES (5, 1, 'highlight', 'v0 quote', 'v0 note', 100, 100)")));
                QVERIFY(q.exec(QStringLiteral("PRAGMA user_version = 0")));
                db.close();
            }
            QSqlDatabase::removeDatabase(conn);

            Library migrated(legData, legCache);
            QVERIFY2(migrated.open(), qPrintable(migrated.errorString()));
            QCOMPARE(migrated.schemaVersion(), 7);
            QCOMPARE(migrated.record(1).title, QStringLiteral("Legacy V0"));
            QSqlDatabase db = migrated.database();
            QVERIFY(hasCascadeFkToBooks(db, QStringLiteral("annotations")));
            QVERIFY(hasCascadeFkToBooks(db, QStringLiteral("chapter_lengths")));
            QVERIFY(hasCascadeFkToBooks(db, QStringLiteral("reading_days")));
            QVERIFY(hasCascadeFkToBooks(db, QStringLiteral("book_settings")));
            QVERIFY(hasCascadeFkToBooks(db, QStringLiteral("book_overrides")));
            QVERIFY(hasIndex(db, QStringLiteral("idx_book_settings_key")));
            QVERIFY(hasIndex(db, QStringLiteral("idx_reading_days_day")));
            QVERIFY(hasIndex(db, QStringLiteral("idx_annotations_uuid")));
            QVERIFY(hasCascadeFkToBooks(db, QStringLiteral("book_collections")));
            QCOMPARE(countRows(db, QStringLiteral("annotations"), 1), 1);
            {
                QSqlQuery uq(db);
                QVERIFY(uq.exec(QStringLiteral("SELECT uuid FROM annotations WHERE id = 5")) && uq.next());
                QVERIFY(!uq.value(0).toString().isEmpty());
            }
            QSqlQuery del(db);
            QVERIFY(del.exec(QStringLiteral("DELETE FROM books WHERE id = 1")));
            QCOMPARE(countRows(db, QStringLiteral("annotations"), 1), 0);
        }
    }

    // 3. Shared Library / WorksModel canonical BookRecord store (zero duplicate
    //    QHash<int, BookRecord> copy) + standalone WorksModel without Library.
    void sharedLibraryWorksModelStoreAndStandalone() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dataDir = dir.filePath(QStringLiteral("data"));
        const QString cacheDir = dir.filePath(QStringLiteral("cache"));

        const QString epubA = dir.filePath(QStringLiteral("alpha.epub"));
        const QString epubB = dir.filePath(QStringLiteral("beta.epub"));
        QVERIFY(TestBooks::write(epubA, makeNamedEpub("Alpha Signal", "Ada Lovelace", "<p>First book text.</p>",
                                                      "Chronicles", 1.0)));
        QVERIFY(TestBooks::write(epubB, makeNamedEpub("Beta Signal", "Grace Hopper", "<p>Second book text.</p>",
                                                      "Chronicles", 2.0)));

        Library library(dataDir, cacheDir);
        QVERIFY(library.open());
        WorksModel *works = library.works();
        QVERIFY(works != nullptr);
        QVERIFY(works->usesLibraryStore());
        QCOMPARE(works->ownedBookCount(), qsizetype(0));

        const int idA = library.addBookFile(epubA);
        const int idB = library.addBookFile(epubB);
        QVERIFY(idA > 0 && idB > 0);
        QCOMPARE(works->count(), 2);
        QVERIFY(works->usesLibraryStore());
        QCOMPARE(works->ownedBookCount(), qsizetype(0));

        // Canonical pointer check: bookRecord() points directly into bookRecords().
        const BookRecord *ptrA = library.bookRecord(idA);
        QVERIFY(ptrA != nullptr);
        QCOMPARE(ptrA, &library.bookRecords().constFind(idA).value());
        QCOMPARE(library.bookRecord(99999), nullptr);

        // In-place savePosition under "recent" sort emits targeted single-row dataChanged (0 modelReset).
        library.markOpened(idA);
        library.markOpened(idB);
        QTest::qWait(80);
        works->setSortOrder(QStringLiteral("recent"));
        QSignalSpy resetSpy(works, &QAbstractItemModel::modelReset);
        QSignalSpy dataSpy(works, &QAbstractItemModel::dataChanged);
        library.savePosition(idA, QStringLiteral(R"({"chapter":0,"offset":12})"), 0.25);
        QCOMPARE(resetSpy.count(), 0);
        QCOMPARE(dataSpy.count(), 1);
        QCOMPARE(works->data(works->index(works->rowOfBook(idA)), WorksModel::ProgressRole).toDouble(), 0.25);
        QCOMPARE(works->ownedBookCount(), qsizetype(0));

        // Under "progress" sort, advancing idA past idB re-sorts accurately using previous-record diff.
        library.savePosition(idB, QStringLiteral(R"({"chapter":0,"offset":30})"), 0.50);
        works->setSortOrder(QStringLiteral("progress"));
        QCOMPARE(works->get(0).value(QStringLiteral("bookId")).toInt(), idB);
        QCOMPARE(works->get(1).value(QStringLiteral("bookId")).toInt(), idA);

        library.savePosition(idA, QStringLiteral(R"({"chapter":0,"offset":90})"), 0.85);
        QCOMPARE(works->get(0).value(QStringLiteral("bookId")).toInt(), idA);
        QCOMPARE(works->get(1).value(QStringLiteral("bookId")).toInt(), idB);
        QCOMPARE(works->ownedBookCount(), qsizetype(0));

        // Shelf & series filters remain consistent with Library mutations.
        library.setFinished(idB, true);
        QTest::qWait(80);
        works->setStatusFilter(QStringLiteral("finished"));
        QCOMPARE(works->count(), 1);
        QCOMPARE(works->get(0).value(QStringLiteral("bookId")).toInt(), idB);
        QCOMPARE(works->ownedBookCount(), qsizetype(0));

        // Standalone WorksModel without a Library (using setBooks(QList<BookRecord>)).
        WorksModel standalone(nullptr);
        QVERIFY(!standalone.usesLibraryStore());
        BookRecord r1, r2, r3;
        r1.id = 101;
        r1.title = QStringLiteral("Gödel, Escher, Bach");
        r1.sortTitle = QStringLiteral("godel, escher, bach");
        r1.author = QStringLiteral("Douglas Hofstadter");
        r1.sortAuthor = QStringLiteral("hofstadter, douglas");
        r1.format = QStringLiteral("epub");
        r1.workKey = QStringLiteral("geb");
        r1.series = QStringLiteral("Mind");
        r1.seriesIndex = 1.0;
        r1.progress = 0.2;
        r1.openedAt = 100;
        r1.addedAt = 100;

        r2.id = 102;
        r2.title = QStringLiteral("The Art of Computer Programming");
        r2.sortTitle = QStringLiteral("art of computer programming");
        r2.author = QStringLiteral("Donald Knuth");
        r2.sortAuthor = QStringLiteral("knuth, donald");
        r2.format = QStringLiteral("pdf");
        r2.workKey = QStringLiteral("taocp");
        r2.progress = 0.7;
        r2.openedAt = 200;
        r2.addedAt = 200;

        r3.id = 103;
        r3.title = QStringLiteral("Hidden Draft");
        r3.sortTitle = QStringLiteral("hidden draft");
        r3.format = QStringLiteral("epub");
        r3.hidden = true;

        standalone.setBooks(QList<BookRecord>{r1, r2, r3});
        QVERIFY(!standalone.usesLibraryStore());
        QCOMPARE(standalone.ownedBookCount(), qsizetype(3));
        QCOMPARE(standalone.count(), 2);
        QCOMPARE(standalone.get(0).value(QStringLiteral("bookId")).toInt(), 102);

        standalone.setSearchText(QStringLiteral("godel"));
        QCOMPARE(standalone.count(), 1);
        QCOMPARE(standalone.get(0).value(QStringLiteral("bookId")).toInt(), 101);

        standalone.setSearchText(QString());
        standalone.setSortOrder(QStringLiteral("progress"));
        QCOMPARE(standalone.get(0).value(QStringLiteral("bookId")).toInt(), 102);
        r1.progress = 0.9;
        standalone.updateBook(r1);
        QCOMPARE(standalone.get(0).value(QStringLiteral("bookId")).toInt(), 101);
        QCOMPARE(standalone.data(standalone.index(0), WorksModel::MinutesLeftRole).toInt(), 0);
    }

    // 4. Off-GUI-thread searchPaletteAsync: books (diacritics/fuzzy) + FTS5
    //    passages + annotations marks + scoping + stale-request cancellation +
    //    read-only safety + immediate-destroy safety.
    void offGuiThreadPaletteSearchAndCancellation() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dataDir = dir.filePath(QStringLiteral("data"));
        const QString cacheDir = dir.filePath(QStringLiteral("cache"));

        const QString epub1 = dir.filePath(QStringLiteral("miserables.epub"));
        const QString epub2 = dir.filePath(QStringLiteral("lantern.epub"));
        const QString epub3 = dir.filePath(QStringLiteral("uber.epub"));
        QVERIFY(TestBooks::write(
            epub1, makeNamedEpub("Les Misérables", "Victor Hugo",
                                 "<p>Jean Valjean crossed the Paris barricades under autumn stars.</p>")));
        QVERIFY(TestBooks::write(
            epub2, makeNamedEpub("The Lantern Keeper", "Eleanor Vance",
                                 "<p>The lantern keeper walked along the weathered basalt seawall watching northern fog.</p>")));
        QVERIFY(TestBooks::write(
            epub3, makeNamedEpub("Über die Liebe", "Rainer Maria Rilke",
                                 "<p>Ein ruhiger Abend am Meer mit fernen Glocken.</p>")));

        Library library(dataDir, cacheDir);
        QVERIFY(library.open());
        const int id1 = library.addBookFile(epub1);
        const int id2 = library.addBookFile(epub2);
        const int id3 = library.addBookFile(epub3);
        QVERIFY(id1 > 0 && id2 > 0 && id3 > 0);

        // Index books into cacheDir/index.sqlite for FTS5 passage search.
        const QString idxPath = cacheDir + QStringLiteral("/index.sqlite");
        LibraryIndex libraryIndex(idxPath);
        QVERIFY(libraryIndex.available());
        QVERIFY(LibraryIndex::indexBook(idxPath, {id1, epub1, QStringLiteral("epub"), 100}));
        QVERIFY(LibraryIndex::indexBook(idxPath, {id2, epub2, QStringLiteral("epub"), 100}));
        QVERIFY(LibraryIndex::indexBook(idxPath, {id3, epub3, QStringLiteral("epub"), 100}));

        // Add annotations in both book 1 and book 2 to verify mark search and currentBookId boost.
        Marks marks(&library);
        marks.setBook(id1);
        const int m1 = marks.addHighlight(0, 0, 20, QStringLiteral("Paris barricades"), QStringLiteral("yellow"),
                                          QStringLiteral("Ch 1"));
        QVERIFY(m1 > 0);
        marks.setNote(m1, QStringLiteral("shared motif marginalia"));

        marks.setBook(id2);
        const int m2 = marks.addHighlight(0, 4, 24, QStringLiteral("basalt seawall"), QStringLiteral("blue"),
                                          QStringLiteral("Ch 1"));
        QVERIFY(m2 > 0);
        marks.setNote(m2, QStringLiteral("shared motif marginalia"));

        QSignalSpy readySpy(&library, &Library::paletteSearchReady);

        // 4a. Normalized diacritic-insensitive fuzzy book match runs asynchronously off GUI thread.
        const int reqBooks = library.searchPaletteAsync(QStringLiteral("miserables"), 0);
        QVERIFY(reqBooks > 0);
        QCOMPARE(readySpy.count(), 0);  // Must deliver via QueuedConnection, never synchronously inline!
        QTRY_COMPARE_WITH_TIMEOUT(readySpy.count(), 1, 5000);
        {
            const QList<QVariant> args = readySpy.takeFirst();
            QCOMPARE(args.at(0).toInt(), reqBooks);
            const QVariantMap res = args.at(1).toMap();
            const QVariantList books = res.value(QStringLiteral("books")).toList();
            QVERIFY(!books.isEmpty());
            QCOMPARE(books.first().toMap().value(QStringLiteral("id")).toInt(), id1);
            QCOMPARE(books.first().toMap().value(QStringLiteral("title")).toString(), QStringLiteral("Les Misérables"));
        }

        // 4b. Combined FTS5 passage search + annotations mark search.
        const int reqPassage = library.searchPaletteAsync(QStringLiteral("basalt seawall"), id2);
        QTRY_COMPARE_WITH_TIMEOUT(readySpy.count(), 1, 5000);
        {
            const QList<QVariant> args = readySpy.takeFirst();
            QCOMPARE(args.at(0).toInt(), reqPassage);
            const QVariantMap res = args.at(1).toMap();
            const QVariantList passages = res.value(QStringLiteral("passages")).toList();
            QVERIFY(!passages.isEmpty());
            const QVariantMap p = passages.first().toMap();
            QCOMPARE(p.value(QStringLiteral("bookId")).toInt(), id2);
            QCOMPARE(p.value(QStringLiteral("chapter")).toInt(), 0);
            QVERIFY(p.value(QStringLiteral("offset")).toDouble() > 0.0);
            QCOMPARE(p.value(QStringLiteral("bookTitle")).toString(), QStringLiteral("The Lantern Keeper"));

            const QVariantList foundMarks = res.value(QStringLiteral("marks")).toList();
            QVERIFY(!foundMarks.isEmpty());
            QCOMPARE(foundMarks.first().toMap().value(QStringLiteral("bookId")).toInt(), id2);
        }

        // 4c. currentBookId boosts active book's matching mark ahead of other books.
        const int reqBoost = library.searchPaletteAsync(QStringLiteral("shared motif marginalia"), id1);
        QTRY_COMPARE_WITH_TIMEOUT(readySpy.count(), 1, 5000);
        {
            const QList<QVariant> args = readySpy.takeFirst();
            QCOMPARE(args.at(0).toInt(), reqBoost);
            const QVariantMap res = args.at(1).toMap();
            const QVariantList foundMarks = res.value(QStringLiteral("marks")).toList();
            QCOMPARE(foundMarks.size(), 2);
            QCOMPARE(foundMarks.first().toMap().value(QStringLiteral("bookId")).toInt(), id1);
        }

        // 4d. scopeBookId restricts passages and marks to one book and omits cross-book books list.
        const int reqScoped = library.searchPaletteAsync(QStringLiteral("barricades"), id2, 6, 6, 6, id2,
                                                         QStringLiteral("all"), idxPath);
        QTRY_COMPARE_WITH_TIMEOUT(readySpy.count(), 1, 5000);
        {
            const QVariantMap res = readySpy.takeFirst().at(1).toMap();
            QCOMPARE(res.value(QStringLiteral("requestId")).toInt(), reqScoped);
            QVERIFY(res.value(QStringLiteral("books")).toList().isEmpty());
            QVERIFY(res.value(QStringLiteral("passages")).toList().isEmpty());
            QVERIFY(res.value(QStringLiteral("marks")).toList().isEmpty());
        }

        // 4e. Rapid-fire stale-request cancellation: only the final generation may emit.
        int lastReq = 0;
        for (int i = 0; i < 30; ++i) {
            const QString q = (i % 2 == 0) ? QStringLiteral("lantern") : QStringLiteral("barricades");
            lastReq = library.searchPaletteAsync(q, 0);
        }
        lastReq = library.searchPaletteAsync(QStringLiteral("uber"), 0);
        QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() >= 1, 5000);
        QTest::qWait(80);
        QCOMPARE(readySpy.count(), 1);
        {
            const QList<QVariant> args = readySpy.takeFirst();
            QCOMPARE(args.at(0).toInt(), lastReq);
            const QVariantMap res = args.at(1).toMap();
            QCOMPARE(res.value(QStringLiteral("query")).toString(), QStringLiteral("uber"));
            const QVariantList books = res.value(QStringLiteral("books")).toList();
            QVERIFY(!books.isEmpty());
            QCOMPARE(books.first().toMap().value(QStringLiteral("id")).toInt(), id3);
        }

        // 4f. Explicit cancelPaletteSearch() suppresses emission.
        library.searchPaletteAsync(QStringLiteral("lantern"), 0);
        library.cancelPaletteSearch();
        QTest::qWait(80);
        QCOMPARE(readySpy.count(), 0);

        // 4g. Read-only Library supports searchPaletteAsync without touching disk.
        {
            Library ro(dataDir, cacheDir);
            QVERIFY2(ro.openReadOnly(dataDir + QStringLiteral("/library.sqlite")), qPrintable(ro.errorString()));
            QSignalSpy roSpy(&ro, &Library::paletteSearchReady);
            const int roReq = ro.searchPaletteAsync(QStringLiteral("basalt seawall"), id2);
            QTRY_COMPARE_WITH_TIMEOUT(roSpy.count(), 1, 5000);
            const QVariantMap res = roSpy.takeFirst().at(1).toMap();
            QCOMPARE(res.value(QStringLiteral("requestId")).toInt(), roReq);
            QVERIFY(!res.value(QStringLiteral("passages")).toList().isEmpty());
            QVERIFY(!res.value(QStringLiteral("marks")).toList().isEmpty());
        }

        // 4h. Immediate destruction while async searches are queued/in-flight joins cleanly via waitForDone().
        {
            Library ephemeral(dataDir, cacheDir);
            QVERIFY(ephemeral.open());
            for (int i = 0; i < 12; ++i)
                ephemeral.searchPaletteAsync(QStringLiteral("basalt seawall"), 0);
        }
    }

    // 5. Live CommandPalette.qml async wiring + zero QML warnings + zero sync
    //    libraryIndex.search() / marks.searchAll() on GUI thread.
    void commandPaletteQmlAsyncWiring() {
        const QString srcRoot = QFileInfo(QFINDTESTDATA("../src")).canonicalFilePath();
        QVERIFY(!srcRoot.isEmpty());

        QFile qmlFile(srcRoot + QStringLiteral("/ui/CommandPalette.qml"));
        QVERIFY(qmlFile.open(QIODevice::ReadOnly));
        const QString cpQml = QString::fromUtf8(qmlFile.readAll());
        QVERIFY2(cpQml.contains(QStringLiteral("AppLibrary.searchPaletteAsync(")),
                 "CommandPalette.qml must dispatch search via AppLibrary.searchPaletteAsync()");
        QVERIFY2(cpQml.contains(QStringLiteral("onPaletteSearchReady(")),
                 "CommandPalette.qml must receive async results via onPaletteSearchReady()");
        QVERIFY2(!cpQml.contains(QStringLiteral("AppLibraryIndex.search(")) &&
                     !cpQml.contains(QStringLiteral("libraryIndex.search(")),
                 "CommandPalette.qml must not call synchronous LibraryIndex.search() on GUI thread");
        QVERIFY2(!cpQml.contains(QStringLiteral("AppLibraryIndex.passage(")) &&
                     !cpQml.contains(QStringLiteral("libraryIndex.passage(")),
                 "CommandPalette.qml must not call synchronous LibraryIndex.passage() on GUI thread");
        QVERIFY2(!cpQml.contains(QStringLiteral("AppMarks.searchAll(")) &&
                     !cpQml.contains(QStringLiteral("marks.searchAll(")),
                 "CommandPalette.qml must not call synchronous Marks.searchAll() on GUI thread");

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dataDir = dir.filePath(QStringLiteral("data"));
        const QString cacheDir = dir.filePath(QStringLiteral("cache"));
        const QString epubPath = dir.filePath(QStringLiteral("seawall.epub"));
        QVERIFY(TestBooks::write(
            epubPath, makeNamedEpub("The Lantern Keeper", "Eleanor Vance",
                                    "<p>Weathered basalt seawall standing beside northern harbor fog.</p>")));

        Library library(dataDir, cacheDir);
        QVERIFY(library.open());
        const int bookId = library.addBookFile(epubPath);
        QVERIFY(bookId > 0);

        const QString idxPath = cacheDir + QStringLiteral("/index.sqlite");
        LibraryIndex libraryIndex(idxPath);
        QVERIFY(libraryIndex.available());
        QVERIFY(LibraryIndex::indexBook(idxPath, {bookId, epubPath, QStringLiteral("epub"), 100}));

        Marks marks(&library);
        marks.setBook(bookId);
        const int markId = marks.addHighlight(0, 0, 24, QStringLiteral("Weathered basalt seawall"),
                                              QStringLiteral("yellow"), QStringLiteral("Ch 1"));
        QVERIFY(markId > 0);
        marks.setNote(markId, QStringLiteral("Basalt note for palette"));

        BookScheme scheme;
        Reader reader(&library, &scheme);
        BookSearch bookSearch(&reader);
        GeminiProvider gemini;
        MemoryKeyStore keys;
        AiServices ai(&gemini, &keys, library.database().connectionName());
        AudioCache audioCache(dir.filePath(QStringLiteral("audio")), library.database().connectionName());
        Narration narration(&ai, &audioCache, &reader, &library);
        Companion companion(&ai, &reader, library.database().connectionName());
        Illustrator illustrator(&ai, &reader, library.database().connectionName(), dir.filePath(QStringLiteral("pics")));
        LocalSetup localSetup(&ai);
        Theme theme(dir.filePath(QStringLiteral("no-omarchy")));
        Translator translator;

        ClothboundQml::ScopedOverrides qmlScope;
        qmlScope.services.theme = &theme;
        qmlScope.services.translator = &translator;
        qmlScope.services.library = &library;
        qmlScope.services.libraryIndex = &libraryIndex;
        qmlScope.services.reader = &reader;
        qmlScope.services.marks = &marks;
        qmlScope.services.bookSearch = &bookSearch;
        qmlScope.services.ai = &ai;
        qmlScope.services.narration = &narration;
        qmlScope.services.companion = &companion;
        qmlScope.services.illustrator = &illustrator;
        qmlScope.services.localSetup = &localSetup;
        qmlScope.runtime.setSettingsUrl(QUrl::fromLocalFile(dir.filePath(QStringLiteral("settings.ini"))));

        QQmlEngine engine;
        engine.addImportPath(srcRoot + QStringLiteral("/ui/style"));

        QList<QQmlError> warnings;
        QObject::connect(&engine, &QQmlEngine::warnings, &engine,
                         [&](const QList<QQmlError> &errs) { warnings.append(errs); });

        QQmlComponent cpComp(&engine, QUrl::fromLocalFile(srcRoot + QStringLiteral("/ui/CommandPalette.qml")));
        QVERIFY2(cpComp.status() == QQmlComponent::Ready, qPrintable(cpComp.errorString()));
        std::unique_ptr<QObject> cpObj(cpComp.createWithInitialProperties({
            {QStringLiteral("width"), 1000.0},
            {QStringLiteral("height"), 760.0},
        }));
        QVERIFY(cpObj != nullptr);

        QMetaObject::invokeMethod(cpObj.get(), "search", Q_ARG(QVariant, QStringLiteral("basalt")));
        QTRY_VERIFY_WITH_TIMEOUT(cpObj->property("hasAsyncResults").toBool(), 5000);

        const QVariantList results = cpObj->property("results").toList();
        bool sawPassage = false;
        bool sawMark = false;
        for (const QVariant &rowVar : results) {
            const QVariantMap row = rowVar.toMap();
            const QString kind = row.value(QStringLiteral("kind")).toString();
            if (kind == QLatin1String("text") && row.value(QStringLiteral("bookId")).toInt() == bookId)
                sawPassage = true;
            if (kind == QLatin1String("mark") && row.value(QStringLiteral("bookId")).toInt() == bookId)
                sawMark = true;
        }
        QVERIFY2(sawPassage, "Expected off-GUI-thread FTS5 passage hit in CommandPalette results");
        QVERIFY2(sawMark, "Expected off-GUI-thread annotation mark hit in CommandPalette results");

        QMetaObject::invokeMethod(cpObj.get(), "close");
        QVERIFY(cpObj->property("cachedBooks").toList().isEmpty());
        QCOMPARE(cpObj->property("activeSearchRequestId").toInt(), 0);
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.isEmpty() ? QString() : warnings.first().toString()));
    }

    // 6. Schema v6 indexes, per-connection LibrarySavepoint depth, hasColumn()
    //    identifier validation, zero-length chapter reset, NaN progress/sort
    //    guards, filter normalization, and batched collection additions.
    void schemaV6NanGuardsAndBatchedCollections() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dataDir = dir.filePath(QStringLiteral("data"));
        const QString cacheDir = dir.filePath(QStringLiteral("cache"));

        Library lib(dataDir, cacheDir);
        QVERIFY2(lib.open(), qPrintable(lib.errorString()));
        QCOMPARE(lib.schemaVersion(), 7);

        QSqlDatabase dbA = lib.database();
        QVERIFY(hasIndex(dbA, QStringLiteral("idx_book_settings_key")));
        QVERIFY(hasIndex(dbA, QStringLiteral("idx_reading_days_day")));

        // 6a. hasColumn() rejects invalid SQL table identifiers.
        {
            bool colOut = true;
            QString err;
            QVERIFY(!LibrarySchema::hasColumn(dbA, QStringLiteral("books); DROP TABLE books;--"),
                                              QStringLiteral("id"), &colOut, &err));
            QVERIFY(!colOut);
            QVERIFY(!err.isEmpty());
        }

        // 6b. LibrarySavepoint tracks nesting depth per connection name independently.
        {
            const QString connBName = QStringLiteral("w8-sp-conn-b");
            const QString dbBPath = dir.filePath(QStringLiteral("second.sqlite"));
            QVERIFY(LibrarySchema::openConnection(connBName, dbBPath, false));
            auto closeB = qScopeGuard([&] { LibrarySchema::closeConnection(connBName); });
            QSqlDatabase dbB = QSqlDatabase::database(connBName);
            {
                LibrarySavepoint spA1(dbA, "a1");
                QVERIFY(spA1.isActive());
                QCOMPARE(LibrarySavepoint::activeDepth(dbA.connectionName()), 1);
                QCOMPARE(LibrarySavepoint::activeDepth(connBName), 0);
                {
                    LibrarySavepoint spB1(dbB, "b1");
                    LibrarySavepoint spB2(dbB, "b2");
                    QVERIFY(spB1.isActive() && spB2.isActive());
                    QCOMPARE(LibrarySavepoint::activeDepth(dbA.connectionName()), 1);
                    QCOMPARE(LibrarySavepoint::activeDepth(connBName), 2);
                    QCOMPARE(LibrarySavepoint::activeDepth(), 3);
                }
                QCOMPARE(LibrarySavepoint::activeDepth(dbA.connectionName()), 1);
                QCOMPARE(LibrarySavepoint::activeDepth(connBName), 0);
            }
            QCOMPARE(LibrarySavepoint::activeDepth(), 0);
        }

        // 6c. NaN/Inf progress in savePosition() clamps safely to 0.0 and
        //     writeChapterLengths() updates books.length even when total == 0.
        const QString epub1 = dir.filePath(QStringLiteral("b1.epub"));
        const QString epub2 = dir.filePath(QStringLiteral("b2.epub"));
        QVERIFY(TestBooks::write(epub1, makeNamedEpub("Alpha", "Author A", "<p>Body one</p>", "Saga", 1.0)));
        QVERIFY(TestBooks::write(epub2, makeNamedEpub("Beta", "Author B", "<p>Body two</p>", "Saga", 2.0)));
        const int id1 = lib.addBookFile(epub1);
        const int id2 = lib.addBookFile(epub2);
        QVERIFY(id1 > 0 && id2 > 0);

        lib.savePosition(id1, QStringLiteral("{\"chapter\":0,\"title\":\"Ch 1\",\"snippet\":\"Hi\"}"),
                         std::numeric_limits<double>::quiet_NaN());
        QVERIFY(std::isfinite(lib.record(id1).progress));
        QCOMPARE(lib.record(id1).progress, 0.0);
        lib.savePosition(id1, QStringLiteral("{\"chapter\":0}"), std::numeric_limits<double>::infinity());
        QCOMPARE(lib.record(id1).progress, 0.0);
        const QVariantMap map1 = lib.book(id1);
        QCOMPARE(map1.value(QStringLiteral("progress")).toDouble(), 0.0);

        lib.setChapterLengths(id1, {0, 0});
        QCOMPARE(lib.record(id1).length, qint64(0));

        // 6d. WorksModel comparator strict-weak-ordering with NaN progress & seriesIndex,
        //     plus filter normalization for " ALL " / " All ".
        {
            WorksModel model;
            QList<BookRecord> records;
            for (int i = 1; i <= 12; ++i) {
                BookRecord r;
                r.id = i;
                r.title = QStringLiteral("Book %1").arg(i);
                r.sortTitle = r.title.toLower();
                r.author = QStringLiteral("Author %1").arg(i % 3);
                r.sortAuthor = r.author.toLower();
                r.format = (i % 2 == 0) ? QStringLiteral("pdf") : QStringLiteral("epub");
                r.series = QStringLiteral("Cycle");
                r.seriesIndex = (i % 3 == 0) ? std::numeric_limits<double>::quiet_NaN() : double(i);
                r.progress = (i % 4 == 0) ? std::numeric_limits<double>::quiet_NaN()
                                          : (i % 4 == 1 ? 0.5 : (i % 4 == 2 ? 0.0 : 0.9));
                r.workKey = QStringLiteral("wk-%1").arg(i);
                records.append(r);
            }
            model.setBooks(records);
            for (const QString &order : {QStringLiteral("progress"), QStringLiteral("series"),
                                         QStringLiteral("title"), QStringLiteral("author"),
                                         QStringLiteral("added"), QStringLiteral("recent")}) {
                model.setSortOrder(order);
                QCOMPARE(model.count(), 12);
                QVERIFY(!model.get(0).isEmpty());
            }
            model.setStatusFilter(QStringLiteral(" ALL "));
            QCOMPARE(model.statusFilter(), QString());
            QCOMPARE(model.count(), 12);
            model.setFormatFilter(QStringLiteral(" All "));
            QCOMPARE(model.formatFilter(), QString());
            QCOMPARE(model.count(), 12);
        }

        // 6e. Batched collection additions in addFilesToCollection() emit
        //     collectionsChanged ONCE instead of N times.
        {
            const int colId = lib.createCollection(QStringLiteral("Batch Shelf"));
            QVERIFY(colId > 0);
            QStringList paths;
            for (int i = 0; i < 10; ++i) {
                const QString p = dir.filePath(QStringLiteral("batch_%1.epub").arg(i));
                QVERIFY(TestBooks::write(p, makeNamedEpub(QByteArray("Batch ") + QByteArray::number(i), "Ada",
                                                          "<p>Batch content</p>")));
                const int bid = lib.addBookFile(p);
                QVERIFY(bid > 0);
                paths.append(p);
            }
            QSignalSpy colSpy(&lib, &Library::collectionsChanged);
            lib.addFilesToCollection(paths, colId);
            QCOMPARE(colSpy.count(), 1);
            for (const QString &p : paths)
                QVERIFY(lib.isInCollection(lib.idForPath(p), colId));
        }
    }

    // 7. Schema v7 non-destructive metadata overrides + custom cover storage
    //    surviving rescans + read-only MCP visibility + clean reset.
    void schemaV7MetadataOverridesCustomCoverAndRescanPersistence() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dataDir = dir.filePath(QStringLiteral("data"));
        const QString cacheDir = dir.filePath(QStringLiteral("cache"));
        const QString booksDir = dir.filePath(QStringLiteral("books"));
        QVERIFY(QDir().mkpath(booksDir));

        const QString epubPath = booksDir + QStringLiteral("/original.epub");
        QVERIFY(TestBooks::write(
            epubPath, makeNamedEpub("Original Scan Title", "Original Author", "<p>Chapter one prose.</p>",
                                    "Original Series", 1.0)));

        const QString customImgPath = dir.filePath(QStringLiteral("custom_cover.png"));
        {
            QImage img(240, 360, QImage::Format_ARGB32);
            img.fill(QColor(0x28, 0x48, 0x78));
            QVERIFY(img.save(customImgPath, "PNG"));
        }

        int bookId = 0;
        QString savedCoverPath;
        {
            Library lib(dataDir, cacheDir);
            QVERIFY2(lib.open(), qPrintable(lib.errorString()));
            lib.addFolder(booksDir);
            QTRY_VERIFY_WITH_TIMEOUT(!lib.scanning() && lib.bookCount() == 1, 5000);
            bookId = lib.idForPath(epubPath);
            QVERIFY(bookId > 0);
            QCOMPARE(lib.record(bookId).title, QStringLiteral("Original Scan Title"));
            QVERIFY(!lib.hasMetadataOverride(bookId));

            // Apply non-destructive metadata overrides.
            QVERIFY(lib.setBookMetadataOverride(bookId, {
                                                            {QStringLiteral("title"), QStringLiteral("The Overridden Title")},
                                                            {QStringLiteral("author"), QStringLiteral("Ada Lovelace")},
                                                            {QStringLiteral("series"), QStringLiteral("Analytical Engines")},
                                                            {QStringLiteral("seriesIndex"), 3.5},
                                                        }));
            QVERIFY(lib.hasMetadataOverride(bookId));
            const BookRecord overridden = lib.record(bookId);
            QCOMPARE(overridden.title, QStringLiteral("The Overridden Title"));
            QCOMPARE(overridden.author, QStringLiteral("Ada Lovelace"));
            QCOMPARE(overridden.series, QStringLiteral("Analytical Engines"));
            QCOMPARE(overridden.seriesIndex, 3.5);
            QCOMPARE(overridden.sortTitle, QStringLiteral("overridden title"));
            QCOMPARE(overridden.sortAuthor, QStringLiteral("Lovelace, Ada"));
            QVERIFY(overridden.workKey.contains(QStringLiteral("lovelace")));
            QCOMPARE(lib.works()->get(0).value(QStringLiteral("title")).toString(),
                     QStringLiteral("The Overridden Title"));

            // Reject remote URL for custom cover; accept local PNG and save JPEG under dataDir/custom_covers/.
            QVERIFY(!lib.setBookCustomCover(bookId, QUrl(QStringLiteral("https://example.com/cover.jpg"))));
            QVERIFY(lib.setBookCustomCover(bookId, QUrl::fromLocalFile(customImgPath)));
            const QString cUrl = lib.coverUrl(bookId);
            QVERIFY2(cUrl.contains(QStringLiteral("/custom_covers/")), qPrintable(cUrl));
            QVERIFY2(!cUrl.contains(cacheDir), qPrintable(cUrl));
            QVERIFY2(!cUrl.contains(QStringLiteral("&book=")), qPrintable(cUrl));
            savedCoverPath = QUrl(cUrl.section(QLatin1Char('?'), 0, 0)).toLocalFile();
            QVERIFY2(QFileInfo::exists(savedCoverPath), qPrintable(savedCoverPath));

            // Add a highlight so we verify cross-book marks also reflect overridden title/author.
            Marks marks(&lib);
            marks.setBook(bookId);
            QVERIFY(marks.addHighlight(0, 0, 12, QStringLiteral("Chapter one"), QStringLiteral("yellow"),
                                       QStringLiteral("Ch 1")) > 0);

            // Rewrite EPUB on disk (forcing mtime/size change) and rescan: overrides MUST survive!
            QVERIFY(TestBooks::write(
                epubPath, makeNamedEpub("Rescanned File Title", "Rescanned Author",
                                        "<p>Chapter one prose with updated file contents for rescan.</p>",
                                        "Rescanned Series", 9.0)));
            lib.rescan();
            QTRY_VERIFY_WITH_TIMEOUT(!lib.scanning(), 5000);

            const BookRecord afterRescan = lib.record(bookId);
            QCOMPARE(afterRescan.title, QStringLiteral("The Overridden Title"));
            QCOMPARE(afterRescan.author, QStringLiteral("Ada Lovelace"));
            QCOMPARE(afterRescan.series, QStringLiteral("Analytical Engines"));
            QCOMPARE(afterRescan.seriesIndex, 3.5);
            QVERIFY(afterRescan.cover.startsWith(QStringLiteral("custom_covers/")));
        }

        // Fresh reopen and read-only LibraryQueryService (MCP) both see overrides automatically.
        {
            Library reopened(dataDir, cacheDir);
            QVERIFY2(reopened.open(), qPrintable(reopened.errorString()));
            QVERIFY(reopened.hasMetadataOverride(bookId));
            QCOMPARE(reopened.record(bookId).title, QStringLiteral("The Overridden Title"));
            QCOMPARE(reopened.record(bookId).author, QStringLiteral("Ada Lovelace"));
            QCOMPARE(reopened.record(bookId).series, QStringLiteral("Analytical Engines"));

            LibraryQueryService svc(nullptr, nullptr, nullptr,
                                    {cacheDir + QStringLiteral("/index.sqlite"),
                                     dataDir + QStringLiteral("/library.sqlite")});
            QString err;
            QVERIFY2(svc.openReadOnlyLibrary(&err), qPrintable(err));
            const QJsonObject booksObj = svc.listBooks({}, {}, {}, 20);
            QCOMPARE(booksObj.value(QStringLiteral("count")).toInt(), 1);
            const QJsonObject firstBook = booksObj.value(QStringLiteral("books")).toArray()[0].toObject();
            QCOMPARE(firstBook.value(QStringLiteral("title")).toString(), QStringLiteral("The Overridden Title"));
            QCOMPARE(firstBook.value(QStringLiteral("author")).toString(), QStringLiteral("Ada Lovelace"));
            QCOMPARE(firstBook.value(QStringLiteral("series")).toString(), QStringLiteral("Analytical Engines"));

            const QJsonObject marksObj = svc.listMarks(0, {}, 20, &err);
            QVERIFY2(err.isEmpty(), qPrintable(err));
            QCOMPARE(marksObj.value(QStringLiteral("count")).toInt(), 1);
            QCOMPARE(marksObj.value(QStringLiteral("marks")).toArray()[0].toObject().value(QStringLiteral("book_title")).toString(),
                     QStringLiteral("The Overridden Title"));

            // Clearing override restores the latest scanned metadata and deletes the custom cover file.
            QVERIFY(reopened.clearBookMetadataOverride(bookId));
            QVERIFY(!reopened.hasMetadataOverride(bookId));
            QCOMPARE(reopened.record(bookId).title, QStringLiteral("Rescanned File Title"));
            QCOMPARE(reopened.record(bookId).author, QStringLiteral("Rescanned Author"));
            QCOMPARE(reopened.record(bookId).series, QStringLiteral("Rescanned Series"));
            QVERIFY(!QFileInfo::exists(savedCoverPath));
        }
    }

    // 8. PaletteSearchService caches normalized marks across consecutive keystrokes
    //    and invalidates immediately when annotations change.
    void paletteNormalizedMarksCacheReuseAndInvalidation() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dataDir = dir.filePath(QStringLiteral("data"));
        const QString cacheDir = dir.filePath(QStringLiteral("cache"));
        const QString epub = dir.filePath(QStringLiteral("cache_test.epub"));
        QVERIFY(TestBooks::write(epub, makeNamedEpub("Cache Novel", "Ada", "<p>Alpha beta gamma delta.</p>")));

        Library lib(dataDir, cacheDir);
        QVERIFY(lib.open());
        const int bookId = lib.addBookFile(epub);
        QVERIFY(bookId > 0);

        Marks marks(&lib);
        marks.setBook(bookId);
        const int m1 = marks.addHighlight(0, 0, 10, QStringLiteral("Alpha beta"), QStringLiteral("yellow"),
                                          QStringLiteral("Ch 1"));
        QVERIFY(m1 > 0);
        marks.setNote(m1, QStringLiteral("keystroke caching test"));

        QSignalSpy spy(&lib, &Library::paletteSearchReady);
        for (const QString &q : {QStringLiteral("key"), QStringLiteral("keys"), QStringLiteral("keystroke"),
                                 QStringLiteral("caching")}) {
            const int req = lib.searchPaletteAsync(q, bookId, 4, 0, 8, 0, QStringLiteral("marks"));
            QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 5000);
            const QList<QVariant> args = spy.takeFirst();
            QCOMPARE(args.at(0).toInt(), req);
            QCOMPARE(args.at(1).toMap().value(QStringLiteral("marks")).toList().size(), 1);
        }
        // Only ONE SQLite load across 4 consecutive queries!
        QCOMPARE(lib.paletteMarksCacheLoads(), quint64(1));

        // Mutating Marks invalidates the cache so the new mark appears immediately.
        const int m2 = marks.addHighlight(0, 11, 22, QStringLiteral("gamma delta"), QStringLiteral("blue"),
                                          QStringLiteral("Ch 1"));
        QVERIFY(m2 > 0);
        marks.setNote(m2, QStringLiteral("fresh invalidation token"));
        const int reqAfter = lib.searchPaletteAsync(QStringLiteral("invalidation"), bookId, 4, 0, 8, 0,
                                                    QStringLiteral("marks"));
        QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 5000);
        const QVariantMap resAfter = spy.takeFirst().at(1).toMap();
        QCOMPARE(resAfter.value(QStringLiteral("requestId")).toInt(), reqAfter);
        QCOMPARE(resAfter.value(QStringLiteral("marks")).toList().size(), 1);
        QCOMPARE(lib.paletteMarksCacheLoads(), quint64(2));
    }

    // 9. Dark-styled PDF covers: bright-paper academic cover recolors cleanly to
    //    theme bg/fg BEFORE corner clipping & spine crease; dark illustrated cover
    //    keeps its natural colors untouched; cache keys separate themes.
    void darkPdfCoverRecolorVsDarkPhotoPreservation() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        // Academic white-paper PDF cover (90% white, black title text, red accent figure).
        const QString academicPath = dir.filePath(QStringLiteral("academic.png"));
        {
            QImage img(200, 300, QImage::Format_RGB32);
            img.fill(Qt::white);
            QPainter p(&img);
            p.fillRect(30, 40, 140, 16, Qt::black);
            p.fillRect(60, 120, 40, 40, QColor(220, 30, 30));
            p.end();
            QVERIFY(CoverProvider::isBrightPaperCover(img));
            QVERIFY(img.save(academicPath, "PNG"));
        }

        // Dark illustrated/photo PDF cover (navy sky + gold motif + small white title).
        const QString darkCoverPath = dir.filePath(QStringLiteral("dark_photo.png"));
        {
            QImage img(200, 300, QImage::Format_RGB32);
            img.fill(QColor(22, 34, 68));
            QPainter p(&img);
            p.fillRect(50, 100, 100, 100, QColor(200, 150, 50));
            p.fillRect(40, 30, 80, 12, Qt::white);
            p.end();
            QVERIFY(!CoverProvider::isBrightPaperCover(img));
            QVERIFY(img.save(darkCoverPath, "PNG"));
        }

        const QColor darkBg(QStringLiteral("#1e1e2e"));
        const QColor darkFg(QStringLiteral("#cdd6f4"));
        const QColor sepiaBg(QStringLiteral("#f5efe0"));
        const QColor sepiaFg(QStringLiteral("#2b241d"));

        // Bright academic PDF cover recolors paper -> darkBg and black ink -> darkFg.
        const QImage recolored =
            CoverProvider::renderCoverImage(academicPath, QSize(200, 300), 6.0, 3.0, 140.0, true, darkBg, darkFg);
        QVERIFY(!recolored.isNull());
        const QColor paperPx = recolored.pixelColor(180, 260);
        QVERIFY2(qAbs(paperPx.red() - darkBg.red()) <= 4 && qAbs(paperPx.green() - darkBg.green()) <= 4 &&
                     qAbs(paperPx.blue() - darkBg.blue()) <= 4,
                 qPrintable(paperPx.name()));
        const QColor inkPx = recolored.pixelColor(100, 48);
        QVERIFY2(qAbs(inkPx.red() - darkFg.red()) <= 8 && qAbs(inkPx.green() - darkFg.green()) <= 8 &&
                     qAbs(inkPx.blue() - darkFg.blue()) <= 8,
                 qPrintable(inkPx.name()));
        // Rounded top-right corner must remain transparent after clipping.
        QCOMPARE(recolored.pixelColor(recolored.width() - 1, 0).alpha(), 0);

        // Dark illustrated PDF cover preserves its natural navy and gold pixels untouched.
        const QImage preserved =
            CoverProvider::renderCoverImage(darkCoverPath, QSize(200, 300), 6.0, 3.0, 140.0, true, darkBg, darkFg);
        QVERIFY(!preserved.isNull());
        const QColor navyPx = preserved.pixelColor(180, 260);
        QVERIFY2(qAbs(navyPx.red() - 22) <= 3 && qAbs(navyPx.green() - 34) <= 3 && qAbs(navyPx.blue() - 68) <= 3,
                 qPrintable(navyPx.name()));
        const QColor goldPx = preserved.pixelColor(100, 150);
        QVERIFY2(qAbs(goldPx.red() - 200) <= 3 && qAbs(goldPx.green() - 150) <= 3 && qAbs(goldPx.blue() - 50) <= 3,
                 qPrintable(goldPx.name()));

        // Async CoverProvider::requestImageResponse separates cache entries by bg/fg params.
        CoverProvider provider;
        auto fetchCover = [&](const QString &query) -> QImage {
            const QString id = QString::fromLatin1(QUrl::toPercentEncoding(academicPath)) + query;
            std::unique_ptr<QQuickImageResponse> resp(provider.requestImageResponse(id, QSize(200, 300)));
            QSignalSpy doneSpy(resp.get(), &QQuickImageResponse::finished);
            if (doneSpy.isEmpty() && !doneSpy.wait(5000))
                return {};
            if (!resp)
                return {};
            std::unique_ptr<QQuickTextureFactory> tf(resp->textureFactory());
            return tf ? tf->image() : QImage();
        };

        const QImage asyncDark = fetchCover(QStringLiteral("?r=5&sr=3&bw=140&pdf=1&bg=%231e1e2e&fg=%23cdd6f4"));
        const QImage asyncSepia = fetchCover(QStringLiteral("?r=5&sr=3&bw=140&pdf=1&bg=f5efe0&fg=2b241d"));
        QVERIFY(!asyncDark.isNull() && !asyncSepia.isNull());
        QVERIFY(asyncDark.pixelColor(180, 260).red() < 60);
        QVERIFY(asyncSepia.pixelColor(180, 260).red() > 220);
        QThreadPool::globalInstance()->waitForDone(5000);
    }

    void passageSearchTracksDirectImports_data() {
        QTest::addColumn<bool>("rebuild");
        QTest::newRow("automatic") << false;
        QTest::newRow("rebuild") << true;
    }

    void passageSearchTracksDirectImports() {
        QFETCH(bool, rebuild);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString first = dir.filePath("first.epub");
        const QString second = dir.filePath("second.pdf");
        const QString third = dir.filePath("third.epub");
        QVERIFY(TestBooks::write(first, makeNamedEpub("Sky", "Ada", "<p>starlight appears</p>")));
        QVERIFY(TestBooks::write(second, TestBooks::pdf("Sea", "Ada")));
        QVERIFY(TestBooks::write(third, makeNamedEpub("Night", "Ada", "<p>observatory telescope</p>")));
        Library library(dir.filePath("data"), dir.filePath("cache"));
        QVERIFY(library.open());
        const int initial = library.addBookFile(first);
        QVERIFY(initial > 0);
        LibraryIndex index(library, dir.filePath("index.sqlite"));
        QVERIFY(index.available());
        index.rebuild(); // before the deferred startup refresh
        QCOMPARE(index.total(), 1);
        QTRY_VERIFY_WITH_TIMEOUT(!index.indexing() && !index.search("starlight", 5, initial).isEmpty(), 5000);

        // Add a book after the startup snapshot, via the same synchronous path
        // used by web/OPDS imports and opening a file in an existing instance.
        QSignalSpy scans(&library, &Library::scanFinished);
        const int pdf = library.addBookFile(second);
        QVERIFY(pdf > 0);
        if (rebuild) {
            index.rebuild();
            QCOMPARE(index.total(), 2);
        }
        QTRY_VERIFY_WITH_TIMEOUT(!index.indexing() && !index.search("reader", 5, pdf).isEmpty(), 5000);
        QCOMPARE(scans.count(), 0);
        QVERIFY(!index.search("starlight", 5, initial).isEmpty());

        // A change during the asynchronous rebuild must survive the wipe.
        index.rebuild();
        const int epub = library.addBookFile(third);
        QVERIFY(epub > 0);
        QTRY_VERIFY_WITH_TIMEOUT(!index.indexing() && !index.search("telescope", 5, epub).isEmpty(), 5000);
        QCOMPARE(index.bookCount(), 3);
        library.setHidden(pdf, true);
        QTRY_COMPARE_WITH_TIMEOUT(index.bookCount(), 2, 5000);
        QVERIFY(index.search("reader", 5, pdf).isEmpty());
        QCOMPARE(library.addBookFile(second), pdf);
        QTRY_VERIFY_WITH_TIMEOUT(!index.indexing() && !index.search("reader", 5, pdf).isEmpty(), 5000);
        QCOMPARE(scans.count(), 0);
    }

    void syncReplacesHighlightWhileBookStaysOpen() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("sky.epub");
        QVERIFY(TestBooks::write(path, makeNamedEpub("Sky", "Ada", "<p>observatory and river</p>")));
        Library a(dir.filePath("a"), dir.filePath("cache-a"));
        Library b(dir.filePath("b"), dir.filePath("cache-b"));
        QVERIFY(a.open() && b.open());
        const int idA = a.addBookFile(path);
        const int idB = b.addBookFile(path);
        QVERIFY(idA > 0 && idB > 0);
        const QString folder = dir.filePath("sync");
        SyncBridge first(&a), second(&b);
        Marks open(&a), remote(&b);
        open.setBook(idA);
        const int old = open.addHighlight(0, 0, 11, "observatory", "yellow", "Sky");
        QVERIFY(old > 0);
        open.setNote(old, "old note");
        QVERIFY(first.exportAll(folder)["ok"].toBool());
        QVERIFY(second.importAll(folder)["ok"].toBool());
        remote.setBook(idB);
        remote.remove(remote.highlightAt(0, 1));
        const int fresh = remote.addHighlight(0, 16, 21, "river", "blue", "Sky");
        QVERIFY(fresh > 0);
        remote.setNote(fresh, "new note");
        const QString uuid = remote.find(fresh).uuid;
        QVERIFY(second.exportAll(folder)["ok"].toBool());

        QSignalSpy changed(&open, &Marks::changed);
        const QVariantMap result = first.importAll(folder);
        QVERIFY(result["ok"].toBool());
        QCOMPARE(result["marksAdded"].toInt(), 1);
        QCOMPARE(result["marksDeleted"].toInt(), 1);
        // Simulate a delayed save and delete from controls holding the previous integer id.
        open.setNote(old, "stale edit");
        open.setColor(old, "pink");
        open.remove(old);
        Marks stored(&a);
        stored.setBook(idA);
        const int current = stored.highlightAt(0, 18);
        QVERIFY(current > 0 && current != old);
        QCOMPARE(stored.find(current).uuid, uuid);
        QCOMPARE(stored.find(current).note, QStringLiteral("new note"));
        QCOMPARE(stored.find(current).color, QStringLiteral("blue"));
        QCOMPARE(open.highlightAt(0, 18), current);
        QCOMPARE(open.find(current).uuid, uuid);
        QVERIFY(open.mark(old).isEmpty());
        QCOMPARE(changed.count(), 1);
        QVERIFY(!open.canUndo() && !open.canRedo());

        // No-op imports leave valid undo entries alone.
        open.setNote(current, "new note edited locally");
        QVERIFY(first.importAll(folder)["ok"].toBool());
        QVERIFY(open.canUndo());
        open.undo();
        QCOMPARE(open.find(current).note, QStringLiteral("new note"));
    }

    void staleMarkCannotWriteReusedDatabaseId() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("sky.epub");
        QVERIFY(TestBooks::write(path, makeNamedEpub("Sky", "Ada", "<p>observatory and river</p>")));
        Library library(dir.filePath("data"), dir.filePath("cache"));
        QVERIFY(library.open());
        const int book = library.addBookFile(path);
        QVERIFY(book > 0);
        Marks marks(&library);
        marks.setBook(book);
        const int id = marks.addHighlight(0, 0, 11, "observatory", "yellow", "Sky");
        QVERIFY(id > 0);
        const Mark previous = marks.find(id);
        // A second database writer need not go through this process's notification path.
        QSqlQuery q(library.database());
        QVERIFY(q.exec("UPDATE annotations SET uuid='other', text='river', note='keep', start=16, finish=21"));
        marks.setNote(id, "stale edit");
        QVERIFY(!marks.update(previous));
        QCOMPARE(marks.healChapter(0, "The observatory"), 0);
        QVERIFY(!marks.erase(id));
        QVERIFY(q.exec("SELECT note, start, finish FROM annotations WHERE uuid='other'") && q.next());
        QCOMPARE(q.value(0).toString(), QStringLiteral("keep"));
        QCOMPARE(q.value(1).toInt(), 16);
        QCOMPARE(q.value(2).toInt(), 21);
        QVERIFY(LibrarySchema::loadAnnotationTombstones(library.database(), library.fingerprintFor(book)).isEmpty());
    }

    void syncPreservesUnsafeInput_data() {
        QTest::addColumn<QString>("damage");
        for (const char *type : {"truncated", "empty", "array", "missing-schema", "future-schema", "wrong-book",
                                 "invalid-marks", "missing-uuid", "duplicate-uuid", "invalid-note",
                                 "invalid-tombstones", "invalid-reading", "invalid-counter", "invalid-collections",
                                 "invalid-overrides"})
            QTest::newRow(type) << QString::fromLatin1(type);
    }

    void syncPreservesUnsafeInput() {
        QFETCH(QString, damage);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("sky.epub");
        QVERIFY(TestBooks::write(path, makeNamedEpub("Sky", "Ada", "<p>observatory</p>")));
        Library library(dir.filePath("data"), dir.filePath("cache"));
        QVERIFY(library.open());
        const int book = library.addBookFile(path);
        QVERIFY(book > 0);
        SyncBridge bridge(&library);
        bridge.setFolder(dir.filePath("sync"));
        bridge.setAutoSync(false);
        QVERIFY(bridge.syncBook(book)); // missing file is a valid first sync
        QFile file(bridge.folder() + "/books/" + library.fingerprintFor(book) + ".json");
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray valid = file.readAll();
        file.close();
        QJsonObject doc = QJsonDocument::fromJson(valid).object();
        QJsonObject mark{{"uuid", "remote-id"}, {"kind", "highlight"}, {"chapter", 0}, {"start", 0},
                         {"end", 11}, {"text", "observatory"}, {"note", "only remote copy"}, {"updatedAt", 51}};
        if (damage == "missing-uuid")
            mark.remove("uuid");
        if (damage == "invalid-note")
            mark["note"] = QJsonArray{"only remote copy"};
        doc["marks"] = QJsonArray{mark};
        if (damage == "duplicate-uuid") {
            QJsonObject other = mark;
            other["note"] = "conflicting copy";
            doc["marks"] = QJsonArray{mark, other};
        }
        if (damage == "missing-schema")
            doc.remove("schema");
        if (damage == "future-schema")
            doc["schema"] = 999;
        if (damage == "wrong-book")
            doc["fingerprint"] = "different-book";
        if (damage == "invalid-marks")
            doc["marks"] = mark;
        if (damage == "invalid-tombstones")
            doc["tombstones"] = QJsonObject{{"remote-id", "yesterday"}};
        if (damage == "invalid-reading")
            doc["reading"] = QJsonArray{};
        if (damage == "invalid-counter") {
            QJsonObject reading = doc["reading"].toObject();
            reading["secondsByDevice"] = QJsonObject{{"remote", "unknown"}};
            doc["reading"] = reading;
        }
        if (damage == "invalid-collections")
            doc["collections"] = QJsonArray{42};
        if (damage == "invalid-overrides")
            doc["overrides"] = QJsonObject{{"title", 123}, {"updatedAt", 88}};
        QByteArray damaged = QJsonDocument(doc).toJson(QJsonDocument::Compact);
        if (damage == "truncated")
            damaged.chop(1);
        if (damage == "empty")
            damaged.clear();
        if (damage == "array")
            damaged = QJsonDocument(QJsonArray{doc}).toJson();
        QVERIFY(TestBooks::write(file.fileName(), damaged));
        const auto imported = bridge.importAll();
        const bool synced = bridge.syncBook(book);
        const QString syncError = bridge.lastError();
        const auto exported = bridge.exportAll();
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), damaged);
        file.close();
        QVERIFY(!imported["ok"].toBool() && !synced && !exported["ok"].toBool());
        QCOMPARE(imported["imported"].toInt(), 0);
        QCOMPARE(exported["exported"].toInt(), 0);
        for (const QString &error : {imported["error"].toString(), syncError, exported["error"].toString()}) {
            QVERIFY2(error.contains(file.fileName()), qPrintable(error));
            QVERIFY2(error.contains(library.record(book).title), qPrintable(error));
        }
        Marks marks(&library);
        marks.setBook(book);
        QCOMPARE(marks.count(), 0);
        QVERIFY(TestBooks::write(file.fileName(), valid));
        QVERIFY(bridge.syncBook(book));
        QVERIFY(bridge.lastError().isEmpty());
    }

    void syncReportsUnreadableBookAndKeepsGoodBatchResults() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        Library library(dir.filePath("data"), dir.filePath("cache"));
        QVERIFY(library.open());
        const QString badPath = dir.filePath("sky.epub");
        const QString goodPath = dir.filePath("sea.epub");
        QVERIFY(TestBooks::write(badPath, makeNamedEpub("Sky", "Ada", "<p>sky</p>")));
        QVERIFY(TestBooks::write(goodPath, makeNamedEpub("Sea", "Ada", "<p>sea</p>")));
        const int bad = library.addBookFile(badPath);
        const int good = library.addBookFile(goodPath);
        QVERIFY(bad > 0 && good > 0 && good != bad);
        SyncBridge bridge(&library);
        bridge.setFolder(dir.filePath("sync"));
        QVERIFY(bridge.syncBook(good));
        // An existing non-file is different from a missing file, even as root.
        const QString blocked = bridge.folder() + "/books/" + library.fingerprintFor(bad) + ".json";
        QVERIFY(QDir().mkpath(blocked));
        QVERIFY(TestBooks::write(blocked + "/recovery", "only copy"));
        QVERIFY(!bridge.syncBook(bad));
        QVERIFY(bridge.lastError().contains(blocked));
        const auto imported = bridge.importAll();
        QVERIFY(!imported["ok"].toBool());
        QCOMPARE(imported["imported"].toInt(), 1);
        QVERIFY(imported["error"].toString().contains(blocked));
        const auto exported = bridge.exportAll();
        QVERIFY(!exported["ok"].toBool());
        QCOMPARE(exported["exported"].toInt(), 1);
        QCOMPARE(exported["skipped"].toInt(), 1);
        QVERIFY(exported["error"].toString().contains(blocked));
        QVERIFY(QFileInfo::exists(blocked + "/recovery"));
    }

    void syncCannotFallBackToTruncatingExistingBackup() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("sky.epub");
        QVERIFY(TestBooks::write(path, makeNamedEpub("Sky", "Ada", "<p>observatory</p>")));
        Library library(dir.filePath("data"), dir.filePath("cache"));
        QVERIFY(library.open());
        const int id = library.addBookFile(path);
        QVERIFY(id > 0);
        SyncBridge bridge(&library);
        bridge.setFolder(dir.filePath("sync"));
        QVERIFY(bridge.syncBook(id));
        const QString books = bridge.folder() + "/books";
        QFile file(books + "/" + library.fingerprintFor(id) + ".json");
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray original = file.readAll();
        file.close();
        Marks marks(&library);
        marks.setBook(id);
        QVERIFY(marks.addBookmark(0, 0, "observatory", "Sky") > 0);

        // The file can be truncated in place but a safe sibling cannot be created.
        const auto permissions = QFile::permissions(books);
        auto restore = qScopeGuard([&] { QFile::setPermissions(books, permissions); });
        QVERIFY(QFile::setPermissions(books, QFile::ReadOwner | QFile::ExeOwner));
        if (QFileInfo(books).isWritable())
            QSKIP("The current user bypasses directory permissions");
        QVERIFY(QFileInfo(file).isWritable());
        QVERIFY(!bridge.syncBook(id));
        QVERIFY(bridge.lastError().contains(file.fileName()));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), original);
    }

    void syncRetriesFailedDeviceCounterWithoutDoubleCounting() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("sky.epub");
        QVERIFY(TestBooks::write(path, makeNamedEpub("Sky", "Ada", "<p>observatory</p>")));
        Library a(dir.filePath("a"), dir.filePath("cache-a"));
        Library b(dir.filePath("b"), dir.filePath("cache-b"));
        QVERIFY(a.open() && b.open());
        const int idA = a.addBookFile(path);
        const int idB = b.addBookFile(path);
        QVERIFY(idA > 0 && idB > 0);
        a.addReadingTime(idA, 50, 500);
        b.addReadingTime(idB, 150, 1500);
        SyncBridge first(&a), second(&b);
        first.setFolder(dir.filePath("sync"));
        first.setDeviceId("first");
        second.setDeviceId("second");
        QVERIFY(second.exportAll(first.folder())["ok"].toBool());
        QFile file(first.folder() + "/books/" + a.fingerprintFor(idA) + ".json");
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray source = file.readAll();
        file.close();
        QSqlQuery q(a.database());
        QVERIFY(q.exec("CREATE TRIGGER reject_counter BEFORE INSERT ON book_settings "
                       "WHEN NEW.key = 'sync_device_seconds' BEGIN SELECT RAISE(ABORT, 'counter failure'); END"));
        QVERIFY(!first.syncBook(idA));
        QVERIFY(first.lastError().contains(file.fileName()));
        QCOMPARE(a.record(idA).secondsRead, 50);
        QVERIFY(q.exec("SELECT seconds_read FROM books") && q.next());
        QCOMPARE(q.value(0).toInt(), 50);
        q.finish();
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), source);
        file.close();
        QVERIFY(q.exec("DROP TRIGGER reject_counter"));
        QVERIFY(first.syncBook(idA));
        QVERIFY(first.syncBook(idA));
        QCOMPARE(a.record(idA).secondsRead, 200);
    }

    void syncRollsBackFailedMarkMergeAndKeepsSource_data() {
        QTest::addColumn<bool>("deferred");
        QTest::newRow("statement") << false;
        QTest::newRow("commit") << true;
    }

    void syncRollsBackFailedMarkMergeAndKeepsSource() {
        QFETCH(bool, deferred);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("sky.epub");
        QVERIFY(TestBooks::write(path, makeNamedEpub("Sky", "Ada", "<p>observatory and river</p>")));
        Library library(dir.filePath("data"), dir.filePath("cache"));
        QVERIFY(library.open());
        const int book = library.addBookFile(path);
        QVERIFY(book > 0);
        Marks marks(&library);
        marks.setBook(book);
        const int old = marks.addHighlight(0, 0, 11, "observatory", "yellow", "Sky");
        QVERIFY(old > 0);
        const QString uuid = marks.find(old).uuid;
        SyncBridge bridge(&library);
        bridge.setFolder(dir.filePath("sync"));
        QVERIFY(bridge.syncBook(book));
        QFile file(bridge.folder() + "/books/" + library.fingerprintFor(book) + ".json");
        QVERIFY(file.open(QIODevice::ReadOnly));
        QJsonObject doc = QJsonDocument::fromJson(file.readAll()).object();
        file.close();
        QJsonObject replacement = doc["marks"].toArray().first().toObject();
        replacement["uuid"] = "another-mark";
        replacement["note"] = "remote only";
        doc["marks"] = QJsonArray{replacement};
        doc["tombstones"] = QJsonObject{{uuid, replacement["updatedAt"].toInteger() + 1}};
        const QByteArray remote = QJsonDocument(doc).toJson(QJsonDocument::Compact);
        QVERIFY(TestBooks::write(file.fileName(), remote));

        QSqlQuery q(library.database());
        if (deferred) {
            // The insert succeeds, but RELEASE of the outer savepoint must fail.
            QVERIFY(q.exec("CREATE TABLE fail_at_commit (book_id INTEGER REFERENCES books(id) "
                           "DEFERRABLE INITIALLY DEFERRED)"));
            QVERIFY(q.exec("CREATE TRIGGER reject_sync AFTER INSERT ON annotations "
                           "BEGIN INSERT INTO fail_at_commit VALUES (-1); END"));
        } else {
            QVERIFY(q.exec("CREATE TRIGGER reject_sync BEFORE INSERT ON annotations "
                           "BEGIN SELECT RAISE(ABORT, 'injected insertion failure'); END"));
        }
        QSignalSpy changed(&marks, &Marks::changed);
        QVERIFY(!bridge.syncBook(book));
        QVERIFY(!bridge.lastError().isEmpty());
        const auto failed = bridge.importAll();
        QVERIFY(!failed["ok"].toBool());
        QCOMPARE(failed["marksDeleted"].toInt(), 0);
        QCOMPARE(failed["marksAdded"].toInt(), 0);
        QCOMPARE(changed.count(), 0);
        QVERIFY(marks.canUndo());
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), remote);
        file.close();
        QVERIFY(q.exec("SELECT uuid FROM annotations") && q.next());
        QCOMPARE(q.value(0).toString(), uuid);
        q.finish();
        QVERIFY(LibrarySchema::loadAnnotationTombstones(library.database(), library.fingerprintFor(book)).isEmpty());
        QVERIFY(q.exec("DROP TRIGGER reject_sync"));
        QVERIFY(bridge.syncBook(book));
        QCOMPARE(marks.count(), 1);
        QCOMPARE(marks.find(marks.highlightAt(0, 1)).note, QStringLiteral("remote only"));
    }

    // 10. SyncBridge multi-device round-trip: LWW reading progress, per-device
    //     reading time G-Counter (no double counting), collections set-union,
    //     metadata override sync, UUID marks + deletion tombstones, Markdown mirror,
    //     and untouched watched folder when koreaderEnabled == false.
    void syncBridgeRoundTripLwwTombstonesAndPerDeviceTime() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QFile::remove(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) +
                      QStringLiteral("/settings.ini"));

        const QString bookDirA = dir.filePath(QStringLiteral("booksA"));
        const QString bookDirB = dir.filePath(QStringLiteral("booksB"));
        const QString syncDir = dir.filePath(QStringLiteral("sync"));
        QVERIFY(QDir().mkpath(bookDirA) && QDir().mkpath(bookDirB));

        const QByteArray sharedEpub = makeNamedEpub(
            "Shared Monograph", "Ada Lovelace",
            "<p>The analytical engine weaves algebraic patterns just as the Jacquard loom weaves flowers.</p>");
        const QString bookPathA = bookDirA + QStringLiteral("/monograph.epub");
        const QString bookPathB = bookDirB + QStringLiteral("/monograph_renamed.epub");
        QVERIFY(TestBooks::write(bookPathA, sharedEpub));
        QVERIFY(TestBooks::write(bookPathB, sharedEpub));

        Library libA(dir.filePath(QStringLiteral("dataA")), dir.filePath(QStringLiteral("cacheA")));
        Library libB(dir.filePath(QStringLiteral("dataB")), dir.filePath(QStringLiteral("cacheB")));
        QVERIFY(libA.open() && libB.open());
        const int idA = libA.addBookFile(bookPathA);
        const int idB = libB.addBookFile(bookPathB);
        QVERIFY(idA > 0 && idB > 0);
        const QString fp = libA.fingerprintFor(idA);
        QVERIFY(!fp.isEmpty());
        QCOMPARE(libB.fingerprintFor(idB), fp);

        // Device A state: 300s read, progress 0.35, collection "Philosophy", override series, 2 highlights.
        libA.markOpened(idA);
        libA.savePosition(idA, QStringLiteral(R"({"chapter":0,"offset":15})"), 0.35);
        libA.addReadingTime(idA, 300, 4000);
        const int colA = libA.createCollection(QStringLiteral("Philosophy"));
        QVERIFY(libA.addToCollection(idA, colA));
        QVERIFY(libA.setBookMetadataOverride(idA, {{QStringLiteral("series"), QStringLiteral("Computing Classics")}}));

        Marks marksA(&libA);
        marksA.setBook(idA);
        const int h1A = marksA.addHighlight(0, 0, 21, QStringLiteral("The analytical engine"),
                                            QStringLiteral("yellow"), QStringLiteral("Ch 1"));
        const int h2A = marksA.addHighlight(0, 22, 46, QStringLiteral("weaves algebraic patterns"),
                                            QStringLiteral("blue"), QStringLiteral("Ch 1"));
        QVERIFY(h1A > 0 && h2A > 0);
        const QString h1Uuid = marksA.mark(h1A).value(QStringLiteral("uuid")).toString();
        const QString h2Uuid = marksA.mark(h2A).value(QStringLiteral("uuid")).toString();
        QVERIFY(!h1Uuid.isEmpty() && !h2Uuid.isEmpty());

        SyncBridge bridgeA(&libA);
        bridgeA.setDeviceId(QStringLiteral("device-alpha"));
        QVERIFY(!bridgeA.koreaderEnabled());
        QVERIFY(bridgeA.mirrorMarkdown());

        const QVariantMap expA = bridgeA.exportAll(syncDir);
        QVERIFY2(expA.value(QStringLiteral("ok")).toBool(), qPrintable(expA.value(QStringLiteral("error")).toString()));
        QCOMPARE(expA.value(QStringLiteral("exported")).toInt(), 1);
        QCOMPARE(expA.value(QStringLiteral("markdownWritten")).toInt(), 1);
        QVERIFY(QFileInfo::exists(syncDir + QStringLiteral("/books/") + fp + QStringLiteral(".json")));
        QVERIFY(QFileInfo::exists(syncDir + QStringLiteral("/notes/Shared Monograph.md")));
        // Default koreaderEnabled == false MUST NOT touch watched book folder.
        QVERIFY(!QFileInfo::exists(SyncBridge::koreaderMetadataPathFor(bookPathA)));

        // Device B independent offline state: 200s read, collection "To Re-read", highlight H3.
        libB.addReadingTime(idB, 200, 2500);
        const int colB = libB.createCollection(QStringLiteral("To Re-read"));
        QVERIFY(libB.addToCollection(idB, colB));
        Marks marksB(&libB);
        marksB.setBook(idB);
        const int h3B = marksB.addHighlight(0, 50, 72, QStringLiteral("Jacquard loom weaves"),
                                            QStringLiteral("green"), QStringLiteral("Ch 1"));
        QVERIFY(h3B > 0);

        SyncBridge bridgeB(&libB);
        bridgeB.setDeviceId(QStringLiteral("device-beta"));
        const QVariantMap impB = bridgeB.importAll(syncDir);
        QVERIFY(impB.value(QStringLiteral("ok")).toBool());
        QCOMPARE(impB.value(QStringLiteral("imported")).toInt(), 1);
        QCOMPARE(impB.value(QStringLiteral("marksAdded")).toInt(), 2);

        // Verify merged state on Device B: 300 + 200 = 500s, progress 0.35, union collections, override, 3 marks.
        QCOMPARE(libB.record(idB).secondsRead, qint64(500));
        QCOMPARE(libB.record(idB).progress, 0.35);
        QCOMPARE(libB.record(idB).series, QStringLiteral("Computing Classics"));
        QCOMPARE(libB.collectionsForBook(idB).size(), 2);

        // Repeated import + export MUST NOT double-count reading seconds.
        QVERIFY(bridgeB.importAll(syncDir).value(QStringLiteral("ok")).toBool());
        QCOMPARE(libB.record(idB).secondsRead, qint64(500));
        QVERIFY(bridgeB.exportAll(syncDir).value(QStringLiteral("ok")).toBool());
        QVERIFY(bridgeB.importAll(syncDir).value(QStringLiteral("ok")).toBool());
        QCOMPARE(libB.record(idB).secondsRead, qint64(500));

        // Device B deletes H1, updates H2's note, reads 50 more seconds, advances progress to 0.72, exports.
        QCOMPARE(marksB.count(), 3);
        int h1IdOnB = 0, h2IdOnB = 0;
        for (int row = 0; row < marksB.count(); ++row) {
            const int mid = marksB.data(marksB.index(row), Marks::IdRole).toInt();
            const QString u = marksB.mark(mid).value(QStringLiteral("uuid")).toString();
            if (u == h1Uuid)
                h1IdOnB = mid;
            else if (u == h2Uuid)
                h2IdOnB = mid;
        }
        QVERIFY(h1IdOnB > 0 && h2IdOnB > 0);
        marksB.remove(h1IdOnB);
        marksB.setNote(h2IdOnB, QStringLiteral("Edited on Device B"));
        libB.addReadingTime(idB, 50, 600);
        QCOMPARE(libB.record(idB).secondsRead, qint64(550));
        libB.savePosition(idB, QStringLiteral(R"({"chapter":0,"offset":64})"), 0.72);
        QVERIFY(bridgeB.exportAll(syncDir).value(QStringLiteral("ok")).toBool());

        // Device A imports: H1 deleted via tombstone, H2 updated, H3 added, 550s total, progress 0.72.
        const QVariantMap impA = bridgeA.importAll(syncDir);
        QVERIFY(impA.value(QStringLiteral("ok")).toBool());
        QCOMPARE(impA.value(QStringLiteral("marksDeleted")).toInt(), 1);
        QCOMPARE(impA.value(QStringLiteral("marksUpdated")).toInt(), 1);
        QCOMPARE(impA.value(QStringLiteral("marksAdded")).toInt(), 1);
        QCOMPARE(libA.record(idA).secondsRead, qint64(550));
        QCOMPARE(libA.record(idA).progress, 0.72);
        QCOMPARE(libA.collectionsForBook(idA).size(), 2);

        QCOMPARE(marksA.count(), 2);
        bool sawH1 = false, sawEditedH2 = false;
        for (int row = 0; row < marksA.count(); ++row) {
            const int mid = marksA.data(marksA.index(row), Marks::IdRole).toInt();
            const QVariantMap m = marksA.mark(mid);
            if (m.value(QStringLiteral("uuid")).toString() == h1Uuid)
                sawH1 = true;
            if (m.value(QStringLiteral("uuid")).toString() == h2Uuid &&
                m.value(QStringLiteral("note")).toString() == QStringLiteral("Edited on Device B"))
                sawEditedH2 = true;
        }
        QVERIFY(!sawH1);
        QVERIFY(sawEditedH2);

        // Re-exporting from A + re-importing on B keeps H1 tombstoned (never resurrects).
        QVERIFY(bridgeA.exportAll(syncDir).value(QStringLiteral("ok")).toBool());
        QVERIFY(bridgeB.importAll(syncDir).value(QStringLiteral("ok")).toBool());
        QCOMPARE(marksB.count(), 2);
        QCOMPARE(libB.record(idB).secondsRead, qint64(550));
    }

    // 11. Pure-C++ zero-eval KOReader Lua table literal parser/writer + opt-in
    //     `.sdr` progress/last_page/status/highlight bridge anchored via Marks::locateQuote().
    void syncBridgeKoreaderLuaParserAndSidecarImportExport() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QFile::remove(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) +
                      QStringLiteral("/settings.ini"));

        // 11a. Lua parser accepts rich valid KOReader tables & round-trips cleanly.
        const QString sampleLua = QStringLiteral(
            "-- KOReader sidecar comment\n"
            "--[[ multi-line\n"
            "     block comment ]]\n"
            "return {\n"
            "    [\"percent_finished\"] = 0.625,\n"
            "    [\"last_page\"] = 12,\n"
            "    [\"hex_flag\"] = 0x1A,\n"
            "    [\"negative\"] = -42,\n"
            "    status = \"complete\",\n"
            "    [\"escaped\"] = \"Line 1\\n\\\"Quoted\\\" \\u{2014} \\x41\",\n"
            "    [\"long_str\"] = [[\n"
            "Raw block line]],\n"
            "    [\"annotations\"] = {\n"
            "        [1] = {\n"
            "            [\"text\"] = \"highlighted quote\",\n"
            "            [\"color\"] = \"blue\",\n"
            "            [\"pageno\"] = 2,\n"
            "        };\n"
            "    },\n"
            "}\n");
        QVariantMap parsed;
        QString luaErr;
        QVERIFY2(SyncBridge::parseLuaTableLiteral(sampleLua, &parsed, &luaErr), qPrintable(luaErr));
        QCOMPARE(parsed.value(QStringLiteral("percent_finished")).toDouble(), 0.625);
        QCOMPARE(parsed.value(QStringLiteral("last_page")).toInt(), 12);
        QCOMPARE(parsed.value(QStringLiteral("hex_flag")).toLongLong(), qint64(26));
        QCOMPARE(parsed.value(QStringLiteral("negative")).toLongLong(), qint64(-42));
        QCOMPARE(parsed.value(QStringLiteral("status")).toString(), QStringLiteral("complete"));
        QCOMPARE(parsed.value(QStringLiteral("escaped")).toString(),
                 QStringLiteral("Line 1\n\"Quoted\" \u2014 A"));
        QCOMPARE(parsed.value(QStringLiteral("long_str")).toString(), QStringLiteral("Raw block line"));

        const QString serialized = SyncBridge::serializeLuaTableLiteral(parsed);
        QVariantMap reparsed;
        QVERIFY2(SyncBridge::parseLuaTableLiteral(serialized, &reparsed, &luaErr), qPrintable(luaErr));
        QCOMPARE(reparsed.value(QStringLiteral("escaped")).toString(), parsed.value(QStringLiteral("escaped")).toString());
        QCOMPARE(reparsed.value(QStringLiteral("percent_finished")).toDouble(), 0.625);

        // 11b. Zero-eval security: reject arbitrary code, function literals, trailing statements, deep nesting.
        for (const QString &hostile : {
                 QStringLiteral("os.execute('id')"),
                 QStringLiteral("return { f = function() return 1 end }"),
                 QStringLiteral("return { a = 1 }; os.exit(1)"),
                 QStringLiteral("return { a = require('io') }"),
                 QStringLiteral("return { a = \"unterminated }"),
                 QString(40, QLatin1Char('{')) + QString(40, QLatin1Char('}')),
             }) {
            QVariantMap bad;
            QString err;
            QVERIFY2(!SyncBridge::parseLuaTableLiteral(hostile, &bad, &err), qPrintable(hostile));
            QVERIFY(!err.isEmpty());
        }

        // 11c. End-to-end EPUB + PDF KOReader `.sdr` import & export (strictly opt-in).
        const QString booksDir = dir.filePath(QStringLiteral("watched"));
        QVERIFY(QDir().mkpath(booksDir));

        const QString epubPath = booksDir + QStringLiteral("/beacon.epub");
        QVERIFY(TestBooks::write(
            epubPath,
            makeNamedEpub("The Sea Beacon", "Eleanor Vance",
                          "<p>Before dusk, the basalt seawall echoed with distant harbor bells across cold fog.</p>")));

        const QString pdfPath = booksDir + QStringLiteral("/orbital.pdf");
        {
            QPdfWriter writer(pdfPath);
            writer.setPageSize(QPageSize(QPageSize::A4));
            writer.setResolution(72);
            writer.setTitle(QStringLiteral("Orbital Notes"));
            QPainter p(&writer);
            p.drawText(QRect(20, 60, 520, 120), QStringLiteral("Page one introduces Keplerian motion."));
            writer.newPage();
            p.drawText(QRect(20, 60, 520, 120), QStringLiteral("Lagrange equilibrium governs trojan asteroids."));
            p.end();
        }

        // Seed KOReader .sdr files beside both books.
        const QString epubSdr = SyncBridge::koreaderMetadataPathFor(epubPath);
        const QString pdfSdr = SyncBridge::koreaderMetadataPathFor(pdfPath);
        QVERIFY(QDir().mkpath(QFileInfo(epubSdr).absolutePath()));
        QVERIFY(QDir().mkpath(QFileInfo(pdfSdr).absolutePath()));

        {
            QFile ef(epubSdr);
            QVERIFY(ef.open(QIODevice::WriteOnly));
            ef.write(
                "return {\n"
                "    [\"percent_finished\"] = 0.45,\n"
                "    [\"annotations\"] = {\n"
                "        [1] = {\n"
                "            [\"chapter\"] = \"The Sea Beacon\",\n"
                "            [\"color\"] = \"blue\",\n"
                "            [\"datetime\"] = \"2026-06-10 12:30:00\",\n"
                "            [\"note\"] = \"Coastal imagery\",\n"
                "            [\"text\"] = \"basalt seawall echoed with distant harbor bells\",\n"
                "        },\n"
                "    },\n"
                "}\n");
        }
        {
            QFile pf(pdfSdr);
            QVERIFY(pf.open(QIODevice::WriteOnly));
            pf.write(
                "return {\n"
                "    [\"custom_koreader_font\"] = \"Literata\",\n"
                "    [\"doc_pages\"] = 2,\n"
                "    [\"last_page\"] = 2,\n"
                "    [\"percent_finished\"] = 0.85,\n"
                "    [\"summary\"] = { [\"status\"] = \"complete\" },\n"
                "    [\"annotations\"] = {\n"
                "        [1] = {\n"
                "            [\"pageno\"] = 2,\n"
                "            [\"color\"] = \"green\",\n"
                "            [\"datetime\"] = \"2026-06-11 08:00:00\",\n"
                "            [\"text\"] = \"Lagrange equilibrium governs trojan\",\n"
                "        },\n"
                "    },\n"
                "}\n");
        }

        Library lib(dir.filePath(QStringLiteral("data")), dir.filePath(QStringLiteral("cache")));
        QVERIFY(lib.open());
        const int epubId = lib.addBookFile(epubPath);
        const int pdfId = lib.addBookFile(pdfPath);
        QVERIFY(epubId > 0 && pdfId > 0);

        SyncBridge bridge(&lib);
        const QString syncDir = dir.filePath(QStringLiteral("sync"));

        // Default koreaderEnabled == false ignores .sdr files completely.
        QVERIFY(!bridge.koreaderEnabled());
        QVERIFY(bridge.importAll(syncDir).value(QStringLiteral("ok")).toBool());
        QCOMPARE(lib.record(pdfId).progress, 0.0);
        QCOMPARE(lib.record(pdfId).finishedAt, qint64(0));

        // Enabling koreaderEnabled imports progress, PDF last_page, status="complete", and anchored highlights.
        Marks epubMarks(&lib);
        epubMarks.setBook(epubId);
        Marks pdfMarks(&lib);
        pdfMarks.setBook(pdfId);
        bridge.setKoreaderEnabled(true);
        const QVariantMap krImp = bridge.importAll(syncDir);
        QVERIFY(krImp.value(QStringLiteral("ok")).toBool());
        QCOMPARE(krImp.value(QStringLiteral("koreaderImported")).toInt(), 2);
        QCOMPARE(lib.record(epubId).progress, 0.45);
        QCOMPARE(lib.record(pdfId).progress, 0.85);
        QVERIFY(lib.record(pdfId).finishedAt > 0);
        const QJsonObject pdfPos = QJsonDocument::fromJson(lib.record(pdfId).position.toUtf8()).object();
        QCOMPARE(pdfPos.value(QStringLiteral("chapter")).toInt(), 1);  // 0-based for last_page=2

        QCOMPARE(epubMarks.count(), 1);
        const QVariantMap em = epubMarks.mark(epubMarks.data(epubMarks.index(0), Marks::IdRole).toInt());
        QCOMPARE(em.value(QStringLiteral("color")).toString(), QStringLiteral("blue"));
        QCOMPARE(em.value(QStringLiteral("note")).toString(), QStringLiteral("Coastal imagery"));
        QVERIFY(em.value(QStringLiteral("start")).toLongLong() > 0);  // Anchored inside chapter text via locateQuote!
        QVERIFY(em.value(QStringLiteral("end")).toLongLong() > em.value(QStringLiteral("start")).toLongLong());

        QCOMPARE(pdfMarks.count(), 1);
        const QVariantMap pm = pdfMarks.mark(pdfMarks.data(pdfMarks.index(0), Marks::IdRole).toInt());
        QCOMPARE(pm.value(QStringLiteral("chapter")).toInt(), 1);
        QCOMPARE(pm.value(QStringLiteral("color")).toString(), QStringLiteral("green"));

        // Re-importing is idempotent (no duplicate highlights).
        const QVariantMap krImp2 = bridge.importAll(syncDir);
        QCOMPARE(krImp2.value(QStringLiteral("marksAdded")).toInt(), 0);

        // Exporting writes updated progress back to .sdr while preserving KOReader's own keys.
        lib.savePosition(pdfId, QStringLiteral(R"({"chapter":0,"offset":0})"), 0.5);
        const QVariantMap krExp = bridge.exportAll(syncDir);
        QVERIFY(krExp.value(QStringLiteral("ok")).toBool());
        QCOMPARE(krExp.value(QStringLiteral("koreaderWritten")).toInt(), 2);

        QFile pfRead(pdfSdr);
        QVERIFY(pfRead.open(QIODevice::ReadOnly));
        QVariantMap exportedLua;
        QVERIFY2(SyncBridge::parseLuaTableLiteral(QString::fromUtf8(pfRead.readAll()), &exportedLua, &luaErr),
                 qPrintable(luaErr));
        QCOMPARE(exportedLua.value(QStringLiteral("custom_koreader_font")).toString(), QStringLiteral("Literata"));
        QCOMPARE(exportedLua.value(QStringLiteral("last_page")).toInt(), 1);
        QCOMPARE(exportedLua.value(QStringLiteral("percent_finished")).toDouble(), 0.5);
        QCOMPARE(exportedLua.value(QStringLiteral("summary")).toMap().value(QStringLiteral("status")).toString(),
                 QStringLiteral("complete"));
        pfRead.close();
        const QByteArray damaged("return { [\"note\"] = \"recover this\"");
        QVERIFY(TestBooks::write(pdfSdr, damaged));
        bridge.setFolder(syncDir);
        QVERIFY(!bridge.importAll()["ok"].toBool());
        QVERIFY(!bridge.syncBook(pdfId));
        QVERIFY(bridge.lastError().contains(pdfSdr));
        QVERIFY(!bridge.exportAll()["ok"].toBool());
        QVERIFY(pfRead.open(QIODevice::ReadOnly));
        QCOMPARE(pfRead.readAll(), damaged);
        bridge.setKoreaderEnabled(false);
    }
};

QTEST_MAIN(W8StoragePaletteTests)
#include "tst_w8_storage_palette.moc"
