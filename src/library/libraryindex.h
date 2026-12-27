#pragma once

#include <QList>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QThreadPool>
#include <QVariantList>
#include <atomic>
#include <memory>

class Library;

// The words of every book, searchable at once: an SQLite FTS5 index of each
// chapter's text (as the reader sees it, so offsets jump to the right place),
// kept in the cache where it can always be rebuilt. Books are read into it
// one at a time on a dedicated background thread; a changed file is read again,
// and a removed one dropped.
class LibraryIndex : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(QString path READ path CONSTANT)
    Q_PROPERTY(bool indexing READ indexing NOTIFY progressChanged)
    Q_PROPERTY(int done READ done NOTIFY progressChanged)
    Q_PROPERTY(int total READ total NOTIFY progressChanged)
    Q_PROPERTY(int bookCount READ bookCount NOTIFY progressChanged)
    Q_PROPERTY(double megabytes READ megabytes NOTIFY progressChanged)

public:
    // A book to index: where it is and when it last changed.
    struct Source {
        int id = 0;
        QString path;
        QString format;
        qint64 mtime = 0;
    };

    explicit LibraryIndex(const QString &path = {}, QObject *parent = nullptr);
    // Follow a live library. Standalone indexes can still use update() directly.
    explicit LibraryIndex(Library &library, const QString &path = {}, QObject *parent = nullptr);
    ~LibraryIndex() override;

    bool available() const { return m_available; }
    QString path() const { return m_path; }
    bool indexing() const { return m_indexing; }
    int done() const { return m_done; }
    int total() const { return m_total; }
    int bookCount() const;
    double megabytes() const;

    // Brings the index in line with the library: new and changed books are
    // read in, books no longer listed are dropped.
    void update(const QList<Source> &books);
    // [{bookId, chapter, offset, snippet}], best first; the snippet marks the
    // matched words with ‹ and ›. Pass `bookId > 0` to scope to one book.
    Q_INVOKABLE QVariantList search(const QString &query, int limit = 8, int bookId = 0) const;
    Q_INVOKABLE void rebuild();
    // The text of a chapter between two offsets, for showing a passage.
    Q_INVOKABLE QString passage(int bookId, int chapter, qint64 start, qint64 end) const;
    void cancel();

    // The FTS5 query for what someone typed: each word must appear, the last
    // as a prefix, quotes and operators taken literally.
    static QString matchExpression(const QString &query);
    // Reads one book's chapters into the index at `databasePath`; false when
    // the book can't be opened or indexing was cancelled.
    static bool indexBook(const QString &databasePath, const Source &book,
                          const std::atomic<bool> *cancel = nullptr);

signals:
    void progressChanged();

private:
    struct WorkerState;

    bool ensureDatabase() const;
    void next();

    QString m_path;
    QPointer<Library> m_library;
    QString m_connection;
    mutable bool m_available = false;
    bool m_indexing = false;
    bool m_rebuilding = false;
    int m_done = 0;
    int m_total = 0;
    QThreadPool m_pool;
    QList<Source> m_queue;
    qsizetype m_queueHead = 0;
    QSet<int> m_queuedIds;
    int m_activeBookId = 0;
    qint64 m_activeMtime = 0;
    QString m_activePath;
    QList<Source> m_last;
    std::shared_ptr<std::atomic<bool>> m_cancel;
    std::shared_ptr<std::atomic<bool>> m_activeTaskCancel;
    std::shared_ptr<WorkerState> m_worker;
    quint64 m_generation = 0;
};
