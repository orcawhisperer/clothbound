#include "ai/passageindex.h"

#include "ai/aiservices.h"
#include "ai/aiusage.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDate>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QThread>
#include <QUrl>
#include <QUuid>
#include <QtConcurrentRun>
#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <numeric>
#include <queue>
#include <random>
#include <vector>

namespace {

inline bool isCjkIdeographOrKana(QChar c) {
    const QChar::Script s = c.script();
    return s == QChar::Script_Han || s == QChar::Script_Hiragana || s == QChar::Script_Katakana;
}

inline QChar foldCanonicalBase(QChar c) {
    // Never decompose Korean Hangul syllables into Jamo.
    if (c.script() == QChar::Script_Hangul)
        return c;
    while (c.decompositionTag() == QChar::Canonical) {
        const QString dec = c.decomposition();
        if (dec.isEmpty())
            break;
        bool trailingMarksOnly = true;
        for (qsizetype k = 1; k < dec.size(); ++k) {
            if (dec[k].category() != QChar::Mark_NonSpacing) {
                trailingMarksOnly = false;
                break;
            }
        }
        if (!trailingMarksOnly)
            break;
        c = dec.front();
    }
    return c;
}

QStringList wordsOf(const QString &text) {
    QStringList out;
    const qsizetype n = text.size();
    QString current;
    current.reserve(32);
    QString cjkRun;

    auto flushWord = [&] {
        while (!current.isEmpty() && current.front() == QLatin1Char('\''))
            current.remove(0, 1);
        while (!current.isEmpty() && current.back() == QLatin1Char('\''))
            current.chop(1);
        if (current.size() >= 3 && current.endsWith(QLatin1String("'s")))
            current.chop(2);
        if (!current.isEmpty())
            out.append(current);
        current.clear();
    };

    auto flushCjk = [&] {
        if (cjkRun.isEmpty())
            return;
        for (qsizetype j = 0; j < cjkRun.size(); ++j)
            out.append(cjkRun.mid(j, 1));
        for (qsizetype j = 0; j + 1 < cjkRun.size(); ++j)
            out.append(cjkRun.mid(j, 2));
        cjkRun.clear();
    };

    for (qsizetype i = 0; i < n; ++i) {
        QChar c = text[i];
        if (c.isHighSurrogate() && i + 1 < n && text[i + 1].isLowSurrogate()) {
            flushWord();
            flushCjk();
            const uint cp = QChar::surrogateToUcs4(c, text[i + 1]);
            if (QChar::isLetterOrNumber(cp))
                out.append(text.mid(i, 2));
            ++i;
            continue;
        }
        if (c.category() == QChar::Mark_NonSpacing)
            continue;
        if (c == QChar(0x2019) || c == QChar(0x2018))
            c = QLatin1Char('\'');
        if (isCjkIdeographOrKana(c)) {
            flushWord();
            cjkRun.append(c);
            continue;
        }
        flushCjk();
        if (c.isLetterOrNumber() || c == QLatin1Char('\'')) {
            current.append(foldCanonicalBase(c).toLower());
        } else {
            flushWord();
        }
    }
    flushWord();
    flushCjk();
    return out;
}

const QSet<QString> &stopWords() {
    static const QSet<QString> words = {
        QStringLiteral("a"),    QStringLiteral("i"),    QStringLiteral("am"),   QStringLiteral("an"),
        QStringLiteral("as"),   QStringLiteral("at"),   QStringLiteral("be"),   QStringLiteral("by"),
        QStringLiteral("do"),   QStringLiteral("go"),   QStringLiteral("he"),   QStringLiteral("if"),
        QStringLiteral("in"),   QStringLiteral("is"),   QStringLiteral("it"),   QStringLiteral("me"),
        QStringLiteral("my"),   QStringLiteral("no"),   QStringLiteral("of"),   QStringLiteral("on"),
        QStringLiteral("or"),   QStringLiteral("so"),   QStringLiteral("to"),   QStringLiteral("up"),
        QStringLiteral("us"),   QStringLiteral("we"),   QStringLiteral("the"),  QStringLiteral("and"),
        QStringLiteral("that"), QStringLiteral("was"),  QStringLiteral("for"),  QStringLiteral("with"),
        QStringLiteral("his"),  QStringLiteral("her"),  QStringLiteral("had"),  QStringLiteral("but"),
        QStringLiteral("not"),  QStringLiteral("you"),  QStringLiteral("what"), QStringLiteral("who"),
        QStringLiteral("why"),  QStringLiteral("how"),  QStringLiteral("does"), QStringLiteral("did"),
        QStringLiteral("this"), QStringLiteral("from"), QStringLiteral("they"), QStringLiteral("there"),
        QStringLiteral("were"), QStringLiteral("have"), QStringLiteral("him"),  QStringLiteral("she"),
        QStringLiteral("are"),  QStringLiteral("when"), QStringLiteral("about"), QStringLiteral("into"),
        QStringLiteral("their"), QStringLiteral("which"),
    };
    return words;
}

struct Bm25Corpus {
    struct Key {
        quint64 h1 = 0;
        quint64 h2 = 0;
        qsizetype count = 0;
        bool operator==(const Key &o) const { return h1 == o.h1 && h2 == o.h2 && count == o.count; }
    };
    Key key;
    QHash<QString, QList<QPair<int, int>>> postings;  // term -> [(docIdx, tf)]
    QList<int> docLen;
    double avgdl = 1.0;
};

Bm25Corpus::Key fingerprintPassages(const QList<PassageIndex::Passage> &passages) {
    quint64 h1 = 14695981039346656037ULL;
    quint64 h2 = 0x9e3779b97f4a7c15ULL;
    auto mix = [&](quint64 v) {
        h1 ^= v;
        h1 *= 1099511628211ULL;
        h2 ^= v + 0x9e3779b97f4a7c15ULL + (h2 << 6) + (h2 >> 2);
    };
    mix(quint64(passages.size()));
    for (const PassageIndex::Passage &p : passages) {
        mix(quint64(p.chapter));
        mix(quint64(p.start));
        mix(quint64(p.end));
        mix(quint64(p.text.size()));
        const QChar *data = p.text.constData();
        const qsizetype len = p.text.size();
        for (qsizetype i = 0; i < len; ++i)
            mix(quint64(data[i].unicode()));
    }
    return {h1, h2, passages.size()};
}

std::shared_ptr<const Bm25Corpus> getOrBuildBm25Corpus(const QList<PassageIndex::Passage> &passages) {
    static QMutex cacheMutex;
    static QList<std::shared_ptr<const Bm25Corpus>> cache;
    constexpr int kMaxCachedCorpora = 8;

    const Bm25Corpus::Key key = fingerprintPassages(passages);
    {
        QMutexLocker lock(&cacheMutex);
        for (qsizetype i = 0; i < cache.size(); ++i) {
            if (cache[i]->key == key) {
                auto found = cache[i];
                if (i != cache.size() - 1) {
                    cache.removeAt(i);
                    cache.append(found);
                }
                return found;
            }
        }
    }

    auto corpus = std::make_shared<Bm25Corpus>();
    corpus->key = key;
    corpus->docLen.reserve(passages.size());
    qint64 totalLen = 0;
    for (qsizetype i = 0; i < passages.size(); ++i) {
        const QStringList words = wordsOf(passages[i].text);
        corpus->docLen.append(int(words.size()));
        totalLen += words.size();
        QHash<QString, int> tf;
        for (const QString &w : words)
            ++tf[w];
        for (auto it = tf.cbegin(); it != tf.cend(); ++it)
            corpus->postings[it.key()].append({int(i), it.value()});
    }
    corpus->avgdl = passages.isEmpty() ? 1.0 : qMax(1.0, double(totalLen) / double(passages.size()));

    {
        QMutexLocker lock(&cacheMutex);
        for (const auto &existing : std::as_const(cache))
            if (existing->key == key)
                return existing;
        if (cache.size() >= kMaxCachedCorpora)
            cache.removeFirst();
        cache.append(corpus);
    }
    return corpus;
}

QList<double> bm25Scores(const QList<PassageIndex::Passage> &passages, const QString &query) {
    QList<double> scores(passages.size(), 0.0);
    if (passages.isEmpty())
        return scores;
    const QStringList rawTerms = wordsOf(query);
    QStringList terms;
    for (const QString &w : rawTerms)
        if (!stopWords().contains(w) && !terms.contains(w))
            terms.append(w);
    if (terms.isEmpty()) {
        for (const QString &w : rawTerms)
            if (!terms.contains(w))
                terms.append(w);
    }
    if (terms.isEmpty())
        return scores;

    const std::shared_ptr<const Bm25Corpus> corpus = getOrBuildBm25Corpus(passages);
    const double N = double(passages.size());
    const double avgdl = corpus->avgdl;
    constexpr double k1 = 1.5;
    constexpr double b = 0.75;
    for (const QString &term : std::as_const(terms)) {
        const auto it = corpus->postings.constFind(term);
        if (it == corpus->postings.cend() || it->isEmpty())
            continue;
        const double d = double(it->size());
        const double idf = std::log(1.0 + (N - d + 0.5) / (d + 0.5));
        for (const auto &[docIdx, tfCount] : *it) {
            const double dl = double(corpus->docLen[docIdx]);
            const double tf = double(tfCount);
            scores[docIdx] += idf * (tf * (k1 + 1.0)) / (tf + k1 * (1.0 - b + b * dl / avgdl));
        }
    }
    return scores;
}

constexpr char kQ8Magic[4] = {'Q', '8', '\0', '\1'};
constexpr qsizetype kQ8HeaderBytes = PassageIndex::kQuantizedHeaderBytes;
static_assert(kQ8HeaderBytes == 8);

inline void writeLeFloat(char *dst, float value) {
    quint32 bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    qToLittleEndian<quint32>(bits, dst);
}

inline float readLeFloat(const char *src) {
    const quint32 bits = qFromLittleEndian<quint32>(src);
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

inline bool hasQ8Magic(const char *data, qsizetype bytes) {
    return data && bytes >= kQ8HeaderBytes &&
           data[0] == kQ8Magic[0] && data[1] == kQ8Magic[1] &&
           data[2] == kQ8Magic[2] && data[3] == kQ8Magic[3];
}

QByteArray packFloat32(const QList<float> &vector) {
    return QByteArray(reinterpret_cast<const char *>(vector.constData()), vector.size() * qsizetype(sizeof(float)));
}

QByteArray packForStorage(const QList<float> &vector) {
    if (vector.size() >= PassageIndex::kMinQuantizeDims)
        return PassageIndex::quantize(vector);
    return packFloat32(PassageIndex::normalize(vector));
}

// 16-wide int16 x int8 -> int32 SIMD-vectorizable dot product block.
// For n <= 4096, each of the 16 int32_t lanes sums at most 256 products of
// [-32767, 32767] * [-128, 127], strictly <= 1,073,709,056 < INT32_MAX / 2,
// guaranteeing zero signed int32 overflow; final lane reduction uses int64_t.
inline int64_t dotInt8x16Block16(const int16_t *a, const int8_t *b, qsizetype n) {
    alignas(32) int32_t acc[16] = {};
    qsizetype i = 0;
    for (; i + 16 <= n; i += 16) {
        for (int k = 0; k < 16; ++k)
            acc[k] += int32_t(a[i + k]) * int32_t(b[i + k]);
    }
    int32_t tail = 0;
    for (; i < n; ++i)
        tail += int32_t(a[i]) * int32_t(b[i]);
    int64_t sum = int64_t(tail);
    for (int k = 0; k < 16; ++k)
        sum += int64_t(acc[k]);
    return sum;
}

inline int64_t dotInt8x16_16(const int16_t *a, const int8_t *b, qsizetype n) {
    constexpr qsizetype kBlock = 4096;
    if (n <= kBlock)
        return dotInt8x16Block16(a, b, n);
    int64_t total = 0;
    for (qsizetype off = 0; off < n; off += kBlock)
        total += dotInt8x16Block16(a + off, b + off, qMin(kBlock, n - off));
    return total;
}

// 8-wide float32 SLP-vectorizable dot product + normB^2 kernel (used for legacy fp32 BLOBs).
// Explicit 8-lane accumulation lets GCC auto-vectorize to NEON fmla.4s / SSE mulps+addps
// even at -O2 without -ffast-math, preserving strict IEEE-754 semantics.
inline void accumulateDotAndNormB8(const float *a, const float *b, qsizetype n, float d[8], float nb[8],
                                   float &tailDot, float &tailNormB) {
    qsizetype i = 0;
    for (; i + 8 <= n; i += 8) {
        for (int k = 0; k < 8; ++k) {
            const float vb = b[i + k];
            d[k] += a[i + k] * vb;
            nb[k] += vb * vb;
        }
    }
    for (; i < n; ++i) {
        const float vb = b[i];
        tailDot += a[i] * vb;
        tailNormB += vb * vb;
    }
}

inline float reduce8(const float v[8], float tail) {
    return (((v[0] + v[1]) + (v[2] + v[3])) + ((v[4] + v[5]) + (v[6] + v[7]))) + tail;
}

inline double finalizeUnitQueryCosine(float dot, float normBSq) {
    if (!std::isfinite(dot) || !std::isfinite(normBSq) || normBSq <= 0.0f)
        return 0.0;
    // Pre-normalized unit vectors skip std::sqrt(); legacy unnormalized BLOBs divide cleanly.
    if (std::abs(normBSq - 1.0f) <= 1e-5f)
        return std::clamp(double(dot), -1.0, 1.0);
    return std::clamp(double(dot) / std::sqrt(double(normBSq)), -1.0, 1.0);
}

struct PreparedQuery {
    QList<float> unitFloat;       // unit-normalized float32 query (for legacy fp32 BLOBs & centroids)
    std::vector<int16_t> q16Data; // pre-quantized symmetric int16 query (for tagged Q8 BLOBs)
    qsizetype dim = 0;
    double q16Scale = 0.0;        // 1 / ||q16Data|| (exact unit scale for int8 x int16 dot product)
    bool valid = false;
};

PreparedQuery prepareQuery(const QList<float> &asked) {
    PreparedQuery out;
    const qsizetype n = asked.size();
    if (n <= 0)
        return out;
    const float *src = asked.constData();
    double maxAbs = 0.0;
    for (qsizetype i = 0; i < n; ++i) {
        const float v = src[i];
        if (!std::isfinite(v))
            return out;
        const double a = std::abs(double(v));
        if (a > maxAbs)
            maxAbs = a;
    }
    if (!std::isfinite(maxAbs) || maxAbs <= 1e-30)
        return out;

    const double invMax = 1.0 / maxAbs;
    double scaledNormSq = 0.0;
    for (qsizetype i = 0; i < n; ++i) {
        const double s = double(src[i]) * invMax;
        scaledNormSq += s * s;
    }
    if (!std::isfinite(scaledNormSq) || scaledNormSq <= 0.0)
        return out;

    const double invNorm = invMax / std::sqrt(scaledNormSq);
    const double invQuant16 = 32767.0 * invMax;
    out.unitFloat.resize(n);
    out.q16Data.resize(size_t(n));
    float *unitDst = out.unitFloat.data();
    int16_t *qDst = out.q16Data.data();
    int64_t sumQ2 = 0;
    for (qsizetype i = 0; i < n; ++i) {
        const double v = double(src[i]);
        unitDst[i] = float(v * invNorm);
        const int64_t qv = std::clamp<int64_t>(std::llrint(v * invQuant16), -32767, 32767);
        qDst[i] = static_cast<int16_t>(qv);
        sumQ2 += qv * qv;
    }
    if (sumQ2 <= 0)
        return out;
    out.dim = n;
    out.q16Scale = 1.0 / std::sqrt(double(sumQ2));
    out.valid = std::isfinite(out.q16Scale) && out.q16Scale > 0.0;
    return out;
}

double scoreRawBlob(const PreparedQuery &q, const char *blobData, qsizetype blobBytes) {
    if (!q.valid || !blobData || blobBytes <= 0)
        return 0.0;

    // Fast path 1: tagged symmetric int8 unit vector (8-byte header + dim int8 values),
    // scored against int16 query (halving quantization noise while remaining SIMD-vectorizable).
    if (blobBytes == kQ8HeaderBytes + q.dim && hasQ8Magic(blobData, blobBytes)) {
        const float rowScale = readLeFloat(blobData + 4);
        if (!std::isfinite(rowScale) || rowScale <= 0.0f)
            return 0.0;
        const auto *rowQ = reinterpret_cast<const int8_t *>(blobData + kQ8HeaderBytes);
        const int64_t dot = dotInt8x16_16(q.q16Data.data(), rowQ, q.dim);
        const double score = double(dot) * (q.q16Scale * double(rowScale));
        return std::isfinite(score) ? std::clamp(score, -1.0, 1.0) : 0.0;
    }

    // Never misinterpret a truncated or dimension-mismatched Q8 BLOB as legacy float32.
    if (hasQ8Magic(blobData, blobBytes))
        return 0.0;

    // Fast path 2 (backward-compatible): legacy raw float32 BLOB (dim * 4 bytes).
    if (blobBytes == q.dim * qsizetype(sizeof(float))) {
        alignas(32) float d[8] = {};
        alignas(32) float nb[8] = {};
        float td = 0.0f;
        float tnb = 0.0f;
        constexpr qsizetype kBlock = 256;
        alignas(32) float buf[kBlock];
        const float *unitAsked = q.unitFloat.constData();
        qsizetype i = 0;
        while (i < q.dim) {
            const qsizetype take = qMin(kBlock, q.dim - i);
            std::memcpy(buf, blobData + i * qsizetype(sizeof(float)), size_t(take) * sizeof(float));
            accumulateDotAndNormB8(unitAsked + i, buf, take, d, nb, td, tnb);
            i += take;
        }
        return finalizeUnitQueryCosine(reduce8(d, td), reduce8(nb, tnb));
    }

    return 0.0;
}

bool openPassageDbReadOnly(const QString &dbPath, const QString &connName, QSqlDatabase *outDb) {
    if (dbPath.isEmpty() || !QFileInfo::exists(dbPath))
        return false;
    auto tryOpen = [&](const QString &name, const QString &opts) {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connName);
        db.setDatabaseName(name);
        db.setConnectOptions(opts);
        Q_ASSERT(db.connectOptions().contains(QLatin1String("QSQLITE_OPEN_READONLY")));
        if (!db.open())
            return false;
        QSqlQuery pragma(db);
        pragma.exec(QStringLiteral("PRAGMA busy_timeout=3000"));
        pragma.exec(QStringLiteral("PRAGMA query_only=ON"));
        QSqlQuery probe(db);
        if (!probe.exec(QStringLiteral("SELECT 1 FROM sqlite_master LIMIT 1"))) {
            db.close();
            return false;
        }
        if (outDb)
            *outDb = db;
        return true;
    };
    const QFileInfo dbInfo(dbPath);
    const QFileInfo dirInfo(dbInfo.absolutePath());
    const QFileInfo walInfo(dbPath + QStringLiteral("-wal"));
    const bool hasWalData = walInfo.exists() && walInfo.size() > 0;
    const auto writeBits = QFileDevice::WriteOwner | QFileDevice::WriteGroup | QFileDevice::WriteOther;
    const bool lockedReadOnly = ((dbInfo.permissions() & writeBits) == 0) ||
                                ((dirInfo.permissions() & writeBits) == 0);
    if (lockedReadOnly && !hasWalData) {
        const QString uri = QUrl::fromLocalFile(dbInfo.absoluteFilePath()).toString(QUrl::FullyEncoded) +
                            QStringLiteral("?mode=ro&immutable=1");
        if (tryOpen(uri, QStringLiteral("QSQLITE_OPEN_READONLY;QSQLITE_OPEN_URI")))
            return true;
        QSqlDatabase::removeDatabase(connName);
    }
    if (tryOpen(dbPath, QStringLiteral("QSQLITE_OPEN_READONLY")))
        return true;
    QSqlDatabase::removeDatabase(connName);

    if (dbInfo.isReadable() && !hasWalData) {
        const QString uri = QUrl::fromLocalFile(dbInfo.absoluteFilePath()).toString(QUrl::FullyEncoded) +
                            QStringLiteral("?mode=ro&immutable=1");
        if (tryOpen(uri, QStringLiteral("QSQLITE_OPEN_READONLY;QSQLITE_OPEN_URI")))
            return true;
        QSqlDatabase::removeDatabase(connName);
    }
    return false;
}

bool parsePassageKey(const QString &key, int *chapterOut, qint64 *startOut, qint64 *endOut) {
    const qsizetype c1 = key.indexOf(QLatin1Char(':'));
    if (c1 <= 0)
        return false;
    const qsizetype c2 = key.indexOf(QLatin1Char(':'), c1 + 1);
    if (c2 <= c1 + 1)
        return false;
    const qsizetype c3 = key.indexOf(QLatin1Char(':'), c2 + 1);
    const QStringView v = key;
    bool ok0 = false, ok1 = false, ok2 = false;
    const int ch = v.sliced(0, c1).toInt(&ok0);
    const qint64 st = v.sliced(c1 + 1, c2 - c1 - 1).toLongLong(&ok1);
    const qint64 en = (c3 < 0 ? v.sliced(c2 + 1) : v.sliced(c2 + 1, c3 - c2 - 1)).toLongLong(&ok2);
    if (!ok0 || !ok1 || !ok2)
        return false;
    *chapterOut = ch;
    *startOut = st;
    *endOut = en;
    return true;
}

void invalidateLibrarySlabCache(const QString &dbPath);

}  // namespace

PassageIndex::PassageIndex(AiServices *ai, const QString &databaseConnection, QObject *parent, bool readOnly)
    : QObject(parent),
      m_ai(ai),
      m_connection(databaseConnection),
      m_readOnly(readOnly),
      m_cache(std::make_shared<VectorCache>()) {
    if (m_readOnly)
        return;
    QSqlDatabase db = QSqlDatabase::database(m_connection);
    if (!db.isOpen())
        return;
    QSqlQuery query(db);
    query.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS passage_vectors (book_id INTEGER NOT NULL, model TEXT NOT NULL, "
                              "passage TEXT NOT NULL, vector BLOB NOT NULL, PRIMARY KEY (book_id, model, passage))"));
    query.exec(QStringLiteral(
        "CREATE INDEX IF NOT EXISTS idx_passage_vectors_model_book ON passage_vectors(model, book_id)"));
    QSqlQuery hasBooks(db);
    if (hasBooks.exec(QStringLiteral("SELECT 1 FROM sqlite_master WHERE type='table' AND name='books'")) &&
        hasBooks.next()) {
        query.exec(QStringLiteral(
            "CREATE TRIGGER IF NOT EXISTS passage_vectors_cleanup_book AFTER DELETE ON books BEGIN "
            "DELETE FROM passage_vectors WHERE book_id = OLD.id; "
            "END"));
        pruneOrphans();
    }
}

int PassageIndex::pruneOrphans() {
    Q_ASSERT(QThread::currentThread() == thread());
    Q_ASSERT(!m_readOnly);
    if (m_readOnly)
        return 0;
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return 0;
    QSqlQuery hasBooks(db);
    if (!hasBooks.exec(QStringLiteral("SELECT 1 FROM sqlite_master WHERE type='table' AND name='books'")) ||
        !hasBooks.next()) {
        return 0;
    }
    QSqlQuery del(db);
    if (!del.exec(QStringLiteral("DELETE FROM passage_vectors WHERE book_id NOT IN (SELECT id FROM books)")))
        return 0;
    const int removed = qMax(0, del.numRowsAffected());
    if (removed > 0) {
        {
            QMutexLocker lock(&m_cache->mutex);
            m_cache->loaded = false;
            m_cache->vectors.clear();
        }
        invalidateLibrarySlabCache(databasePath());
    }
    return removed;
}

QList<PassageIndex::Passage> PassageIndex::split(int chapter, const QString &text, int size) {
    QList<Passage> out;
    size = qMax(64, size);
    Passage current;
    current.chapter = chapter;
    current.start = -1;
    qint64 at = 0;
    const auto flush = [&] {
        if (current.start >= 0 && !current.text.trimmed().isEmpty()) {
            qsizetype lead = 0;
            while (lead < current.text.size() && current.text[lead].isSpace())
                ++lead;
            // current.text ends with the trailing '\n' appended after the last paragraph,
            // while current.end already tracks the true chapter offset right after that paragraph.
            qsizetype rawEnd = current.text.size();
            if (rawEnd > 0 && current.text[rawEnd - 1] == QLatin1Char('\n'))
                --rawEnd;
            qsizetype trimmedEnd = rawEnd;
            while (trimmedEnd > lead && current.text[trimmedEnd - 1].isSpace())
                --trimmedEnd;
            const qsizetype trailSpaces = rawEnd - trimmedEnd;
            current.start += lead;
            current.end = qMax(current.start, current.end - trailSpaces);
            current.text = current.text.mid(lead, trimmedEnd - lead);
            out.append(current);
        }
        current = Passage();
        current.chapter = chapter;
        current.start = -1;
    };
    for (const QString &paragraph : text.split(QLatin1Char('\n'))) {
        const qint64 start = at;
        at += paragraph.size() + 1;
        if (paragraph.trimmed().isEmpty())
            continue;
        // Subdivide oversized single-line paragraphs (e.g. minified EPUBs) at
        // sentence or word boundaries so embedder token limits are respected.
        if (paragraph.size() > size) {
            flush();
            qsizetype pos = 0;
            while (pos < paragraph.size()) {
                while (pos < paragraph.size() && paragraph[pos].isSpace())
                    ++pos;
                if (pos >= paragraph.size())
                    break;
                qsizetype end = qMin<qsizetype>(paragraph.size(), pos + size);
                if (end < paragraph.size() && paragraph[end].isLowSurrogate() && end > pos + 1)
                    --end;
                if (end < paragraph.size()) {
                    const qsizetype floor = pos + size / 2;
                    qsizetype cut = -1;
                    for (qsizetype i = end - 1; i >= floor; --i) {
                        const QChar c = paragraph[i];
                        const bool cjkTerminator = (c == QChar(0x3002) || c == QChar(0xFF1F) || c == QChar(0xFF01));
                        const bool asciiTerminator =
                            (c == QLatin1Char('.') || c == QLatin1Char('?') || c == QLatin1Char('!')) &&
                            (i + 1 < paragraph.size() && paragraph[i + 1].isSpace());
                        if (cjkTerminator || asciiTerminator) {
                            cut = i + 1;
                            break;
                        }
                    }
                    if (cut < 0) {
                        for (qsizetype i = end; i >= floor; --i) {
                            if (i < paragraph.size() && paragraph[i].isSpace()) {
                                cut = i;
                                break;
                            }
                        }
                    }
                    if (cut > pos)
                        end = cut;
                }
                // Never split inside a UTF-16 surrogate pair.
                if (end < paragraph.size() && paragraph[end].isLowSurrogate() && end > pos + 1)
                    --end;
                if (end <= pos)
                    end = qMin<qsizetype>(
                        paragraph.size(),
                        pos + ((paragraph[pos].isHighSurrogate() && pos + 1 < paragraph.size()) ? 2 : 1));
                QString piece = paragraph.mid(pos, end - pos);
                while (!piece.isEmpty() && piece.back().isSpace())
                    piece.chop(1);
                if (!piece.isEmpty())
                    out.append({chapter, start + pos, start + pos + piece.size(), piece});
                pos = end;
            }
            continue;
        }
        if (current.start >= 0 && current.text.size() + paragraph.size() > size)
            flush();
        if (current.start < 0)
            current.start = start;
        current.text += paragraph + QLatin1Char('\n');
        current.end = start + paragraph.size();
        if (current.text.size() >= size)
            flush();
    }
    flush();
    return out;
}

QList<PassageIndex::Hit> PassageIndex::byWords(const QList<Passage> &passages, const QString &query, int count) {
    if (passages.isEmpty() || count <= 0)
        return {};
    const QList<double> scores = bm25Scores(passages, query);
    double maxScore = 0.0;
    for (double s : scores)
        if (std::isfinite(s) && s > maxScore)
            maxScore = s;
    if (maxScore <= 0.0)
        return {};
    struct RankedHit {
        qsizetype index = 0;
        Hit hit;
    };
    QList<RankedHit> ranked;
    for (qsizetype i = 0; i < passages.size(); ++i) {
        if (std::isfinite(scores[i]) && scores[i] > 0.0)
            ranked.append({i, {passages[i], scores[i], 0.0, scores[i] / maxScore, QStringLiteral("lexical")}});
    }
    std::sort(ranked.begin(), ranked.end(), [](const RankedHit &a, const RankedHit &b) {
        if (a.hit.score != b.hit.score)
            return a.hit.score > b.hit.score;
        return a.index < b.index;
    });
    const qsizetype take = qMin<qsizetype>(count, ranked.size());
    QList<Hit> hits;
    hits.reserve(take);
    for (qsizetype i = 0; i < take; ++i)
        hits.append(std::move(ranked[i].hit));
    return hits;
}

QList<PassageIndex::Hit> PassageIndex::fuseHybrid(const QList<Passage> &passages, const QList<double> &cosines,
                                                  const QString &query, int count, double minCosine) {
    if (passages.isEmpty() || count <= 0 || cosines.size() != passages.size())
        return {};
    if (!std::isfinite(minCosine))
        minCosine = minSemanticScore;

    // 1. Rank semantic candidates passing the cosine similarity cutoff (strict total order, NaN-safe).
    QList<qsizetype> semOrder;
    semOrder.reserve(passages.size());
    for (qsizetype i = 0; i < passages.size(); ++i)
        if (std::isfinite(cosines[i]) && cosines[i] >= minCosine)
            semOrder.append(i);
    std::sort(semOrder.begin(), semOrder.end(), [&cosines](qsizetype a, qsizetype b) {
        if (cosines[a] != cosines[b])
            return cosines[a] > cosines[b];
        return a < b;
    });
    QHash<qsizetype, int> semRank;
    semRank.reserve(semOrder.size());
    for (int r = 0; r < semOrder.size(); ++r)
        semRank.insert(semOrder[r], r + 1);

    // 2. Rank lexical BM25 candidates passing the minimum relevance floor.
    const QList<double> bm25 = bm25Scores(passages, query);
    double maxBm25 = 0.0;
    for (qsizetype i = 0; i < passages.size(); ++i) {
        if (std::isfinite(bm25[i]) && bm25[i] > maxBm25)
            maxBm25 = bm25[i];
    }
    constexpr double kMinBm25Absolute = 0.15;
    constexpr double kMinBm25Relative = 0.15;
    const double bm25Floor = qMax(kMinBm25Absolute, maxBm25 * kMinBm25Relative);
    QList<qsizetype> lexOrder;
    if (maxBm25 > 0.0) {
        for (qsizetype i = 0; i < passages.size(); ++i) {
            if (std::isfinite(bm25[i]) && bm25[i] >= bm25Floor)
                lexOrder.append(i);
        }
    }
    std::sort(lexOrder.begin(), lexOrder.end(), [&bm25](qsizetype a, qsizetype b) {
        if (bm25[a] != bm25[b])
            return bm25[a] > bm25[b];
        return a < b;
    });
    QHash<qsizetype, int> lexRank;
    lexRank.reserve(lexOrder.size());
    for (int r = 0; r < lexOrder.size(); ++r)
        lexRank.insert(lexOrder[r], r + 1);

    // 3. Reciprocal Rank Fusion (semantic weight 1.0, lexical weight 0.7, k = 60).
    constexpr double k = 60.0;
    constexpr double wSem = 1.0;
    constexpr double wLex = 0.7;
    struct Candidate {
        qsizetype index = 0;
        double rrf = 0.0;
        double relevance = 0.0;
        double semantic = 0.0;
        double lexical = 0.0;
        QString kind;
    };
    QSet<qsizetype> unionIdx;
    for (qsizetype idx : semOrder)
        unionIdx.insert(idx);
    for (qsizetype idx : lexOrder)
        unionIdx.insert(idx);

    QList<Candidate> candidates;
    candidates.reserve(unionIdx.size());
    for (qsizetype idx : unionIdx) {
        const int rSem = semRank.value(idx, 0);
        const int rLex = lexRank.value(idx, 0);
        const bool hasSem = rSem > 0;
        const bool hasLex = rLex > 0;
        double rrf = 0.0;
        if (hasSem)
            rrf += wSem / (k + double(rSem));
        if (hasLex)
            rrf += wLex / (k + double(rLex));
        const double rawSem = std::isfinite(cosines[idx]) ? cosines[idx] : 0.0;
        const double rawLex = (maxBm25 > 0.0 && std::isfinite(bm25[idx])) ? (bm25[idx] / maxBm25) : 0.0;
        const double sem = qBound(0.0, rawSem, 1.0);
        const double lex = qBound(0.0, rawLex, 1.0);
        double rel = 0.0;
        QString kind;
        if (hasSem && hasLex) {
            kind = QStringLiteral("hybrid");
            rel = qBound(0.0, 0.65 * sem + 0.35 * lex + 0.08, 0.99);
        } else if (hasSem) {
            kind = QStringLiteral("semantic");
            rel = sem;
        } else {
            kind = QStringLiteral("lexical");
            rel = qBound(0.0, 0.25 + 0.45 * lex, 0.70);
        }
        if (!std::isfinite(rrf))
            rrf = 0.0;
        if (!std::isfinite(rel))
            rel = 0.0;
        candidates.append({idx, rrf, rel, sem, lex, kind});
    }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate &a, const Candidate &b) {
        if (a.rrf != b.rrf)
            return a.rrf > b.rrf;
        if (a.semantic != b.semantic)
            return a.semantic > b.semantic;
        if (a.relevance != b.relevance)
            return a.relevance > b.relevance;
        return a.index < b.index;
    });
    const qsizetype take = qMin<qsizetype>(count, candidates.size());
    QList<Hit> out;
    out.reserve(take);
    for (qsizetype i = 0; i < take; ++i) {
        const Candidate &c = candidates[i];
        out.append({passages[c.index], c.relevance, c.semantic, c.lexical, c.kind});
    }
    return out;
}

QList<float> PassageIndex::normalize(const QList<float> &vector) {
    const qsizetype n = vector.size();
    if (n <= 0)
        return vector;
    const float *src = vector.constData();
    alignas(32) float acc[8] = {};
    qsizetype i = 0;
    for (; i + 8 <= n; i += 8) {
        for (int k = 0; k < 8; ++k) {
            const float v = src[i + k];
            acc[k] += v * v;
        }
    }
    float tail = 0.0f;
    for (; i < n; ++i)
        tail += src[i] * src[i];
    const float normSq = reduce8(acc, tail);
    if (!std::isfinite(normSq) || normSq <= 0.0f)
        return vector;
    if (std::abs(normSq - 1.0f) <= 1e-6f)
        return vector;
    const float invNorm = float(1.0 / std::sqrt(double(normSq)));
    QList<float> out(n);
    float *dst = out.data();
    for (qsizetype j = 0; j < n; ++j)
        dst[j] = src[j] * invNorm;
    return out;
}

QByteArray PassageIndex::quantize(const QList<float> &vector) {
    const qsizetype n = vector.size();
    if (n <= 0)
        return {};
    const float *src = vector.constData();
    double maxAbs = 0.0;
    bool allFinite = true;
    for (qsizetype i = 0; i < n; ++i) {
        const float v = src[i];
        if (!std::isfinite(v)) {
            allFinite = false;
            break;
        }
        const double a = std::abs(double(v));
        if (a > maxAbs)
            maxAbs = a;
    }

    QByteArray blob(kQ8HeaderBytes + n, Qt::Uninitialized);
    char *raw = blob.data();
    std::memcpy(raw, kQ8Magic, sizeof(kQ8Magic));
    if (!allFinite || !std::isfinite(maxAbs) || maxAbs <= 1e-30) {
        writeLeFloat(raw + 4, 0.0f);
        std::memset(raw + kQ8HeaderBytes, 0, size_t(n));
        return blob;
    }

    const double invQuant = 127.0 / maxAbs;
    auto *qDst = reinterpret_cast<qint8 *>(raw + kQ8HeaderBytes);
    int64_t sumQ2 = 0;
    for (qsizetype i = 0; i < n; ++i) {
        const int qv = std::clamp(int(std::lrint(double(src[i]) * invQuant)), -127, 127);
        qDst[i] = static_cast<qint8>(qv);
        sumQ2 += int64_t(qv) * int64_t(qv);
    }
    const float scale = (sumQ2 > 0) ? float(1.0 / std::sqrt(double(sumQ2))) : 0.0f;
    writeLeFloat(raw + 4, scale);
    return blob;
}

QList<float> PassageIndex::dequantize(const QByteArray &blob) {
    if (blob.isEmpty())
        return {};
    if (hasQ8Magic(blob.constData(), blob.size())) {
        if (blob.size() <= kQ8HeaderBytes)
            return {};
        const float scale = readLeFloat(blob.constData() + 4);
        if (!std::isfinite(scale) || scale < 0.0f)
            return {};
        const qsizetype dims = blob.size() - kQ8HeaderBytes;
        QList<float> out(dims);
        if (scale == 0.0f) {
            out.fill(0.0f);
            return out;
        }
        const auto *qSrc = reinterpret_cast<const qint8 *>(blob.constData() + kQ8HeaderBytes);
        float *dst = out.data();
        for (qsizetype i = 0; i < dims; ++i)
            dst[i] = float(qSrc[i]) * scale;
        return out;
    }
    if ((blob.size() % qsizetype(sizeof(float))) != 0)
        return {};
    QList<float> vector(blob.size() / qsizetype(sizeof(float)));
    std::memcpy(vector.data(), blob.constData(), size_t(vector.size()) * sizeof(float));
    return vector;
}

bool PassageIndex::isQuantizedBlob(const QByteArray &blob) {
    if (blob.size() <= kQ8HeaderBytes || !hasQ8Magic(blob.constData(), blob.size()))
        return false;
    const float scale = readLeFloat(blob.constData() + 4);
    return std::isfinite(scale) && scale >= 0.0f;
}

double PassageIndex::cosine(const QList<float> &a, const QList<float> &b) {
    const qsizetype n = a.size();
    if (n != b.size() || n == 0)
        return 0;
    const float *pa = a.constData();
    const float *pb = b.constData();
    alignas(32) float d[8] = {};
    alignas(32) float na[8] = {};
    alignas(32) float nb[8] = {};
    qsizetype i = 0;
    for (; i + 8 <= n; i += 8) {
        for (int k = 0; k < 8; ++k) {
            const float va = pa[i + k];
            const float vb = pb[i + k];
            d[k] += va * vb;
            na[k] += va * va;
            nb[k] += vb * vb;
        }
    }
    float td = 0.0f, tna = 0.0f, tnb = 0.0f;
    for (; i < n; ++i) {
        const float va = pa[i];
        const float vb = pb[i];
        td += va * vb;
        tna += va * va;
        tnb += vb * vb;
    }
    const float dot = reduce8(d, td);
    const float normASq = reduce8(na, tna);
    const float normBSq = reduce8(nb, tnb);
    if (!std::isfinite(dot) || !std::isfinite(normASq) || !std::isfinite(normBSq) ||
        normASq <= 0.0f || normBSq <= 0.0f)
        return 0.0;
    if (std::abs(normASq - 1.0f) <= 1e-5f && std::abs(normBSq - 1.0f) <= 1e-5f)
        return std::clamp(double(dot), -1.0, 1.0);
    return std::clamp(double(dot) / std::sqrt(double(normASq) * double(normBSq)), -1.0, 1.0);
}

QString PassageIndex::model() const {
    Ai::Provider *provider = m_ai->embedderProvider();
    Ai::Embedder *embedder = m_ai->embedder();
    return provider && embedder ? provider->id() + QLatin1Char('/') + embedder->embeddingModelName() : QString();
}

QString PassageIndex::databasePath() const {
    return QSqlDatabase::database(m_connection, false).databaseName();
}

qint64 PassageIndex::currentDataVersion() const {
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return -1;
    QSqlQuery q(db);
    if (q.exec(QStringLiteral("PRAGMA data_version")) && q.next())
        return q.value(0).toLongLong();
    return -1;
}

QString PassageIndex::keyOf(const Passage &passage) {
    const QByteArray digest = QCryptographicHash::hash(passage.text.toUtf8(), QCryptographicHash::Sha1).toHex().left(8);
    return QStringLiteral("%1:%2:%3:%4")
        .arg(passage.chapter)
        .arg(passage.start)
        .arg(passage.end)
        .arg(QString::fromLatin1(digest));
}

QHash<QString, QByteArray> PassageIndex::load(int bookId, const QString &modelName) const {
    QHash<QString, QByteArray> out;
    const QString name = modelName.isEmpty() ? model() : modelName;
    if (name.isEmpty())
        return out;
    QSqlQuery query(QSqlDatabase::database(m_connection));
    query.prepare(QStringLiteral("SELECT passage, vector FROM passage_vectors WHERE book_id = ? AND model = ?"));
    query.addBindValue(bookId);
    query.addBindValue(name);
    query.exec();
    while (query.next())
        out.insert(query.value(0).toString(), query.value(1).toByteArray());
    return out;
}

QHash<QString, QByteArray> PassageIndex::loadFromFile(const QString &dbPath, int bookId, const QString &modelName) {
    QHash<QString, QByteArray> out;
    if (dbPath.isEmpty() || modelName.isEmpty())
        return out;
    const QString connName = QStringLiteral("pi-read-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
    {
        QSqlDatabase db;
        if (openPassageDbReadOnly(dbPath, connName, &db)) {
            QSqlQuery query(db);
            query.prepare(QStringLiteral("SELECT passage, vector FROM passage_vectors WHERE book_id = ? AND model = ?"));
            query.addBindValue(bookId);
            query.addBindValue(modelName);
            if (query.exec()) {
                while (query.next())
                    out.insert(query.value(0).toString(), query.value(1).toByteArray());
            }
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(connName);
    return out;
}

void PassageIndex::loadVectorsAsync(int bookId, const QString &modelName, int expectedCount,
                                    std::function<bool()> stillValid,
                                    std::function<void(const QHash<QString, QByteArray> &)> then) {
    if (modelName.isEmpty()) {
        then({});
        return;
    }
    const qint64 dataVer = currentDataVersion();
    {
        QMutexLocker lock(&m_cache->mutex);
        if (m_cache->loaded && m_cache->bookId == bookId && m_cache->model == modelName &&
            m_cache->vectors.size() == expectedCount &&
            (dataVer < 0 || m_cache->dataVersion == dataVer)) {
            const QHash<QString, QByteArray> cached = m_cache->vectors;
            lock.unlock();
            then(cached);
            return;
        }
    }
    const QString dbPath = databasePath();
    if (dbPath.isEmpty() || dbPath == QLatin1String(":memory:")) {
        const QHash<QString, QByteArray> loaded = load(bookId, modelName);
        {
            QMutexLocker lock(&m_cache->mutex);
            m_cache->bookId = bookId;
            m_cache->model = modelName;
            m_cache->dataVersion = dataVer;
            m_cache->vectors = loaded;
            m_cache->loaded = true;
        }
        then(loaded);
        return;
    }
    QPointer<PassageIndex> self(this);
    auto cache = m_cache;
    (void)QtConcurrent::run([self, cache, dbPath, bookId, modelName, stillValid = std::move(stillValid),
                             then = std::move(then)]() mutable {
        const QHash<QString, QByteArray> loaded = loadFromFile(dbPath, bookId, modelName);
        if (QCoreApplication *app = QCoreApplication::instance()) {
            QMetaObject::invokeMethod(
                app,
                [self, cache, bookId, modelName, loaded, stillValid = std::move(stillValid), then = std::move(then)] {
                    if (!self || (stillValid && !stillValid()))
                        return;
                    const qint64 nowVer = self->currentDataVersion();
                    {
                        QMutexLocker lock(&cache->mutex);
                        cache->bookId = bookId;
                        cache->model = modelName;
                        cache->dataVersion = nowVer;
                        cache->vectors = loaded;
                        cache->loaded = true;
                    }
                    then(loaded);
                },
                Qt::QueuedConnection);
        }
    });
}

int PassageIndex::indexed(int bookId) const {
    Q_ASSERT(QThread::currentThread() == thread());
    const QString name = model();
    if (name.isEmpty())
        return 0;
    QSqlQuery query(QSqlDatabase::database(m_connection));
    query.prepare(QStringLiteral("SELECT COUNT(*) FROM passage_vectors WHERE book_id = ? AND model = ?"));
    query.addBindValue(bookId);
    query.addBindValue(name);
    query.exec();
    return query.next() ? query.value(0).toInt() : 0;
}

bool PassageIndex::hasAllPassages(int bookId, const QList<Passage> &passages) const {
    Q_ASSERT(QThread::currentThread() == thread());
    if (passages.isEmpty())
        return true;
    const QString name = model();
    if (name.isEmpty())
        return false;
    QSet<QString> stored;
    QSqlQuery query(QSqlDatabase::database(m_connection));
    query.prepare(QStringLiteral("SELECT passage FROM passage_vectors WHERE book_id = ? AND model = ?"));
    query.addBindValue(bookId);
    query.addBindValue(name);
    if (!query.exec())
        return false;
    while (query.next())
        stored.insert(query.value(0).toString());
    if (stored.size() < passages.size()) {
        // Note: passages could contain identical keys if deduplicated, so still verify exact membership.
        for (const Passage &p : passages)
            if (!stored.contains(keyOf(p)))
                return false;
        return true;
    }
    for (const Passage &p : passages)
        if (!stored.contains(keyOf(p)))
            return false;
    return true;
}

int PassageIndex::pruneStaleKeys(int bookId, const QString &modelName, const QHash<QString, QByteArray> &have,
                                 const QSet<QString> &wantedKeys, bool pruneOtherChapters,
                                 const QSet<int> &coveredChapters) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (m_readOnly || have.isEmpty())
        return 0;
    QStringList stale;
    for (auto it = have.cbegin(); it != have.cend(); ++it) {
        if (wantedKeys.contains(it.key()))
            continue;
        if (!pruneOtherChapters) {
            int ch = 0;
            qint64 st = 0, en = 0;
            if (parsePassageKey(it.key(), &ch, &st, &en) && !coveredChapters.contains(ch))
                continue;
        }
        stale.append(it.key());
    }
    if (stale.isEmpty())
        return 0;
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return 0;
    const bool inTx = db.transaction();
    QSqlQuery del(db);
    del.prepare(QStringLiteral("DELETE FROM passage_vectors WHERE book_id = ? AND model = ? AND passage = ?"));
    int removed = 0;
    bool ok = true;
    for (const QString &key : std::as_const(stale)) {
        del.bindValue(0, bookId);
        del.bindValue(1, modelName);
        del.bindValue(2, key);
        if (!del.exec()) {
            ok = false;
            break;
        }
        removed += qMax(0, del.numRowsAffected());
    }
    if (inTx)
        ok = ok ? db.commit() : (db.rollback(), false);
    if (!ok)
        return 0;
    if (removed > 0) {
        const qint64 nowVer = currentDataVersion();
        {
            QMutexLocker lock(&m_cache->mutex);
            if (m_cache->loaded && m_cache->bookId == bookId && m_cache->model == modelName) {
                for (const QString &key : std::as_const(stale))
                    m_cache->vectors.remove(key);
                m_cache->dataVersion = nowVer;
            }
        }
        invalidateLibrarySlabCache(databasePath());
    }
    return removed;
}

bool PassageIndex::store(int bookId, const QString &modelName, const Passage &passage, const QList<float> &vector) {
    Q_ASSERT(QThread::currentThread() == thread());
    Q_ASSERT(!m_readOnly);
    if (m_readOnly)
        return false;
    const QByteArray packed = packForStorage(vector);
    const QString key = keyOf(passage);
    QSqlQuery query(QSqlDatabase::database(m_connection));
    query.prepare(QStringLiteral("INSERT OR REPLACE INTO passage_vectors (book_id, model, passage, vector) VALUES (?, ?, ?, ?)"));
    query.addBindValue(bookId);
    query.addBindValue(modelName);
    query.addBindValue(key);
    query.addBindValue(packed);
    if (!query.exec())
        return false;
    {
        QMutexLocker lock(&m_cache->mutex);
        if (m_cache->loaded && m_cache->bookId == bookId && m_cache->model == modelName) {
            m_cache->vectors.insert(key, packed);
            m_cache->dataVersion = currentDataVersion();
        }
    }
    invalidateLibrarySlabCache(databasePath());
    return true;
}

void PassageIndex::build(int bookId, const QList<Passage> &passages, std::function<void(double)> progress,
                         std::function<void(const QString &)> done, bool pruneOtherChapters) {
    Q_ASSERT(QThread::currentThread() == thread());
    Q_ASSERT(!m_readOnly);
    if (m_readOnly) {
        if (done)
            done(tr("The index is open read-only."));
        return;
    }
    cancel();
    Ai::Provider *provider = m_ai->embedderProvider();
    Ai::Embedder *embedder = m_ai->embedder();
    if (!provider || !embedder) {
        if (done)
            done(tr("There's no embedding model: add a Gemini key or choose one in Intelligence."));
        return;
    }
    m_buildModel = provider->id() + QLatin1Char('/') + embedder->embeddingModelName();
    m_progress = std::move(progress);
    m_done = std::move(done);
    const int generation = m_generation;
    const int existingCount = indexed(bookId);
    const QString buildModel = m_buildModel;
    loadVectorsAsync(
        bookId, buildModel, existingCount, [this, generation] { return generation == m_generation; },
        [this, bookId, passages, generation, buildModel, pruneOtherChapters](const QHash<QString, QByteArray> &have) {
            if (generation != m_generation)
                return;
            Ai::Provider *activeProvider = m_ai->embedderProvider();
            Ai::Embedder *activeEmbedder = m_ai->embedder();
            const QString activeModel =
                activeProvider && activeEmbedder
                    ? activeProvider->id() + QLatin1Char('/') + activeEmbedder->embeddingModelName()
                    : QString();
            if (!activeProvider || !activeEmbedder || activeModel != buildModel) {
                auto cb = std::exchange(m_done, nullptr);
                if (cb)
                    cb(activeModel.isEmpty() ? tr("The embedding model is no longer available.")
                                             : tr("The embedding model changed while reading the book. Try again."));
                return;
            }
            QSet<QString> wantedKeys;
            wantedKeys.reserve(passages.size());
            QSet<int> coveredChapters;
            m_todo.clear();
            qint64 todoChars = 0;
            for (const Passage &passage : passages) {
                const QString k = keyOf(passage);
                wantedKeys.insert(k);
                coveredChapters.insert(passage.chapter);
                if (!have.contains(k)) {
                    m_todo.append(passage);
                    todoChars += passage.text.size();
                }
            }
            pruneStaleKeys(bookId, buildModel, have, wantedKeys, pruneOtherChapters, coveredChapters);
            if (!m_todo.isEmpty() && activeProvider->id() != QLatin1String("local")) {
                Ai::Usage est;
                est.inputTokens = qMax<qint64>(1, todoChars / 4);
                const double cost = AiUsageLedger::costForProvider(
                    activeProvider->id(), activeEmbedder->embeddingModelName(), est, QDate::currentDate(), false);
                if (!m_ai->fitsBudget(cost)) {
                    m_todo.clear();
                    auto cb = std::exchange(m_done, nullptr);
                    if (cb)
                        cb(m_ai->describe(int(Ai::Error::Budget)));
                    return;
                }
            }
            m_total = int(m_todo.size());
            embedNext(bookId);
        });
}

void PassageIndex::embedNext(int bookId) {
    Q_ASSERT(QThread::currentThread() == thread());
    Q_ASSERT(!m_readOnly);
    if (m_readOnly)
        return;
    if (m_todo.isEmpty()) {
        auto done = std::exchange(m_done, nullptr);
        if (done)
            done(QString());
        return;
    }
    Ai::Provider *provider = m_ai->embedderProvider();
    Ai::Embedder *embedder = m_ai->embedder();
    if (!provider || !embedder || m_buildModel.isEmpty()) {
        m_todo.clear();
        auto done = std::exchange(m_done, nullptr);
        if (done)
            done(tr("The embedding model is no longer available."));
        return;
    }
    const QString activeModel = provider->id() + QLatin1Char('/') + embedder->embeddingModelName();
    if (activeModel != m_buildModel) {
        m_todo.clear();
        auto done = std::exchange(m_done, nullptr);
        if (done)
            done(tr("The embedding model changed while reading the book. Try again."));
        return;
    }
    const QList<Passage> batch = m_todo.mid(0, 32);
    double batchCost = 0.0;
    if (provider->id() != QLatin1String("local")) {
        qint64 batchChars = 0;
        for (const Passage &passage : batch)
            batchChars += passage.text.size();
        Ai::Usage est;
        est.inputTokens = qMax<qint64>(1, batchChars / 4);
        batchCost = AiUsageLedger::costForProvider(provider->id(), embedder->embeddingModelName(), est,
                                                   QDate::currentDate(), false);
        if (!m_ai->fitsBudget(batchCost)) {
            m_todo.clear();
            auto done = std::exchange(m_done, nullptr);
            if (done)
                done(m_ai->describe(int(Ai::Error::Budget)));
            return;
        }
    }
    if (m_progress && m_total > 0)
        m_progress(1.0 - double(m_todo.size()) / m_total);
    QStringList texts;
    texts.reserve(batch.size());
    for (const Passage &passage : batch)
        texts.append(passage.text);
    Ai::Reply *reply = embedder->embed(texts, false);
    m_ai->track(reply, false, batchCost);
    m_reply = reply;
    const int generation = m_generation;
    const QString modelName = m_buildModel;
    QPointer<Ai::Provider> providerGuard(provider);
    connect(reply, &Ai::Reply::finished, this, [this, reply, batch, bookId, generation, modelName, providerGuard] {
        reply->deleteLater();
        if (generation != m_generation)
            return;
        if (reply->error() || reply->vectors().size() != batch.size()) {
            auto done = std::exchange(m_done, nullptr);
            if (done)
                done(reply->error() ? m_ai->describeFor(providerGuard, int(reply->error().kind), reply->error().message)
                                    : tr("The embedding model answered for the wrong number of passages."));
            return;
        }
        QSqlDatabase db = QSqlDatabase::database(m_connection);
        const bool inTx = db.transaction();
        bool ok = true;
        for (int i = 0; i < batch.size() && ok; ++i)
            ok = store(bookId, modelName, batch[i], reply->vectors()[i]);
        if (inTx)
            ok = ok ? db.commit() : (db.rollback(), false);
        if (!ok) {
            {
                QMutexLocker lock(&m_cache->mutex);
                if (m_cache->bookId == bookId && m_cache->model == modelName)
                    m_cache->loaded = false;
            }
            auto done = std::exchange(m_done, nullptr);
            if (done)
                done(tr("Couldn't save the book's index."));
            return;
        }
        m_todo.remove(0, batch.size());
        embedNext(bookId);
    });
}

void PassageIndex::cancel() {
    Q_ASSERT(QThread::currentThread() == thread());
    ++m_generation;
    ++m_searchGeneration;
    ++m_libraryGeneration;
    if (m_reply)
        m_reply->abort();
    if (m_searchReply)
        m_searchReply->abort();
    if (m_libraryReply)
        m_libraryReply->abort();
    m_todo.clear();
    m_buildModel.clear();
    m_done = nullptr;
    m_progress = nullptr;
}

void PassageIndex::search(int bookId, const QList<Passage> &passages, const QString &query, int count,
                          std::function<void(const QList<Hit> &, bool)> done) {
    Q_ASSERT(QThread::currentThread() == thread());
    ++m_searchGeneration;
    if (m_searchReply)
        m_searchReply->abort();
    const int searchGen = m_searchGeneration;
    auto runWordFallback = [this, passages, query, count, done, searchGen] {
        QPointer<PassageIndex> self(this);
        (void)QtConcurrent::run([self, passages, query, count, done, searchGen] {
            const QList<Hit> hits = byWords(passages, query, count);
            if (QCoreApplication *app = QCoreApplication::instance()) {
                QMetaObject::invokeMethod(
                    app,
                    [self, hits, done, searchGen] {
                        if (!self || searchGen != self->m_searchGeneration)
                            return;
                        done(hits, false);
                    },
                    Qt::QueuedConnection);
            }
        });
    };

    Ai::Provider *provider = m_ai->embedderProvider();
    Ai::Embedder *embedder = m_ai->embedder();
    const QString modelName =
        provider && embedder ? provider->id() + QLatin1Char('/') + embedder->embeddingModelName() : QString();
    if (!provider || !embedder || passages.isEmpty()) {
        runWordFallback();
        return;
    }
    double queryCost = 0.0;
    if (provider->id() != QLatin1String("local")) {
        Ai::Usage est;
        est.inputTokens = qMax<qint64>(1, query.size() / 4);
        queryCost = AiUsageLedger::costForProvider(provider->id(), embedder->embeddingModelName(), est,
                                                   QDate::currentDate(), false);
        if (!m_ai->fitsBudget(queryCost)) {
            runWordFallback();
            return;
        }
    }
    const int existingCount = indexed(bookId);
    if (existingCount <= 0) {
        runWordFallback();
        return;
    }
    loadVectorsAsync(
        bookId, modelName, existingCount, [this, searchGen] { return searchGen == m_searchGeneration; },
        [this, passages, query, count, done, searchGen, modelName, runWordFallback](const QHash<QString, QByteArray> &vectors) {
            if (searchGen != m_searchGeneration)
                return;
            Ai::Provider *activeProvider = m_ai->embedderProvider();
            Ai::Embedder *activeEmbedder = m_ai->embedder();
            const QString activeModel =
                activeProvider && activeEmbedder
                    ? activeProvider->id() + QLatin1Char('/') + activeEmbedder->embeddingModelName()
                    : QString();
            if (!activeProvider || !activeEmbedder || activeModel != modelName || passages.isEmpty() || vectors.isEmpty()) {
                runWordFallback();
                return;
            }
            // Compute SHA-1 key once per passage and use any available vectors
            // (partial vector coverage still participates in hybrid search instead
            // of discarding all vectors if a single passage is missing).
            QList<QByteArray> matchedVectors;
            matchedVectors.reserve(passages.size());
            int matchedCount = 0;
            for (const Passage &passage : passages) {
                const auto it = vectors.constFind(keyOf(passage));
                if (it != vectors.cend() && !it->isEmpty()) {
                    matchedVectors.append(*it);
                    ++matchedCount;
                } else {
                    matchedVectors.append(QByteArray{});
                }
            }
            if (matchedCount == 0) {
                runWordFallback();
                return;
            }
            double activeQueryCost = 0.0;
            if (activeProvider->id() != QLatin1String("local")) {
                Ai::Usage est;
                est.inputTokens = qMax<qint64>(1, query.size() / 4);
                activeQueryCost = AiUsageLedger::costForProvider(activeProvider->id(),
                                                                 activeEmbedder->embeddingModelName(), est,
                                                                 QDate::currentDate(), false);
                if (!m_ai->fitsBudget(activeQueryCost)) {
                    runWordFallback();
                    return;
                }
            }
            Ai::Reply *reply = activeEmbedder->embed({query}, true);
            m_ai->track(reply, false, activeQueryCost);
            m_searchReply = reply;
            connect(reply, &Ai::Reply::finished, this,
                    [this, reply, passages, matchedVectors = std::move(matchedVectors), query, count, done, searchGen,
                     runWordFallback] {
                        reply->deleteLater();
                        if (searchGen != m_searchGeneration)
                            return;
                        if (reply->error() || reply->vectors().isEmpty()) {
                            runWordFallback();
                            return;
                        }
                        const QList<float> asked = reply->vectors().first();
                        QPointer<PassageIndex> self(this);
                        (void)QtConcurrent::run([self, passages, matchedVectors, asked, query, count, done, searchGen] {
                            const PreparedQuery pq = prepareQuery(asked);
                            QList<double> cosines;
                            cosines.reserve(passages.size());
                            for (const QByteArray &blob : matchedVectors) {
                                if (!pq.valid || blob.isEmpty()) {
                                    cosines.append(0.0);
                                    continue;
                                }
                                cosines.append(scoreRawBlob(pq, blob.constData(), blob.size()));
                            }
                            const QList<Hit> hits = fuseHybrid(passages, cosines, query, count);
                            if (QCoreApplication *app = QCoreApplication::instance()) {
                                QMetaObject::invokeMethod(
                                    app,
                                    [self, hits, done, searchGen] {
                                        if (!self || searchGen != self->m_searchGeneration)
                                            return;
                                        done(hits, true);
                                    },
                                    Qt::QueuedConnection);
                            }
                        });
                    });
        });
}

// --- Across the library ---------------------------------------------------------

namespace {

QString normalizeSlabDbPath(const QString &rawName) {
    if (rawName.isEmpty() || rawName == QLatin1String(":memory:"))
        return {};
    QString path = rawName;
    if (path.startsWith(QLatin1String("file:"), Qt::CaseInsensitive)) {
        const QUrl url(path);
        if (url.isLocalFile())
            path = url.toLocalFile();
    }
    const QFileInfo fi(path);
    const QString canon = fi.canonicalFilePath();
    return canon.isEmpty() ? fi.absoluteFilePath() : canon;
}

struct SlabSignature {
    QString normPath;
    QString model;
    QString connName;
    qint64 dbMtime = 0;
    qint64 dbSize = 0;
    quint32 changeCounter = 0;
    qint64 walMtime = -1;
    qint64 walSize = -1;
    qint64 dataVersion = -1;
    qint64 rowCount = 0;
    qint64 maxRowId = 0;
    bool valid = false;
};

SlabSignature readSlabSignature(QSqlDatabase &db, const QString &model) {
    SlabSignature sig;
    sig.normPath = normalizeSlabDbPath(db.databaseName());
    sig.model = model;
    sig.connName = db.connectionName();
    if (sig.normPath.isEmpty())
        return sig;

    const QFileInfo dbInfo(sig.normPath);
    sig.dbMtime = dbInfo.lastModified().toMSecsSinceEpoch();
    sig.dbSize = dbInfo.size();
    {
        // SQLite increments the 4-byte big-endian file change counter at offset 24
        // on every rollback-journal commit, catching same-ms in-place UPDATEs.
        QFile f(sig.normPath);
        if (f.open(QIODevice::ReadOnly) && f.seek(24)) {
            char hdr[4] = {};
            if (f.read(hdr, 4) == 4)
                sig.changeCounter = qFromBigEndian<quint32>(hdr);
        }
    }
    const QFileInfo walInfo(sig.normPath + QStringLiteral("-wal"));
    if (walInfo.exists()) {
        sig.walMtime = walInfo.lastModified().toMSecsSinceEpoch();
        sig.walSize = walInfo.size();
    }

    QSqlQuery dv(db);
    if (dv.exec(QStringLiteral("PRAGMA data_version")) && dv.next())
        sig.dataVersion = dv.value(0).toLongLong();

    QSqlQuery stats(db);
    stats.prepare(QStringLiteral("SELECT COUNT(*), COALESCE(MAX(rowid), 0) FROM passage_vectors WHERE model = ?"));
    stats.addBindValue(model);
    if (!stats.exec() || !stats.next())
        return sig;
    sig.rowCount = stats.value(0).toLongLong();
    sig.maxRowId = stats.value(1).toLongLong();
    sig.valid = true;
    return sig;
}

struct SlabMeta {
    int bookId = 0;
    int chapter = 0;
    qint64 start = 0;
    qint64 end = 0;
    float scale = 0.0f;
};

struct LegacyBlobEntry {
    int bookId = 0;
    int chapter = 0;
    qint64 start = 0;
    qint64 end = 0;
    QByteArray blob;
};

struct IvfIndex {
    int numClusters = 0;
    int dim = 0;
    std::vector<float> centroids;     // numClusters * dim, unit-normalized float32
    std::vector<uint32_t> offsets;    // numClusters + 1 (CSR cluster boundaries into q8Data/meta)
};

struct LibrarySlab {
    SlabSignature sig;
    int dim = 0;
    // Contiguous Q8 storage: when `ivf` is present, rows are reordered in cluster order
    // (offsets[c] .. offsets[c+1]) for sequential cache-friendly cluster scans.
    std::vector<int8_t> q8Data;
    std::vector<SlabMeta> meta;
    // Per-book row indices into `q8Data`/`meta` for fast exact shelf-scoped scans.
    QHash<int, std::vector<uint32_t>> bookToRows;
    // Legacy raw fp32 or mismatched-dim valid rows scored via fallback kernel.
    std::vector<LegacyBlobEntry> legacy;
    std::unique_ptr<IvfIndex> ivf;
    size_t approxBytes = 0;
};

QMutex &slabCacheMutex() {
    static QMutex mutex;
    return mutex;
}

QList<std::shared_ptr<const LibrarySlab>> &slabCacheEntries() {
    static QList<std::shared_ptr<const LibrarySlab>> entries;
    return entries;
}

void invalidateLibrarySlabCache(const QString &dbPath) {
    QMutexLocker lock(&slabCacheMutex());
    auto &entries = slabCacheEntries();
    if (dbPath.isEmpty()) {
        entries.clear();
        return;
    }
    const QString norm = normalizeSlabDbPath(dbPath);
    if (norm.isEmpty())
        return;
    entries.erase(std::remove_if(entries.begin(), entries.end(),
                                 [&norm](const std::shared_ptr<const LibrarySlab> &s) { return s->sig.normPath == norm; }),
                  entries.end());
}

inline bool quantizeCentroidQ16(const float *unitC, int dim, int16_t *q16Out, double *scaleOut) {
    double maxAbs = 0.0;
    for (int d = 0; d < dim; ++d) {
        const double a = std::abs(double(unitC[d]));
        if (a > maxAbs)
            maxAbs = a;
    }
    if (!std::isfinite(maxAbs) || maxAbs <= 1e-30) {
        std::memset(q16Out, 0, size_t(dim) * sizeof(int16_t));
        *scaleOut = 0.0;
        return false;
    }
    const double invQ = 32767.0 / maxAbs;
    int64_t sumQ2 = 0;
    for (int d = 0; d < dim; ++d) {
        const int64_t qv = std::clamp<int64_t>(std::llrint(double(unitC[d]) * invQ), -32767, 32767);
        q16Out[d] = static_cast<int16_t>(qv);
        sumQ2 += qv * qv;
    }
    if (sumQ2 <= 0) {
        *scaleOut = 0.0;
        return false;
    }
    *scaleOut = 1.0 / std::sqrt(double(sumQ2));
    return std::isfinite(*scaleOut) && *scaleOut > 0.0;
}

inline bool normalizeUnitInPlace(float *v, int dim) {
    double normSq = 0.0;
    for (int d = 0; d < dim; ++d)
        normSq += double(v[d]) * double(v[d]);
    if (!std::isfinite(normSq) || normSq <= 1e-30)
        return false;
    const float inv = float(1.0 / std::sqrt(normSq));
    for (int d = 0; d < dim; ++d)
        v[d] *= inv;
    return true;
}

inline double dotFloat8(const float *a, const float *b, qsizetype n) {
    alignas(32) float acc[8] = {};
    qsizetype i = 0;
    for (; i + 8 <= n; i += 8) {
        for (int k = 0; k < 8; ++k)
            acc[k] += a[i + k] * b[i + k];
    }
    float tail = 0.0f;
    for (; i < n; ++i)
        tail += a[i] * b[i];
    const float sum = reduce8(acc, tail);
    return std::isfinite(sum) ? double(sum) : 0.0;
}

void buildIvfForSlab(LibrarySlab &slab) {
    const size_t N = slab.meta.size();
    const int D = slab.dim;
    if (N < size_t(PassageIndex::kIvfThreshold) || D <= 0)
        return;

    const int K = std::clamp(int(std::sqrt(double(N))), 64, 1024);
    const size_t M = std::min<size_t>(N, 4096);
    std::vector<size_t> samples(M);
    for (size_t m = 0; m < M; ++m)
        samples[m] = size_t((uint64_t(m) * uint64_t(N)) / uint64_t(M));

    auto ivf = std::make_unique<IvfIndex>();
    ivf->numClusters = K;
    ivf->dim = D;
    ivf->centroids.assign(size_t(K) * size_t(D), 0.0f);

    std::vector<int16_t> centroidQ16(size_t(K) * size_t(D), 0);
    std::vector<double> centroidScale(size_t(K), 0.0);

    auto loadSampleAsCentroid = [&](int c, size_t rowIdx) {
        const int8_t *rowQ = slab.q8Data.data() + rowIdx * size_t(D);
        const float rScale = slab.meta[rowIdx].scale;
        float *dst = ivf->centroids.data() + size_t(c) * size_t(D);
        for (int d = 0; d < D; ++d)
            dst[d] = float(rowQ[d]) * rScale;
        normalizeUnitInPlace(dst, D);
        quantizeCentroidQ16(dst, D, centroidQ16.data() + size_t(c) * size_t(D), &centroidScale[size_t(c)]);
    };

    // 1. Deterministic farthest-point seeding over up to 2048 training samples.
    const size_t initM = std::min<size_t>(M, 2048);
    loadSampleAsCentroid(0, samples[0]);
    std::vector<double> bestSim(initM, -2.0);
    for (size_t m = 0; m < initM; ++m) {
        const size_t idx = samples[m];
        const int8_t *rowQ = slab.q8Data.data() + idx * size_t(D);
        bestSim[m] = double(dotInt8x16_16(centroidQ16.data(), rowQ, D)) *
                     (centroidScale[0] * double(slab.meta[idx].scale));
    }
    for (int c = 1; c < K; ++c) {
        size_t farthest = 0;
        double minSim = bestSim[0];
        for (size_t m = 1; m < initM; ++m) {
            if (bestSim[m] < minSim) {
                minSim = bestSim[m];
                farthest = m;
            }
        }
        loadSampleAsCentroid(c, samples[farthest]);
        const int16_t *cQ16 = centroidQ16.data() + size_t(c) * size_t(D);
        const double cScale = centroidScale[size_t(c)];
        for (size_t m = 0; m < initM; ++m) {
            const size_t idx = samples[m];
            const int8_t *rowQ = slab.q8Data.data() + idx * size_t(D);
            const double sim = double(dotInt8x16_16(cQ16, rowQ, D)) * (cScale * double(slab.meta[idx].scale));
            if (sim > bestSim[m])
                bestSim[m] = sim;
        }
    }

    // 2. Spherical Lloyd k-means refinement (4 iterations) using SIMD int8 x int16 assignment.
    std::vector<float> sums(size_t(K) * size_t(D), 0.0f);
    std::vector<uint32_t> counts(size_t(K), 0);
    for (int iter = 0; iter < 4; ++iter) {
        std::fill(sums.begin(), sums.end(), 0.0f);
        std::fill(counts.begin(), counts.end(), 0u);
        size_t worstRow = samples[0];
        double worstCos = 2.0;
        for (size_t m = 0; m < M; ++m) {
            const size_t idx = samples[m];
            const int8_t *rowQ = slab.q8Data.data() + idx * size_t(D);
            int bestC = 0;
            double bestDot = -std::numeric_limits<double>::infinity();
            for (int c = 0; c < K; ++c) {
                const double s = double(dotInt8x16_16(centroidQ16.data() + size_t(c) * size_t(D), rowQ, D)) *
                                 centroidScale[size_t(c)];
                if (s > bestDot) {
                    bestDot = s;
                    bestC = c;
                }
            }
            const double cosSim = bestDot * double(slab.meta[idx].scale);
            if (cosSim < worstCos) {
                worstCos = cosSim;
                worstRow = idx;
            }
            float *acc = sums.data() + size_t(bestC) * size_t(D);
            const float rScale = slab.meta[idx].scale;
            for (int d = 0; d < D; ++d)
                acc[d] += float(rowQ[d]) * rScale;
            ++counts[size_t(bestC)];
        }
        for (int c = 0; c < K; ++c) {
            float *dst = ivf->centroids.data() + size_t(c) * size_t(D);
            if (counts[size_t(c)] > 0) {
                const float *src = sums.data() + size_t(c) * size_t(D);
                std::memcpy(dst, src, size_t(D) * sizeof(float));
                if (!normalizeUnitInPlace(dst, D))
                    loadSampleAsCentroid(c, worstRow);
                else
                    quantizeCentroidQ16(dst, D, centroidQ16.data() + size_t(c) * size_t(D), &centroidScale[size_t(c)]);
            } else {
                loadSampleAsCentroid(c, worstRow);
            }
        }
    }

    // 3. Assign every row in the slab to its nearest coarse centroid and reorder contiguously by cluster.
    std::vector<uint16_t> assign(N, 0);
    std::vector<uint32_t> clusterCounts(size_t(K), 0);
    for (size_t r = 0; r < N; ++r) {
        const int8_t *rowQ = slab.q8Data.data() + r * size_t(D);
        int bestC = 0;
        double bestDot = -std::numeric_limits<double>::infinity();
        for (int c = 0; c < K; ++c) {
            const double s = double(dotInt8x16_16(centroidQ16.data() + size_t(c) * size_t(D), rowQ, D)) *
                             centroidScale[size_t(c)];
            if (s > bestDot) {
                bestDot = s;
                bestC = c;
            }
        }
        assign[r] = uint16_t(bestC);
        ++clusterCounts[size_t(bestC)];
    }

    ivf->offsets.resize(size_t(K) + 1, 0);
    for (int c = 0; c < K; ++c)
        ivf->offsets[size_t(c) + 1] = ivf->offsets[size_t(c)] + clusterCounts[size_t(c)];

    std::vector<int8_t> reorderedQ8(N * size_t(D));
    std::vector<SlabMeta> reorderedMeta(N);
    std::vector<uint32_t> cursor = ivf->offsets;
    for (size_t r = 0; r < N; ++r) {
        const uint32_t pos = cursor[assign[r]]++;
        std::memcpy(reorderedQ8.data() + size_t(pos) * size_t(D), slab.q8Data.data() + r * size_t(D), size_t(D));
        reorderedMeta[pos] = slab.meta[r];
    }

    slab.q8Data = std::move(reorderedQ8);
    slab.meta = std::move(reorderedMeta);
    slab.ivf = std::move(ivf);
}

std::shared_ptr<const LibrarySlab> getOrBuildLibrarySlab(QSqlDatabase &db, const QString &model) {
    const SlabSignature sig = readSlabSignature(db, model);
    if (!sig.valid)
        return nullptr;

    {
        QMutexLocker lock(&slabCacheMutex());
        auto &entries = slabCacheEntries();
        for (qsizetype i = 0; i < entries.size(); ++i) {
            const auto &s = entries[i];
            const bool sameConn = (s->sig.connName == sig.connName);
            if (s->sig.normPath == sig.normPath && s->sig.model == sig.model &&
                s->sig.dbMtime == sig.dbMtime && s->sig.dbSize == sig.dbSize &&
                s->sig.changeCounter == sig.changeCounter &&
                s->sig.walMtime == sig.walMtime && s->sig.walSize == sig.walSize &&
                s->sig.rowCount == sig.rowCount && s->sig.maxRowId == sig.maxRowId &&
                (!sameConn || s->sig.dataVersion == sig.dataVersion)) {
                auto hit = s;
                if (i != entries.size() - 1) {
                    entries.removeAt(i);
                    entries.append(hit);
                }
                return hit;
            }
        }
    }

    auto slab = std::make_shared<LibrarySlab>();
    slab->sig = sig;

    // First pass: load rows for `model` into a contiguous Q8 slab (and legacy fallback vector).
    QSqlQuery query(db);
    query.setForwardOnly(true);
    query.prepare(QStringLiteral("SELECT book_id, passage, vector FROM passage_vectors WHERE model = ?"));
    query.addBindValue(model);
    if (!query.exec())
        return nullptr;

    const size_t reserveRows = sig.rowCount > 0 ? size_t(sig.rowCount) : 0;
    slab->meta.reserve(reserveRows);

    while (query.next()) {
        const QByteArray blob = query.value(2).toByteArray();
        if (blob.isEmpty())
            continue;
        int chapter = 0;
        qint64 start = 0;
        qint64 end = 0;
        if (!parsePassageKey(query.value(1).toString(), &chapter, &start, &end))
            continue;
        const int bookId = query.value(0).toInt();

        if (blob.size() > kQ8HeaderBytes && hasQ8Magic(blob.constData(), blob.size())) {
            const float rowScale = readLeFloat(blob.constData() + 4);
            if (!std::isfinite(rowScale) || rowScale <= 0.0f)
                continue;
            const int rowDim = int(blob.size() - kQ8HeaderBytes);
            if (slab->dim == 0) {
                slab->dim = rowDim;
                if (reserveRows > 0 && reserveRows <= size_t(std::numeric_limits<size_t>::max() / size_t(rowDim)))
                    slab->q8Data.reserve(reserveRows * size_t(rowDim));
            }
            if (rowDim == slab->dim) {
                const auto *src = reinterpret_cast<const int8_t *>(blob.constData() + kQ8HeaderBytes);
                slab->q8Data.insert(slab->q8Data.end(), src, src + rowDim);
                slab->meta.push_back({bookId, chapter, start, end, rowScale});
            } else {
                slab->legacy.push_back({bookId, chapter, start, end, blob});
            }
        } else {
            slab->legacy.push_back({bookId, chapter, start, end, blob});
        }
    }

    if (slab->meta.size() >= size_t(PassageIndex::kIvfThreshold) && slab->dim > 0)
        buildIvfForSlab(*slab);

    // Build per-book index AFTER any IVF cluster reordering so indices point to final positions.
    for (uint32_t i = 0; i < uint32_t(slab->meta.size()); ++i)
        slab->bookToRows[slab->meta[i].bookId].push_back(i);

    slab->approxBytes = slab->q8Data.size() + slab->meta.size() * sizeof(SlabMeta) +
                        slab->legacy.size() * sizeof(LegacyBlobEntry) +
                        (slab->ivf ? slab->ivf->centroids.size() * sizeof(float) : 0);

    {
        QMutexLocker lock(&slabCacheMutex());
        auto &entries = slabCacheEntries();
        // Remove any superseded slab for the same (normPath, model).
        entries.erase(std::remove_if(entries.begin(), entries.end(),
                                     [&sig](const std::shared_ptr<const LibrarySlab> &s) {
                                         return s->sig.normPath == sig.normPath && s->sig.model == sig.model;
                                     }),
                      entries.end());
        constexpr int kMaxCachedSlabs = 2;
        constexpr size_t kMaxSlabCacheBytes = 256ULL * 1024ULL * 1024ULL;
        size_t totalBytes = slab->approxBytes;
        for (const auto &e : std::as_const(entries))
            totalBytes += e->approxBytes;
        while (!entries.isEmpty() && (entries.size() >= kMaxCachedSlabs || totalBytes > kMaxSlabCacheBytes)) {
            totalBytes -= entries.first()->approxBytes;
            entries.removeFirst();
        }
        if (slab->approxBytes <= kMaxSlabCacheBytes)
            entries.append(slab);
    }
    return slab;
}

QList<PassageIndex::LibraryHit> rankLibraryInDb(QSqlDatabase &db, const QString &model, const QList<float> &asked,
                                                int count, double minCosine, const QSet<int> &bookIds) {
    QList<PassageIndex::LibraryHit> best;
    if (!db.isOpen() || model.isEmpty() || asked.isEmpty() || count <= 0)
        return best;
    if (!std::isfinite(minCosine))
        minCosine = PassageIndex::minSemanticScore;

    // Pre-normalize AND pre-quantize the query vector once (int16 for Q8 rows, float32 for legacy/centroids).
    const PreparedQuery pq = prepareQuery(asked);
    if (!pq.valid)
        return best;

    struct HeapEntry {
        double score = 0.0;
        int bookId = 0;
        int chapter = 0;
    };
    struct MinScoreCmp {
        bool operator()(const HeapEntry &a, const HeapEntry &b) const { return a.score > b.score; }
    };

    // Keep at most `count` distinct (bookId, chapter) winners in a bounded min-heap
    // so large libraries never allocate O(M) hits or full-sort every row.
    QHash<QPair<int, int>, PassageIndex::LibraryHit> bestByChapter;
    bestByChapter.reserve(count + 1);
    std::priority_queue<HeapEntry, std::vector<HeapEntry>, MinScoreCmp> minHeap;
    double minHeapScore = -2.0;

    auto pruneStaleHeapTop = [&] {
        while (!minHeap.empty()) {
            const HeapEntry &top = minHeap.top();
            const auto it = bestByChapter.constFind({top.bookId, top.chapter});
            if (it == bestByChapter.cend() || it->score != top.score)
                minHeap.pop();
            else
                break;
        }
    };
    auto rebuildHeapIfBloated = [&] {
        if (minHeap.size() <= size_t(count) * 4 + 64)
            return;
        std::priority_queue<HeapEntry, std::vector<HeapEntry>, MinScoreCmp> fresh;
        for (auto it = bestByChapter.cbegin(); it != bestByChapter.cend(); ++it)
            fresh.push({it->score, it->bookId, it->chapter});
        minHeap.swap(fresh);
    };
    auto refreshFloor = [&] {
        pruneStaleHeapTop();
        minHeapScore = (int(bestByChapter.size()) >= count && !minHeap.empty()) ? minHeap.top().score : -2.0;
    };

    auto considerHit = [&](int bookId, int chapter, qint64 start, qint64 end, double score) {
        if (!std::isfinite(score) || score < minCosine)
            return;
        if (int(bestByChapter.size()) >= count && score <= minHeapScore)
            return;
        const QPair<int, int> key{bookId, chapter};
        auto it = bestByChapter.find(key);
        if (it != bestByChapter.end()) {
            if (score > it->score) {
                it->start = start;
                it->end = end;
                it->score = score;
                minHeap.push({score, bookId, chapter});
                rebuildHeapIfBloated();
                refreshFloor();
            }
            return;
        }
        if (int(bestByChapter.size()) >= count) {
            pruneStaleHeapTop();
            if (!minHeap.empty() && score <= minHeap.top().score) {
                minHeapScore = minHeap.top().score;
                return;
            }
            if (!minHeap.empty()) {
                const HeapEntry worst = minHeap.top();
                minHeap.pop();
                bestByChapter.remove({worst.bookId, worst.chapter});
            }
        }
        bestByChapter.insert(key, {bookId, chapter, start, end, score});
        minHeap.push({score, bookId, chapter});
        rebuildHeapIfBloated();
        refreshFloor();
    };

    const std::shared_ptr<const LibrarySlab> slab = getOrBuildLibrarySlab(db, model);
    if (slab) {
        const size_t N = slab->meta.size();
        const int D = slab->dim;
        if (N > 0 && D == int(pq.dim)) {
            const int16_t *askQ16 = pq.q16Data.data();
            const double askScale = pq.q16Scale;
            auto scoreRow = [&](size_t r) {
                const SlabMeta &m = slab->meta[r];
                const int8_t *rowQ = slab->q8Data.data() + r * size_t(D);
                const int64_t dot = dotInt8x16_16(askQ16, rowQ, D);
                const double score = std::clamp(double(dot) * (askScale * double(m.scale)), -1.0, 1.0);
                considerHit(m.bookId, m.chapter, m.start, m.end, score);
            };

            size_t subsetRows = 0;
            if (!bookIds.isEmpty()) {
                for (int bId : bookIds) {
                    const auto it = slab->bookToRows.constFind(bId);
                    if (it != slab->bookToRows.cend())
                        subsetRows += it->size();
                }
            }

            if (!bookIds.isEmpty() && subsetRows <= size_t(PassageIndex::kIvfThreshold)) {
                // Exact SIMD scan restricted strictly to the shelf's passages.
                for (int bId : bookIds) {
                    const auto it = slab->bookToRows.constFind(bId);
                    if (it == slab->bookToRows.cend())
                        continue;
                    for (uint32_t r : *it)
                        scoreRow(r);
                }
            } else if (slab->ivf && minCosine >= 0.0 && size_t(count) < N / 2) {
                // IVF-Q8 coarse centroid search + exact Q8 SIMD rerank on top-nprobe clusters.
                const IvfIndex &ivf = *slab->ivf;
                const int K = ivf.numClusters;
                std::vector<std::pair<double, int>> cScores;
                cScores.reserve(size_t(K));
                const float *unitAsk = pq.unitFloat.constData();
                for (int c = 0; c < K; ++c) {
                    const double cs = dotFloat8(unitAsk, ivf.centroids.data() + size_t(c) * size_t(D), D);
                    cScores.emplace_back(cs, c);
                }
                const int nprobe = std::min(K, std::max(32, int(std::round(3.0 * std::sqrt(double(K))))));
                if (nprobe < K) {
                    std::partial_sort(cScores.begin(), cScores.begin() + nprobe, cScores.end(),
                                      [](const auto &a, const auto &b) {
                                          return a.first != b.first ? a.first > b.first : a.second < b.second;
                                      });
                }
                for (int p = 0; p < nprobe; ++p) {
                    const int c = cScores[size_t(p)].second;
                    const uint32_t begin = ivf.offsets[size_t(c)];
                    const uint32_t end = ivf.offsets[size_t(c) + 1];
                    for (uint32_t r = begin; r < end; ++r) {
                        if (!bookIds.isEmpty() && !bookIds.contains(slab->meta[r].bookId))
                            continue;
                        scoreRow(r);
                    }
                }
            } else {
                // Exact full contiguous Q8 SIMD slab scan (< kIvfThreshold or full-dump request).
                for (size_t r = 0; r < N; ++r) {
                    if (!bookIds.isEmpty() && !bookIds.contains(slab->meta[r].bookId))
                        continue;
                    scoreRow(r);
                }
            }
        }
        // Score any legacy fp32 or non-dominant-dim rows cleanly.
        for (const LegacyBlobEntry &entry : slab->legacy) {
            if (!bookIds.isEmpty() && !bookIds.contains(entry.bookId))
                continue;
            const double score = scoreRawBlob(pq, entry.blob.constData(), entry.blob.size());
            considerHit(entry.bookId, entry.chapter, entry.start, entry.end, score);
        }
    } else {
        // Uncached fallback (e.g., :memory: databases): stream directly from SQLite.
        auto scanQuery = [&](QSqlQuery &query) {
            if (!query.exec())
                return;
            while (query.next()) {
                const QByteArray blob = query.value(2).toByteArray();
                const double score = scoreRawBlob(pq, blob.constData(), blob.size());
                if (!std::isfinite(score) || score < minCosine)
                    continue;
                if (int(bestByChapter.size()) >= count && score <= minHeapScore)
                    continue;
                int chapter = 0;
                qint64 start = 0;
                qint64 end = 0;
                if (!parsePassageKey(query.value(1).toString(), &chapter, &start, &end))
                    continue;
                considerHit(query.value(0).toInt(), chapter, start, end, score);
            }
        };

        if (bookIds.isEmpty()) {
            QSqlQuery query(db);
            query.setForwardOnly(true);
            query.prepare(QStringLiteral("SELECT book_id, passage, vector FROM passage_vectors WHERE model = ?"));
            query.addBindValue(model);
            scanQuery(query);
        } else {
            QList<int> idList(bookIds.cbegin(), bookIds.cend());
            std::sort(idList.begin(), idList.end());
            constexpr qsizetype kChunkSize = 500;
            for (qsizetype off = 0; off < idList.size(); off += kChunkSize) {
                const qsizetype take = qMin(kChunkSize, idList.size() - off);
                QString sql;
                sql.reserve(80 + take * 2);
                sql += QStringLiteral(
                    "SELECT book_id, passage, vector FROM passage_vectors WHERE model = ? AND book_id IN (");
                for (qsizetype i = 0; i < take; ++i) {
                    if (i > 0)
                        sql += QLatin1Char(',');
                    sql += QLatin1Char('?');
                }
                sql += QLatin1Char(')');
                QSqlQuery query(db);
                query.setForwardOnly(true);
                query.prepare(sql);
                query.addBindValue(model);
                for (qsizetype i = 0; i < take; ++i)
                    query.addBindValue(idList[off + i]);
                scanQuery(query);
            }
        }
    }

    best.reserve(bestByChapter.size());
    for (auto it = bestByChapter.cbegin(); it != bestByChapter.cend(); ++it)
        best.append(it.value());
    std::sort(best.begin(), best.end(), [](const PassageIndex::LibraryHit &a, const PassageIndex::LibraryHit &b) {
        if (a.score != b.score)
            return a.score > b.score;
        if (a.bookId != b.bookId)
            return a.bookId < b.bookId;
        if (a.chapter != b.chapter)
            return a.chapter < b.chapter;
        return a.start < b.start;
    });
    return best;
}
}  // namespace

void PassageIndex::clearLibrarySlabCache() {
    invalidateLibrarySlabCache({});
}

QList<PassageIndex::LibraryHit> PassageIndex::rankLibrary(const QString &dbPath, const QString &model,
                                                          const QList<float> &asked, int count, double minCosine,
                                                          const QSet<int> &bookIds) {
    QList<LibraryHit> best;
    if (dbPath.isEmpty() || model.isEmpty() || asked.isEmpty())
        return best;
    const QString connName = QStringLiteral("pi-library-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
    {
        QSqlDatabase db;
        if (openPassageDbReadOnly(dbPath, connName, &db)) {
            best = rankLibraryInDb(db, model, asked, count, minCosine, bookIds);
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(connName);
    return best;
}

int PassageIndex::booksPrepared() const {
    Q_ASSERT(QThread::currentThread() == thread());
    const QString name = model();
    if (name.isEmpty())
        return 0;
    QSqlQuery query(QSqlDatabase::database(m_connection));
    query.prepare(QStringLiteral("SELECT COUNT(DISTINCT book_id) FROM passage_vectors WHERE model = ?"));
    query.addBindValue(name);
    return query.exec() && query.next() ? query.value(0).toInt() : 0;
}

void PassageIndex::searchLibrary(const QString &query, int count, std::function<void(const QList<LibraryHit> &)> done,
                                 const QSet<int> &bookIds) {
    Q_ASSERT(QThread::currentThread() == thread());
    ++m_libraryGeneration;
    if (m_libraryReply)
        m_libraryReply->abort();
    const int libGen = m_libraryGeneration;
    Ai::Provider *provider = m_ai->embedderProvider();
    Ai::Embedder *embedder = m_ai->embedder();
    const QString name = model();
    if (!provider || !embedder || name.isEmpty() || query.trimmed().isEmpty() || booksPrepared() == 0) {
        done({});
        return;
    }
    double queryCost = 0.0;
    if (provider->id() != QLatin1String("local")) {
        Ai::Usage est;
        est.inputTokens = qMax<qint64>(1, query.size() / 4);
        queryCost = AiUsageLedger::costForProvider(provider->id(), embedder->embeddingModelName(), est,
                                                   QDate::currentDate(), false);
        if (!m_ai->fitsBudget(queryCost)) {
            done({});
            return;
        }
    }
    Ai::Reply *reply = embedder->embed({query}, true);
    m_ai->track(reply, false, queryCost);
    m_libraryReply = reply;
    const QString path = databasePath();
    QPointer<PassageIndex> self(this);
    connect(reply, &Ai::Reply::finished, this, [self, reply, path, name, count, done, bookIds, libGen] {
        reply->deleteLater();
        if (!self || libGen != self->m_libraryGeneration)
            return;
        if (reply->error() || reply->vectors().isEmpty()) {
            done({});
            return;
        }
        const QList<float> asked = reply->vectors().first();
        if (path.isEmpty() || path == QLatin1String(":memory:")) {
            QSqlDatabase db = QSqlDatabase::database(self->m_connection, false);
            done(rankLibraryInDb(db, name, asked, count, minSemanticScore, bookIds));
            return;
        }
        (void)QtConcurrent::run([self, path, name, asked, count, done, bookIds, libGen] {
            const QList<LibraryHit> hits = rankLibrary(path, name, asked, count, minSemanticScore, bookIds);
            if (QCoreApplication *app = QCoreApplication::instance())
                QMetaObject::invokeMethod(
                    app,
                    [self, hits, done, libGen] {
                        if (self && libGen == self->m_libraryGeneration)
                            done(hits);
                    },
                    Qt::QueuedConnection);
        });
    });
}
