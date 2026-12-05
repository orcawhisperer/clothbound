#pragma once

#include "formats/bookrecord.h"
#include "library/libraryreadstore.h"
#include "library/libraryschema.h"

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QSet>
#include <QString>
#include <QVariantList>

#include <memory>

class AiServices;
class Library;
class LibraryIndex;
class LocalModels;
class PassageIndex;
class QSqlDatabase;

// Strictly read-only library query engine shared by McpServer and the
// WebEngine-free clothbound-mcp headless CLI.
//
// Delegates read-only SQLite opening/book+collection loading to LibrarySchema
// and FTS5, outline, passage extraction, and marks queries to LibraryReadStore,
// while maintaining one persistent read-only index.sqlite handle and true
// Reciprocal Rank Fusion (RRF) for hybrid semantic+lexical passage search.
class LibraryQueryService {
public:
    struct Options {
        QString indexPath;
        QString libraryPath;
    };

    using ReadPassageRequest = LibraryReadStore::PassageRequest;
    using ReadPassageResult = LibraryReadStore::PassageExcerpt;

    explicit LibraryQueryService(Library *library = nullptr,
                                 LibraryIndex *index = nullptr,
                                 AiServices *ai = nullptr,
                                 const Options &options = {});
    ~LibraryQueryService();

    LibraryQueryService(const LibraryQueryService &) = delete;
    LibraryQueryService &operator=(const LibraryQueryService &) = delete;

    // Default XDG file locations matching Clothbound's QStandardPaths layout.
    static QString defaultSettingsFile();
    static QString defaultIndexFile();
    static QString defaultLibraryFile();

    // Opens an existing SQLite database strictly read-only via
    // LibrarySchema::openConnection(..., readOnly=true, ..., validateSchema=false).
    static bool openSqliteReadOnly(const QString &dbPath,
                                   const QString &connName,
                                   QSqlDatabase *outDb,
                                   QString *errorOut = nullptr);

    // Opens options.libraryPath (or defaultLibraryFile()) strictly read-only
    // when no live Library* was injected.
    bool openReadOnlyLibrary(QString *errorOut = nullptr);
    bool isReadOnlyLibraryOpen() const { return m_roLibraryOpen; }
    bool ensureReadOnlyLibraryLoaded() const;
    bool hasLibraryData() const;

    void setLocalEmbedder(LocalModels *local) { m_localEmbedder = local; }
    LocalModels *localEmbedder() const { return m_localEmbedder; }

    QString libraryDatabasePath() const;
    QString resolvedIndexPath() const;
    bool hasPassageVectors() const;
    int readOnlyIndexOpenCount() const { return m_roIndex.openCount(); }

    // Book and collection accessors.
    QList<BookRecord> visibleRecords() const;
    BookRecord bookRecord(int bookId) const;
    QVariantList allCollections() const;
    QVariantList collectionsForBook(int bookId) const;
    bool isBookInCollection(int bookId, int colId) const;
    static int resolveCollectionId(const QVariantList &collections, const QString &collectionArg);

    // Resolves a user-supplied book selector (numeric book id, file path, or
    // title/author substring) against visible books in the library.
    QList<BookRecord> matchBooks(const QString &selector) const;

    // Cached EPUB TOC chapter title lookup (validated against book mtime & path).
    QString chapterTitleFor(const BookRecord &rec, int chapter) const;

    // Passage extraction: chapter_rows B-tree JOIN -> chapter_text fallback ->
    // injected LibraryIndex -> direct EPUB/PDF chapter/page extraction.
    QString extractPassageText(int bookId, int chapter, qint64 start, qint64 end) const;

    // Structured query operations reusable by MCP tools, MCP resources, and CLI.
    QJsonObject listBooks(const QString &query = {},
                          const QString &format = {},
                          const QString &collection = {},
                          int limit = 50) const;

    QJsonObject searchLibrary(const QString &query,
                              int bookId = 0,
                              int limit = 15,
                              QString *errorOut = nullptr) const;

    QJsonObject searchPassages(const QString &query,
                               int bookId = 0,
                               const QString &collection = {},
                               int limit = 8,
                               QString *errorOut = nullptr,
                               bool *hadContentOut = nullptr) const;

    QJsonObject bookOutline(int bookId, QString *errorOut = nullptr) const;

    ReadPassageResult readPassage(const ReadPassageRequest &req) const;

    QJsonObject listMarks(int bookId = 0,
                          const QString &query = {},
                          int limit = 50,
                          QString *errorOut = nullptr) const;

    // Renders highlights, notes, and bookmarks for one book (or all books when
    // bookId == 0) as Markdown without touching writable SQLite connections.
    QString formatMarksMarkdown(int bookId = 0,
                                const QString &query = {},
                                int limit = 200,
                                QString *errorOut = nullptr,
                                int *markCountOut = nullptr) const;

private:
    struct CachedChapterTitles {
        qint64 mtime = 0;
        QString path;
        QHash<int, QString> titles;
    };

    QSqlDatabase activeLibraryDb() const;
    QVariantList searchFtsReadOnly(const QString &query, int limit, int bookId) const;
    QList<LibraryReadStore::AnnotationRow> queryAnnotations(int bookId, const QString &query, int limit,
                                                            QString *errorOut) const;

    Library *m_library = nullptr;
    LibraryIndex *m_index = nullptr;
    AiServices *m_ai = nullptr;
    LocalModels *m_localEmbedder = nullptr;
    mutable std::unique_ptr<PassageIndex> m_passageIndex;
    QString m_indexPath;
    QString m_libraryPath;

    // Strictly read-only SQLite library backing (used when m_library == nullptr).
    mutable QString m_roLibraryConn;
    mutable bool m_roLibraryOpen = false;
    mutable qint64 m_roDataVersion = -1;
    mutable bool m_roSnapshotLoaded = false;
    mutable QHash<int, BookRecord> m_roBooks;
    mutable QList<LibraryCollectionRow> m_roCollections;
    mutable QHash<int, QSet<int>> m_roBookCollections;

    // Persistent strictly read-only SQLite handle for index.sqlite.
    mutable LibraryReadStore::IndexHandle m_roIndex;

    mutable QHash<int, CachedChapterTitles> m_chapterTitleCache;
};
