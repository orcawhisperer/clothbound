#pragma once

#include "formats/bookrecord.h"

#include <QHash>
#include <QList>
#include <QMultiHash>
#include <QSet>
#include <QSqlDatabase>
#include <QString>
#include <QStringList>

class QSqlQuery;

// Nested-safe SQLite transaction guard using SAVEPOINT, rolling back
// automatically on early return or error and tracking per-thread nesting depth.
class LibrarySavepoint {
public:
    LibrarySavepoint(QSqlDatabase database, const char *label);
    ~LibrarySavepoint();

    LibrarySavepoint(const LibrarySavepoint &) = delete;
    LibrarySavepoint &operator=(const LibrarySavepoint &) = delete;

    bool isActive() const { return m_active; }
    bool commit();
    void rollback();

    // Current active savepoint nesting depth on this thread. When
    // `connectionName` is non-empty, returns the depth for that specific
    // connection; otherwise returns the total across all connections.
    static int activeDepth(const QString &connectionName = {});

private:
    QSqlDatabase m_db;
    QString m_connectionName;
    QString m_name;
    bool m_active = false;
};

struct LibraryCollectionRow {
    int id = 0;
    QString name;
    qint64 createdAt = 0;
};

struct BookOverride {
    int bookId = 0;
    bool hasTitle = false;
    QString title;
    bool hasAuthor = false;
    QString author;
    bool hasSeries = false;
    QString series;
    bool hasSeriesIndex = false;
    double seriesIndex = 0.0;
    bool hasCover = false;
    QString cover;
    qint64 updatedAt = 0;

    bool isEmpty() const {
        return !hasTitle && !hasAuthor && !hasSeries && !hasSeriesIndex && !hasCover;
    }
};

struct LibrarySnapshot {
    QStringList folders;
    QHash<int, BookRecord> books;
    QHash<QString, int> pathToId;
    QHash<int, QString> fingerprints;
    QMultiHash<QString, int> fingerprintToIds;
    QHash<int, BookOverride> overrides;
    QHash<int, LibraryCollectionRow> collections;
    QHash<int, QSet<int>> collectionBooks;
    QHash<int, QSet<int>> bookCollections;
    QSet<int> downloadedBooks;
    QSet<int> audiobookBooks;
    QSet<int> articleSettingIds;
    QHash<int, QString> sourceUrls;
    QHash<int, QString> voiceNames;
    QHash<int, int> highlightCounts;
};

// SQLite schema management, migrations (v1..v7), connection pragmas, and
// row-level persistence helpers for library.sqlite.
namespace LibrarySchema {
// Raise with every new migration in migrate(), or existing libraries skip it.
inline constexpr int kLatestVersion = 7;

// Configures SQLite connection pragmas. When `readOnly` is true, skips WAL and
// any write-capable pragmas and enables PRAGMA query_only=ON.
bool configureConnection(QSqlDatabase &db, bool readOnly, QString *errorOut = nullptr);

// Opens and initializes (or read-only validates) a named QSQLITE connection.
// When `readOnly` is true and `validateSchema` is false, skips library.sqlite
// schema/table checks so auxiliary SQLite databases (index.sqlite, standalone
// passage_vectors DBs) share the exact same read-only + immutable=1 opener.
bool openConnection(const QString &connectionName, const QString &dbPath, bool readOnly,
                    QString *errorOut = nullptr, bool validateSchema = true);
void closeConnection(const QString &connectionName);

int schemaVersion(const QSqlDatabase &db);
bool hasTable(const QSqlDatabase &db, const QString &table, bool *out, QString *errorOut = nullptr);
bool hasColumn(const QSqlDatabase &db, const QString &table, const QString &column, bool *out,
               QString *errorOut = nullptr);

// Validates a read-only database without running any DDL or WAL writes.
// Fails closed if PRAGMA user_version > kLatestVersion or the core `books` table is absent.
bool validateReadOnly(QSqlDatabase &db, QString *errorOut = nullptr);

// Applies schema creation and incremental migrations v1..v7 inside a write
// transaction (BEGIN IMMEDIATE) or savepoint. Fails closed if
// PRAGMA user_version > kLatestVersion.
bool migrate(QSqlDatabase &db, QString *errorOut = nullptr);

const QString &bookColumns();
BookRecord readBookRecord(const QSqlQuery &query);
// Overlays non-null user metadata overrides onto `record` and recomputes
// sortTitle, sortAuthor, and workKey via BookName::identify.
void applyBookOverride(BookRecord &record, const BookOverride &ov);
// Deterministic RFC 4122 v5-shaped UUID for backfilling legacy marks or
// idempotent sidecar imports.
QString deterministicAnnotationUuid(const QString &scope, const QString &kind, int chapter, qint64 start, qint64 end,
                                    const QString &text, qint64 createdAt, int disambiguator = 0);

void loadAll(const QSqlDatabase &db, LibrarySnapshot &out);
void loadFolders(const QSqlDatabase &db, QStringList &folders);
void loadBooks(const QSqlDatabase &db, QHash<int, BookRecord> &books, QHash<QString, int> &pathToId,
               QHash<int, QString> &fingerprints, QMultiHash<QString, int> &fingerprintToIds,
               QHash<int, BookOverride> *overridesOut = nullptr);
bool loadBookRaw(const QSqlDatabase &db, int bookId, BookRecord *out);
void loadCollections(const QSqlDatabase &db, QHash<int, LibraryCollectionRow> &collections,
                     QHash<int, QSet<int>> &collectionBooks, QHash<int, QSet<int>> &bookCollections);
void loadAudioBadges(const QSqlDatabase &db, QSet<int> &downloadedBooks, QSet<int> &audiobookBooks);
void loadOnlineMeta(const QSqlDatabase &db, QSet<int> &articleSettingIds, QHash<int, QString> &sourceUrls,
                    QHash<int, QString> &voiceNames);
void loadHighlightCounts(const QSqlDatabase &db, QHash<int, int> &highlightCounts);

BookOverride readBookOverride(const QSqlDatabase &db, int bookId);
bool writeBookOverride(QSqlDatabase &db, const BookOverride &ov, QString *errorOut = nullptr);
bool deleteBookOverride(QSqlDatabase &db, int bookId, QString *errorOut = nullptr);

bool recordAnnotationTombstone(QSqlDatabase &db, const QString &bookFingerprint, const QString &uuid, qint64 deletedAt,
                               QString *errorOut = nullptr);
bool removeAnnotationTombstone(QSqlDatabase &db, const QString &bookFingerprint, const QString &uuid,
                               QString *errorOut = nullptr);
QHash<QString, qint64> loadAnnotationTombstones(const QSqlDatabase &db, const QString &bookFingerprint,
                                                QString *errorOut = nullptr);

QList<int> readChapterLengths(const QSqlDatabase &db, int bookId);
bool writeChapterLengths(QSqlDatabase &db, int bookId, const QList<int> &lengths, qint64 *totalOut = nullptr,
                         QString *errorOut = nullptr);

bool upsertBook(QSqlDatabase &db, BookRecord &record, int existingId, bool relinked, const QString &fingerprint,
                QString *errorOut = nullptr);

QString readBookSetting(const QSqlDatabase &db, int bookId, const QString &key);
bool writeBookSetting(QSqlDatabase &db, int bookId, const QString &key, const QString &value,
                      QString *errorOut = nullptr);

bool insertFolder(QSqlDatabase &db, const QString &folder, qint64 addedAt, QString *errorOut = nullptr);
bool removeFolderAndMarkMissing(QSqlDatabase &db, const QString &folder, const QList<int> &idsToMarkMissing,
                                QString *errorOut = nullptr);
bool updateMissingFlags(QSqlDatabase &db, const QList<QPair<int, bool>> &updates, QString *errorOut = nullptr);
bool setBookIntColumn(QSqlDatabase &db, int bookId, const char *column, qint64 value, QString *errorOut = nullptr);
bool updateBookPosition(QSqlDatabase &db, int bookId, const QString &position, double progress,
                        QString *errorOut = nullptr);

int insertCollection(QSqlDatabase &db, const QString &name, qint64 createdAt, QString *errorOut = nullptr);
bool renameCollection(QSqlDatabase &db, int id, const QString &name, QString *errorOut = nullptr);
bool deleteCollection(QSqlDatabase &db, int id, QString *errorOut = nullptr);
bool addBookToCollection(QSqlDatabase &db, int bookId, int collectionId, qint64 addedAt,
                         QString *errorOut = nullptr);
bool addBooksToCollection(QSqlDatabase &db, const QList<QPair<int, int>> &bookCollectionPairs, qint64 addedAt,
                          QString *errorOut = nullptr);
bool removeBookFromCollection(QSqlDatabase &db, int bookId, int collectionId, QString *errorOut = nullptr);
}  // namespace LibrarySchema
