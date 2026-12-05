#pragma once

#include <QHash>
#include <QList>
#include <QMutex>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <functional>
#include <memory>

class AiServices;
namespace Ai { class Reply; }

// A book cut into passages of a paragraph or a few, each with its vector
// from an embedder (kept in the library's database, so a book is indexed
// once per model). Finds the passages closest in meaning to a question, or,
// without an embedder, the ones sharing its rarer words. Never past a limit
// the caller sets: the reader's place, for anything spoiler-safe.
class PassageIndex : public QObject {
    Q_OBJECT

public:
    static constexpr double minSemanticScore = 0.25;

    struct Passage {
        int chapter = 0;
        qint64 start = 0;
        qint64 end = 0;
        QString text;
    };
    struct Hit {
        Passage passage;
        double score = 0;
        double semantic = 0;
        double lexical = 0;
        QString matchKind;  // "hybrid", "semantic", or "lexical"
    };

    PassageIndex(AiServices *ai, const QString &databaseConnection, QObject *parent = nullptr, bool readOnly = false);
    ~PassageIndex() override { cancel(); }
    // Removes passage_vectors rows whose book_id no longer exists in `books`.
    int pruneOrphans();

    // Paragraph-aligned passages of about `size` characters.
    static QList<Passage> split(int chapter, const QString &text, int size = 1100);
    // BM25 lexical scoring: for when there's no embedder, and blended in hybrid search.
    static QList<Hit> byWords(const QList<Passage> &passages, const QString &query, int count);
    // Blends cosine vector similarity with BM25 lexical matches via Reciprocal Rank Fusion.
    static QList<Hit> fuseHybrid(const QList<Passage> &passages, const QList<double> &cosines,
                                 const QString &query, int count, double minCosine = minSemanticScore);
    static double cosine(const QList<float> &a, const QList<float> &b);
    // Normalizes an embedding vector to unit L2 norm (returns input unchanged if norm == 0).
    static QList<float> normalize(const QList<float> &vector);
    // Minimum dimension at which newly stored vectors use tagged symmetric int8 quantization
    // (smaller vectors keep raw normalized float32 since the 8-byte header outweighs savings).
    static constexpr qsizetype kMinQuantizeDims = 16;
    // Tagged Q8 binary header: 4-byte magic ('Q','8','\0','\1') + 4-byte LE float32 scale.
    static constexpr qsizetype kQuantizedHeaderBytes = 8;
    // Above this passage count, rankLibrary() uses IVF-Q8 coarse centroids + exact Q8 SIMD rerank.
    static constexpr qsizetype kIvfThreshold = 16384;
    // Encodes a vector as a tagged symmetric int8-quantized unit vector BLOB (8 + dims bytes).
    static QByteArray quantize(const QList<float> &vector);
    // Decodes a tagged Q8 BLOB or legacy raw float32 BLOB back to float32 (empty on invalid input).
    static QList<float> dequantize(const QByteArray &blob);
    // Returns true iff `blob` carries a valid tagged Q8 header and at least one int8 element.
    static bool isQuantizedBlob(const QByteArray &blob);

    // Embeds what isn't yet (calling `progress` with the share done), pruning
    // stale passage_vectors rows when the book's passage key set changes, then
    // calls `done` (with an error message, or "").
    void build(int bookId, const QList<Passage> &passages, std::function<void(double)> progress,
               std::function<void(const QString &)> done, bool pruneOtherChapters = true);
    // The `count` passages closest to `query` among `passages` (which the
    // caller has already cut at the reader's place). Uses hybrid vector+BM25
    // when the embedder has them all, BM25 otherwise; runs loading & scoring
    // off the GUI thread.
    void search(int bookId, const QList<Passage> &passages, const QString &query, int count,
                std::function<void(const QList<Hit> &, bool byMeaning)> done);
    // How many of a book's passages have vectors for the current embedder.
    int indexed(int bookId) const;
    // True iff every passage in `passages` has an exact stored key for the current embedder.
    bool hasAllPassages(int bookId, const QList<Passage> &passages) const;
    // Drops cached in-memory Q8 library slabs (used by tests or after bulk maintenance).
    static void clearLibrarySlabCache();

    // A passage anywhere in the library, close in meaning to a question.
    struct LibraryHit {
        int bookId = 0;
        int chapter = 0;
        qint64 start = 0;
        qint64 end = 0;
        double score = 0;
    };
    // Every stored passage vector for `model`, in every book (or only `bookIds`
    // when non-empty), ranked by closeness to `asked`: the best `count` at or above `minCosine`.
    static QList<LibraryHit> rankLibrary(const QString &dbPath, const QString &model, const QList<float> &asked,
                                         int count, double minCosine = minSemanticScore,
                                         const QSet<int> &bookIds = {});
    // Searches every book prepared for the current embedder (or only `bookIds` when non-empty;
    // only the question is embedded); `done` gets the hits, or none without one.
    void searchLibrary(const QString &query, int count, std::function<void(const QList<LibraryHit> &)> done,
                       const QSet<int> &bookIds = {});
    // How many books have passages with vectors for the current embedder.
    int booksPrepared() const;
    void cancel();

private:
    struct VectorCache {
        QMutex mutex;
        int bookId = 0;
        QString model;
        qint64 dataVersion = -1;
        // Raw packed BLOBs (tagged Q8 or legacy float32) to keep RAM ~4x smaller and score via SIMD directly.
        QHash<QString, QByteArray> vectors;
        bool loaded = false;
    };

    QString model() const;
    QString databasePath() const;
    qint64 currentDataVersion() const;
    QHash<QString, QByteArray> load(int bookId, const QString &modelName = {}) const;
    static QHash<QString, QByteArray> loadFromFile(const QString &dbPath, int bookId, const QString &modelName);
    void loadVectorsAsync(int bookId, const QString &modelName, int expectedCount,
                          std::function<bool()> stillValid,
                          std::function<void(const QHash<QString, QByteArray> &)> then);
    int pruneStaleKeys(int bookId, const QString &modelName, const QHash<QString, QByteArray> &have,
                       const QSet<QString> &wantedKeys, bool pruneOtherChapters, const QSet<int> &coveredChapters);
    bool store(int bookId, const QString &modelName, const Passage &passage, const QList<float> &vector);
    static QString keyOf(const Passage &passage);
    void embedNext(int bookId);

    AiServices *m_ai;
    QString m_connection;
    bool m_readOnly = false;
    std::shared_ptr<VectorCache> m_cache;
    // The build under way.
    QString m_buildModel;
    QList<Passage> m_todo;
    int m_total = 0;
    std::function<void(double)> m_progress;
    std::function<void(const QString &)> m_done;
    QPointer<Ai::Reply> m_reply;
    QPointer<Ai::Reply> m_searchReply;
    QPointer<Ai::Reply> m_libraryReply;
    int m_generation = 0;
    int m_searchGeneration = 0;
    int m_libraryGeneration = 0;
};
