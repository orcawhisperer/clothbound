#pragma once

#include "formats/bookrecord.h"

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QPair>
#include <QSet>
#include <QSqlDatabase>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <functional>

class EpubBook;
class PdfBook;

// Shared strictly read-only SQLite, FTS5 index, EPUB/PDF passage & outline
// extraction, and annotation search/Markdown query helpers in
// clothbound_headless (reused by LibraryQueryService, PaletteSearchService,
// LibraryIndex, Marks, and SyncBridge).
namespace LibraryReadStore {

// RAII wrapper for a short-lived strictly read-only SQLite connection backed by
// LibrarySchema::openConnection(..., /*readOnly=*/true, ..., validateSchema).
class ScopedReadOnlyConnection {
public:
    explicit ScopedReadOnlyConnection(const QString &dbPath, bool validateSchema = false,
                                      const QString &prefix = QStringLiteral("ro-sql-"));
    ~ScopedReadOnlyConnection();

    ScopedReadOnlyConnection(const ScopedReadOnlyConnection &) = delete;
    ScopedReadOnlyConnection &operator=(const ScopedReadOnlyConnection &) = delete;

    bool isOpen() const { return m_open; }
    QSqlDatabase database() const;
    const QString &connectionName() const { return m_connName; }
    const QString &errorString() const { return m_error; }

private:
    QString m_connName;
    QString m_error;
    bool m_open = false;
};

// Persistent strictly read-only SQLite handle for index.sqlite (reused across
// FTS5 searches and passage extracts; auto-reopens when path or inode changes).
class IndexHandle {
public:
    IndexHandle() = default;
    ~IndexHandle();

    IndexHandle(const IndexHandle &) = delete;
    IndexHandle &operator=(const IndexHandle &) = delete;

    bool ensureOpen(const QString &indexPath, QSqlDatabase *dbOut = nullptr);
    void close();
    bool isOpen() const { return m_open; }
    int openCount() const { return m_openCount; }

private:
    QString m_connName;
    QString m_path;
    bool m_open = false;
    quint64 m_dev = 0;
    quint64 m_ino = 0;
    int m_openCount = 0;
};

struct FtsHit {
    int bookId = 0;
    int chapter = 0;
    qint64 offset = 0;
    QString snippet;
};

struct AnnotationRow {
    int id = 0;
    int bookId = 0;
    QString uuid;
    QString bookTitle;
    QString bookAuthor;
    QString bookFormat;
    QString kind;
    int chapter = 0;
    qint64 start = 0;
    qint64 end = 0;
    QString quote;
    QString note;
    QString color;
    QString label;
    QString prefix;
    QString suffix;
    qint64 createdAt = 0;
    qint64 updatedAt = 0;
    int score = 0;
};

struct NormalizedMarkCacheEntry {
    qint64 updatedAt = 0;
    QString rawNote;
    QString rawQuote;
    QString rawLabel;
    QString rawBookTitle;
    QString rawBookAuthor;
    QString hayNote;
    QString hayText;
    QString hayMeta;
};

struct PassageRequest {
    int bookId = 0;
    bool hasChapter = false;
    int chapter = 0;
    bool hasPage = false;
    int page = 0;
    bool hasPageEnd = false;
    int pageEnd = 0;
    int offset = 0;
    int maxChars = 8000;
};

struct PassageExcerpt {
    bool ok = false;
    QString error;
    BookRecord book;
    int chapter = 0;
    QString chapterTitle;
    int page = 0;
    int pageEnd = 0;
    qsizetype offset = 0;
    qsizetype totalChars = 0;
    bool truncated = false;
    QString citation;
    QString text;

    QJsonObject toJson() const;
};

// FTS5 index.sqlite read helpers.
QList<FtsHit> searchFts(const QSqlDatabase &indexDb, const QString &query, int limit, int bookId = 0,
                        const std::function<bool()> &isCancelled = {});
QString readPassageFromIndex(const QSqlDatabase &indexDb, int bookId, int chapter, qint64 start, qint64 end);
QString readChapterBodyFromIndex(const QSqlDatabase &indexDb, int bookId, int chapter);
QHash<int, QPair<qint64, QString>> readIndexedMap(const QSqlDatabase &indexDb);
bool databaseHasPassageVectors(const QSqlDatabase &db);

// Text & query utilities.
QString cleanSnippet(QString snippet);
QStringList significantQueryTerms(const QString &query);

// EPUB / PDF chapter, outline, passage, and lexical fallback extraction.
QString epubChapterTitle(const EpubBook &epub, int spineIndex);
QString pdfSectionTitle(const PdfBook &pdf, int pageIndex);
QString extractChapterText(const BookRecord &rec, int chapter);
QString extractBookPassage(const BookRecord &rec, int chapter, qint64 start, qint64 end);
QList<QPair<int, int>> findCandidateChapters(const QSqlDatabase &indexDb, const QString &query, int limit, int bookId,
                                             const QSet<int> &allowedBooks);
void readBookChapters(const QSqlDatabase &indexDb, bool indexReady,
                      const QHash<int, QPair<qint64, QString>> &indexedMap, const BookRecord &rec,
                      const QList<int> &chaptersToRead,
                      const std::function<void(int chapter, const QString &text)> &emitChapter);
QList<BookRecord> matchBooks(const QList<BookRecord> &visibleBooks, const QString &selector,
                             const std::function<BookRecord(int)> &lookupById);
QVariantList searchUnindexedBooksLexical(const QList<BookRecord> &candidateBooks,
                                         const QHash<int, QPair<qint64, QString>> &indexedMap, const QString &query,
                                         int limit);
QJsonObject buildBookOutline(const BookRecord &rec, const QVariantList &collections, QString *errorOut = nullptr);
PassageExcerpt readBookPassage(const BookRecord &rec, const PassageRequest &req, int minMaxChars, int hardCapMaxChars);

// Shared annotation query & Markdown rendering helpers (overlays book_overrides when present).
QList<AnnotationRow> loadVisibleAnnotations(const QSqlDatabase &db, int scopeBookId = 0,
                                            const std::function<bool()> &isCancelled = {});
QList<AnnotationRow> searchAnnotations(const QSqlDatabase &db, const QString &query, int limit, int scopeBookId = 0,
                                       int currentBookId = 0, QHash<int, NormalizedMarkCacheEntry> *cache = nullptr,
                                       const std::function<bool()> &isCancelled = {});
QList<AnnotationRow> listBookAnnotations(const QSqlDatabase &db, const BookRecord &book, const QString &query,
                                         int limit);
QString formatBlockquote(const QString &raw);
QString formatAnnotationsMarkdown(const QString &title, const QString &author, const QList<AnnotationRow> &marks,
                                  bool obsidian = false);
QString formatGroupedAnnotationsMarkdown(const QList<AnnotationRow> &marks, bool obsidian = false);

}  // namespace LibraryReadStore
