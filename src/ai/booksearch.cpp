#include "ai/booksearch.h"

#include "ai/aiservices.h"
#include "ai/bookcontextreader.h"
#include "ai/passageindex.h"
#include "formats/epubbook.h"
#include "formats/pdfbook.h"
#include "library/library.h"

#include <QCoreApplication>
#include <QHash>
#include <QMetaObject>
#include <QMutex>
#include <QMutexLocker>
#include <QPointer>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QThread>
#include <QThreadPool>
#include <cstdint>
#include <limits>

namespace {
QSettings searchSettings() {
    return QSettings(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + QStringLiteral("/settings.ini"),
                     QSettings::IniFormat);
}

bool isAbbreviationBeforeDot(const QString &text, qsizetype dotPos) {
    qsizetype wordEnd = dotPos;
    qsizetype wordStart = wordEnd;
    while (wordStart > 0 && text[wordStart - 1].isLetter())
        --wordStart;
    const QString word = text.mid(wordStart, wordEnd - wordStart).toLower();
    if (word.size() == 1)
        return true;
    static const QSet<QString> abbrevs = {
        QStringLiteral("mr"),   QStringLiteral("mrs"), QStringLiteral("ms"),  QStringLiteral("dr"),
        QStringLiteral("prof"), QStringLiteral("sr"),  QStringLiteral("jr"),  QStringLiteral("st"),
        QStringLiteral("vs"),   QStringLiteral("etc"), QStringLiteral("fig"), QStringLiteral("no"),
    };
    return abbrevs.contains(word);
}

inline bool isCjkUnspaced(QChar c) {
    const QChar::Script s = c.script();
    return s == QChar::Script_Han || s == QChar::Script_Hiragana || s == QChar::Script_Katakana;
}

inline QChar foldCanonicalBase(QChar c) {
    // Korean Hangul syllables decompose canonically into Jamo (L+V+T), not
    // base + diacritic; never strip vowels/codas from Hangul.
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

QStringList queryTokens(const QString &query) {
    static const QSet<QString> stops = {
        QStringLiteral("am"),   QStringLiteral("an"),   QStringLiteral("as"),    QStringLiteral("at"),
        QStringLiteral("be"),   QStringLiteral("by"),   QStringLiteral("do"),    QStringLiteral("go"),
        QStringLiteral("he"),   QStringLiteral("if"),   QStringLiteral("in"),    QStringLiteral("is"),
        QStringLiteral("it"),   QStringLiteral("me"),   QStringLiteral("my"),    QStringLiteral("no"),
        QStringLiteral("of"),   QStringLiteral("on"),   QStringLiteral("or"),    QStringLiteral("so"),
        QStringLiteral("to"),   QStringLiteral("up"),   QStringLiteral("us"),    QStringLiteral("we"),
        QStringLiteral("the"),  QStringLiteral("and"),  QStringLiteral("that"),  QStringLiteral("was"),
        QStringLiteral("for"),  QStringLiteral("with"), QStringLiteral("his"),   QStringLiteral("her"),
        QStringLiteral("had"),  QStringLiteral("but"),  QStringLiteral("not"),   QStringLiteral("you"),
        QStringLiteral("what"), QStringLiteral("who"),  QStringLiteral("why"),   QStringLiteral("how"),
        QStringLiteral("this"), QStringLiteral("from"), QStringLiteral("they"),  QStringLiteral("there"),
        QStringLiteral("were"), QStringLiteral("have"), QStringLiteral("about"), QStringLiteral("where"),
    };
    const QString folded = BookSearch::fold(query);
    QStringList out;
    QString current;
    QString cjkRun;
    auto addTok = [&](const QString &tok, bool allowSingle) {
        if (tok.isEmpty())
            return;
        if (!allowSingle && tok.size() < 2)
            return;
        if (!stops.contains(tok) && !out.contains(tok))
            out.append(tok);
    };
    auto flushWord = [&] {
        while (!current.isEmpty() && current.front() == QLatin1Char('\''))
            current.remove(0, 1);
        while (!current.isEmpty() && current.back() == QLatin1Char('\''))
            current.chop(1);
        if (!current.isEmpty()) {
            const bool singleHangul = (current.size() == 1 && current.front().script() == QChar::Script_Hangul);
            addTok(current, singleHangul);
        }
        current.clear();
    };
    auto flushCjk = [&] {
        if (cjkRun.isEmpty())
            return;
        if (cjkRun.size() == 1) {
            addTok(cjkRun, true);
        } else {
            addTok(cjkRun, true);
            for (qsizetype j = 0; j + 1 < cjkRun.size(); ++j)
                addTok(cjkRun.mid(j, 2), true);
            for (qsizetype j = 0; j < cjkRun.size(); ++j)
                addTok(cjkRun.mid(j, 1), true);
        }
        cjkRun.clear();
    };
    for (qsizetype i = 0; i < folded.size(); ++i) {
        const QChar c = folded[i];
        if (c.category() == QChar::Mark_NonSpacing)
            continue;
        if (isCjkUnspaced(c)) {
            flushWord();
            cjkRun.append(c);
            continue;
        }
        flushCjk();
        if (c.isLetterOrNumber() || c == QLatin1Char('\''))
            current.append(c);
        else
            flushWord();
    }
    flushWord();
    flushCjk();
    return out;
}

bool containsWordMatch(const QString &foldedSlice, const QString &token) {
    if (token.isEmpty() || foldedSlice.isEmpty())
        return false;
    // Unspaced CJK (Han/Hiragana/Katakana) matches anywhere in the sentence.
    if (isCjkUnspaced(token.front()))
        return foldedSlice.contains(token);
    const bool isHangul = (token.front().script() == QChar::Script_Hangul);
    auto isWordChar = [](QChar c) { return c.isLetterOrNumber(); };
    qsizetype pos = foldedSlice.indexOf(token);
    while (pos >= 0) {
        const bool leftOk = (pos == 0 || !isWordChar(foldedSlice[pos - 1]));
        const qsizetype end = pos + token.size();
        // Hangul attaches postpositional particles directly to nouns, so require left boundary.
        const bool rightOk = isHangul || (end >= foldedSlice.size() || !isWordChar(foldedSlice[end]));
        if (leftOk && rightOk)
            return true;
        pos = foldedSlice.indexOf(token, pos + 1);
    }
    return false;
}

struct Normalized {
    QString text;
    QList<uint32_t> starts;
    QList<uint32_t> ends;
};

// Normalizes chapter or query text for matching while keeping exact UTF-16
// source offsets for every emitted character: collapses whitespace runs
// (including PDF "\r\n" and HTML indentation), strips soft hyphens, PDFium
// U+FFFE line-break hyphens and combining marks, expands common ligatures,
// and folds case, accents, quotes and dashes.
Normalized normalizeText(const QString &raw) {
    Normalized out;
    out.text.reserve(raw.size());
    out.starts.reserve(raw.size());
    out.ends.reserve(raw.size());
    auto clampU32 = [](qsizetype v) -> uint32_t {
        return uint32_t(qBound<qsizetype>(0, v, qsizetype(std::numeric_limits<uint32_t>::max())));
    };
    auto emitChar = [&](QChar ch, qsizetype start, qsizetype end) {
        out.text.append(ch);
        out.starts.append(clampU32(start));
        out.ends.append(clampU32(end));
    };
    const qsizetype n = raw.size();
    for (qsizetype i = 0; i < n; ++i) {
        QChar c = raw[i];
        // PDFium marks a word broken across lines with U+FFFE before \r\n.
        if (c == QChar(0xFFFE)) {
            if (i + 1 < n && raw[i + 1] == QLatin1Char('\r'))
                ++i;
            if (i + 1 < n && raw[i + 1] == QLatin1Char('\n'))
                ++i;
            continue;
        }
        if (c == QChar(0x00AD))
            continue;
        if (c.category() == QChar::Mark_NonSpacing) {
            if (!out.ends.isEmpty())
                out.ends.back() = clampU32(i + 1);
            continue;
        }
        if (c.isSpace()) {
            if (out.text.isEmpty() || out.text.back() != QLatin1Char(' '))
                emitChar(QLatin1Char(' '), i, i + 1);
            else
                out.ends.back() = clampU32(i + 1);
            continue;
        }
        switch (c.unicode()) {
        case 0xFB00: emitChar('f', i, i + 1); emitChar('f', i, i + 1); continue;
        case 0xFB01: emitChar('f', i, i + 1); emitChar('i', i, i + 1); continue;
        case 0xFB02: emitChar('f', i, i + 1); emitChar('l', i, i + 1); continue;
        case 0xFB03: emitChar('f', i, i + 1); emitChar('f', i, i + 1); emitChar('i', i, i + 1); continue;
        case 0xFB04: emitChar('f', i, i + 1); emitChar('f', i, i + 1); emitChar('l', i, i + 1); continue;
        case 0x00DF: emitChar('s', i, i + 1); emitChar('s', i, i + 1); continue;
        default: break;
        }
        c = foldCanonicalBase(c);
        switch (c.unicode()) {
        case 0x2018: case 0x2019: case 0x201B: case 0x2032:
            c = '\'';
            break;
        case 0x201C: case 0x201D: case 0x201F: case 0x2033:
            c = '"';
            break;
        case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014: case 0x2212:
            c = '-';
            break;
        default:
            break;
        }
        emitChar(c.toLower(), i, i + 1);
    }
    Q_ASSERT(out.text.size() == out.starts.size());
    Q_ASSERT(out.text.size() == out.ends.size());
    return out;
}

QList<QPair<qint64, qint64>> matchNormalized(const Normalized &haystack, const QString &needle, int limit) {
    QList<QPair<qint64, qint64>> found;
    if (needle.isEmpty() || haystack.text.isEmpty())
        return found;
    qsizetype at = haystack.text.indexOf(needle);
    while (at >= 0 && found.size() < limit) {
        const qint64 start = qint64(haystack.starts[at]);
        const qint64 end = qint64(haystack.ends[at + needle.size() - 1]);
        found.append({start, end});
        at = haystack.text.indexOf(needle, at + needle.size());
    }
    return found;
}

bool isTooShort(const QString &wanted) {
    if (wanted.isEmpty())
        return true;
    if (wanted.size() >= 2)
        return false;
    const QChar::Script script = wanted.front().script();
    return script != QChar::Script_Han && script != QChar::Script_Hiragana &&
           script != QChar::Script_Katakana && script != QChar::Script_Hangul;
}
}  // namespace

struct BookSearch::BookCache {
    QMutex mutex;
    QString path;
    bool pdf = false;
    int chapters = -1;
    QHash<int, QString> texts;
    QHash<int, Normalized> normalized;
};

BookSearch::BookSearch(QObject *reader, QObject *parent) : QObject(parent), m_reader(reader) {
    m_spoilerFree = searchSettings().value(QStringLiteral("search/spoilerFree"), false).toBool();
    if (m_reader && m_reader->metaObject()->indexOfSignal("bookChanged()") >= 0)
        connect(m_reader, SIGNAL(bookChanged()), this, SLOT(onReaderBookChanged()));
}

void BookSearch::setLibrary(Library *library) {
    Q_ASSERT(QThread::currentThread() == thread());
    m_library = library;
}

void BookSearch::onReaderBookChanged() {
    Q_ASSERT(QThread::currentThread() == thread());
    m_cache.reset();
    clear();
}

QString BookSearch::readerBookPath() const {
    if (!m_reader)
        return {};
    const QVariant openProp = m_reader->property("open");
    if (openProp.isValid() && !openProp.toBool())
        return {};
    const QVariant bookPathProp = m_reader->property("bookPath");
    if (bookPathProp.isValid()) {
        const QString p = bookPathProp.toString();
        if (!p.isEmpty())
            return p;
    }
    const QVariant pathProp = m_reader->property("path");
    if (pathProp.isValid()) {
        const QString p = pathProp.toString();
        if (!p.isEmpty())
            return p;
    }
    if (m_reader->metaObject()->indexOfMethod("bookPath()") >= 0) {
        QString invoked;
        if (QMetaObject::invokeMethod(m_reader, "bookPath", Qt::DirectConnection, Q_RETURN_ARG(QString, invoked)) &&
            !invoked.isEmpty())
            return invoked;
    }
    const int bookId = readerBookId();
    if (bookId <= 0)
        return {};
    if (m_library) {
        const QString p = m_library->record(bookId).path;
        if (!p.isEmpty())
            return p;
    }
    return Library::resolveBookPath(bookId, readerFormat(), m_reader->property("title").toString(),
                                    m_reader->property("author").toString());
}

QString BookSearch::readerFormat() const { return m_reader ? m_reader->property("format").toString() : QString(); }

int BookSearch::readerBookId() const { return m_reader ? m_reader->property("bookId").toInt() : 0; }

int BookSearch::readerChapter() const { return m_reader ? m_reader->property("chapter").toInt() : 0; }

qint64 BookSearch::readerPageStart() const { return m_reader ? m_reader->property("pageStart").toLongLong() : 0; }

qint64 BookSearch::readerPageEnd() const { return m_reader ? m_reader->property("pageEnd").toLongLong() : 0; }

BookSearch::~BookSearch() {
    if (m_cancel)
        *m_cancel = true;
    ++m_meaningRun;
    if (m_index)
        m_index->cancel();
}

QString BookSearch::fold(const QString &text) {
    QString folded(text.size(), Qt::Uninitialized);
    for (qsizetype i = 0; i < text.size(); ++i) {
        QChar c = text[i];
        if (c.isSpace()) {
            folded[i] = ' ';
            continue;
        }
        // "é" is "e" and a mark: the letter alone (skipping Korean Hangul syllables).
        c = foldCanonicalBase(c);
        switch (c.unicode()) {
        case 0x2018: case 0x2019: case 0x201B: case 0x2032:
            c = '\'';
            break;
        case 0x201C: case 0x201D: case 0x201F: case 0x2033:
            c = '"';
            break;
        case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014: case 0x2212:
            c = '-';
            break;
        default:
            break;
        }
        folded[i] = c.toLower();
    }
    return folded;
}

QList<QPair<qint64, qint64>> BookSearch::matches(const QString &text, const QString &query, int limit) {
    QList<QPair<qint64, qint64>> found;
    if (query.isEmpty())
        return found;
    qsizetype at = text.indexOf(query);
    while (at >= 0 && found.size() < limit) {
        found.append({at, at + query.size()});
        at = text.indexOf(query, at + query.size());
    }
    return found;
}

QVariantMap BookSearch::hit(const QString &text, int chapter, qint64 start, qint64 end) {
    constexpr qsizetype before = 48, after = 80;
    qsizetype from = qMax<qsizetype>(0, start - before);
    if (from > 0 && from < text.size() && text[from].isLowSurrogate())
        --from;
    if (from > 0) {
        // Start at a word boundary (any whitespace, not only ASCII space).
        qsizetype space = -1;
        for (qsizetype i = from; i < start; ++i)
            if (text[i].isSpace()) {
                space = i;
                break;
            }
        if (space >= 0)
            from = space + 1;
    }
    qsizetype to = qMin<qsizetype>(text.size(), end + after);
    if (to > 0 && to < text.size() && text[to].isLowSurrogate())
        ++to;
    if (to < text.size()) {
        qsizetype space = -1;
        for (qsizetype i = to - 1; i > end; --i)
            if (text[i].isSpace()) {
                space = i;
                break;
            }
        if (space > end)
            to = space;
    }
    auto cleanSnippet = [](QString s) {
        s.remove(QStringLiteral("\uFFFE\r\n"));
        s.remove(QStringLiteral("\uFFFE\n"));
        s.remove(QChar(0xFFFE));
        s.remove(QChar(0x00AD));
        return s.simplified();
    };
    QString lead = cleanSnippet(text.mid(from, start - from));
    QString tail = text.mid(end, to - end);
    const bool spaceAfter = !tail.isEmpty() && tail.front().isSpace();
    tail = cleanSnippet(tail);
    if (from > 0)
        lead.prepend(QChar(0x2026));
    if (to < text.size())
        tail.append(QChar(0x2026));
    if (!lead.isEmpty() && from < start && text[start - 1].isSpace())
        lead.append(' ');
    if (spaceAfter && !tail.isEmpty())
        tail.prepend(' ');
    return {{"chapter", chapter},
            {"start", start},
            {"end", end},
            {"before", lead},
            {"match", cleanSnippet(text.mid(start, end - start))},
            {"after", tail}};
}

void BookSearch::find(const QString &query) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (m_byMeaning) {
        findByMeaning(query);
        return;
    }
    const QString wanted = query.simplified();
    if (wanted == m_query && (m_searching || !m_results.isEmpty()))
        return;
    if (m_cancel)
        *m_cancel = true;
    ++m_meaningRun;
    if (m_index)
        m_index->cancel();
    m_preparing.clear();
    m_query = wanted;
    m_results.clear();
    m_capped = false;
    m_current = -1;
    m_searching = false;
    const QString path = readerBookPath();
    const QString needle = normalizeText(wanted).text.trimmed();
    // Single Latin characters match everything; single CJK characters are words.
    if (isTooShort(wanted) || needle.isEmpty() || path.isEmpty()) {
        emit changed();
        emit currentChanged();
        return;
    }
    m_searching = true;
    emit changed();
    emit currentChanged();

    auto cancel = std::make_shared<std::atomic_bool>(false);
    m_cancel = cancel;
    const bool pdf = readerFormat().compare(QLatin1String("pdf"), Qt::CaseInsensitive) == 0;
    if (!m_cache || m_cache->path != path || m_cache->pdf != pdf) {
        m_cache = std::make_shared<BookCache>();
        m_cache->path = path;
        m_cache->pdf = pdf;
    }
    auto cache = m_cache;
    QPointer<BookSearch> self(this);
    QThreadPool::globalInstance()->start([self, cancel, path, needle, pdf, cache] {
        std::unique_ptr<EpubBook> epub;
        std::unique_ptr<PdfBook> pages;
        auto ensureOpen = [&]() -> bool {
            if (pdf) {
                if (!pages) {
                    pages = std::make_unique<PdfBook>(path);
                    if (!pages->open())
                        return false;
                }
                return true;
            }
            if (!epub) {
                epub = std::make_unique<EpubBook>(path);
                if (!epub->open())
                    return false;
            }
            return true;
        };

        int chapters = -1;
        {
            QMutexLocker lock(&cache->mutex);
            chapters = cache->chapters;
        }
        if (chapters < 0 && ensureOpen()) {
            chapters = pdf ? pages->pageCount() : int(epub->spine().size());
            QMutexLocker lock(&cache->mutex);
            cache->chapters = chapters;
        }

        int found = 0;
        for (int chapter = 0; chapter < chapters && !*cancel && found < limit; ++chapter) {
            QString text;
            Normalized norm;
            bool cached = false;
            {
                QMutexLocker lock(&cache->mutex);
                auto it = cache->normalized.constFind(chapter);
                if (it != cache->normalized.cend()) {
                    norm = *it;
                    text = cache->texts.value(chapter);
                    cached = true;
                }
            }
            if (!cached) {
                if (!ensureOpen())
                    break;
                text = pdf ? pages->pageText(chapter) : epub->chapterText(chapter);
                norm = normalizeText(text);
                QMutexLocker lock(&cache->mutex);
                cache->texts.insert(chapter, text);
                cache->normalized.insert(chapter, norm);
            }
            QVariantList hits;
            for (const auto &[start, end] : matchNormalized(norm, needle, limit - found))
                hits.append(hit(text, chapter, start, end));
            found += int(hits.size());
            if (hits.isEmpty())
                continue;
            QMetaObject::invokeMethod(
                qApp,
                [self, cancel, hits] {
                    if (!self || *cancel)
                        return;
                    self->m_results += hits;
                    emit self->changed();
                },
                Qt::QueuedConnection);
        }
        const bool capped = found >= limit;
        QMetaObject::invokeMethod(
            qApp,
            [self, cancel, capped] {
                if (!self || *cancel)
                    return;
                self->m_searching = false;
                self->m_capped = capped;
                emit self->changed();
            },
            Qt::QueuedConnection);
    });
}

void BookSearch::clear() {
    Q_ASSERT(QThread::currentThread() == thread());
    if (m_cancel)
        *m_cancel = true;
    m_cancel.reset();
    ++m_meaningRun;
    if (m_index)
        m_index->cancel();
    const bool had = !m_query.isEmpty() || !m_results.isEmpty() || m_searching || !m_preparing.isEmpty();
    m_query.clear();
    m_results.clear();
    m_preparing.clear();
    m_searching = false;
    m_capped = false;
    m_current = -1;
    if (had) {
        emit changed();
        emit currentChanged();
    }
}

void BookSearch::setCurrent(int current) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (m_results.isEmpty())
        current = -1;
    else
        current = (current % int(m_results.size()) + int(m_results.size())) % int(m_results.size());
    Q_ASSERT(m_results.isEmpty() ? current == -1 : (current >= 0 && current < int(m_results.size())));
    if (current == m_current)
        return;
    m_current = current;
    emit currentChanged();
}

QVariantList BookSearch::inChapter(int chapter) const {
    Q_ASSERT(QThread::currentThread() == thread());
    QVariantList spans;
    for (const QVariant &value : m_results) {
        const QVariantMap hit = value.toMap();
        if (hit.value("chapter").toInt() == chapter)
            spans.append(QVariantMap{{"chapter", chapter}, {"start", hit.value("start")}, {"end", hit.value("end")}});
    }
    return spans;
}

QPair<qint64, qint64> BookSearch::sentenceSpan(const QString &chapterText, qint64 passageStart, qint64 passageEnd,
                                               const QString &query) {
    const qsizetype len = chapterText.size();
    qsizetype pStart = qBound<qsizetype>(0, qsizetype(passageStart), len);
    qsizetype pEnd = qBound<qsizetype>(pStart, qsizetype(passageEnd), len);
    while (pStart < pEnd && chapterText[pStart].isSpace())
        ++pStart;
    while (pEnd > pStart && chapterText[pEnd - 1].isSpace())
        --pEnd;
    if (pStart >= pEnd)
        return {pStart, pEnd};

    auto isCloser = [](QChar c) {
        return c == QLatin1Char('"') || c == QLatin1Char('\'') || c == QLatin1Char(')') || c == QLatin1Char(']') ||
               c == QChar(0x201D) || c == QChar(0x2019) || c == QChar(0x00BB);
    };
    auto isTerminator = [](QChar c) {
        return c == QLatin1Char('.') || c == QLatin1Char('?') || c == QLatin1Char('!') || c == QChar(0x2026) ||
               c == QChar(0x3002) || c == QChar(0xFF1F) || c == QChar(0xFF01);
    };

    // Split passage into sentence spans [sStart, sEnd) with exact chapter offsets.
    QList<QPair<qsizetype, qsizetype>> sentences;
    qsizetype cur = pStart;
    for (qsizetype i = pStart; i < pEnd; ++i) {
        const QChar c = chapterText[i];
        bool boundary = false;
        qsizetype endPos = i + 1;
        if (c == QLatin1Char('\n')) {
            boundary = true;
            endPos = i;
        } else if (isTerminator(c)) {
            if (c == QLatin1Char('.') && isAbbreviationBeforeDot(chapterText, i))
                continue;
            while (endPos < pEnd && (isTerminator(chapterText[endPos]) || isCloser(chapterText[endPos])))
                ++endPos;
            if (endPos >= pEnd || chapterText[endPos].isSpace() || c.unicode() >= 0x3000)
                boundary = true;
        }
        if (boundary) {
            qsizetype s = cur, e = endPos;
            while (s < e && chapterText[s].isSpace())
                ++s;
            while (e > s && chapterText[e - 1].isSpace())
                --e;
            if (e > s)
                sentences.append({s, e});
            cur = endPos;
            while (cur < pEnd && chapterText[cur].isSpace())
                ++cur;
            i = qMax(i, cur - 1);
        }
    }
    if (cur < pEnd) {
        qsizetype s = cur, e = pEnd;
        while (s < e && chapterText[s].isSpace())
            ++s;
        while (e > s && chapterText[e - 1].isSpace())
            --e;
        if (e > s)
            sentences.append({s, e});
    }
    if (sentences.isEmpty())
        sentences.append({pStart, pEnd});

    // Prefer the sentence inside the passage with the highest query term overlap.
    const QStringList tokens = queryTokens(query);
    qsizetype bestIdx = 0;
    int bestMatches = 0;
    if (!tokens.isEmpty()) {
        for (qsizetype i = 0; i < sentences.size(); ++i) {
            const QString slice =
                BookSearch::fold(chapterText.mid(sentences[i].first, sentences[i].second - sentences[i].first));
            int hits = 0;
            for (const QString &tok : tokens)
                if (containsWordMatch(slice, tok))
                    ++hits;
            if (hits > bestMatches) {
                bestMatches = hits;
                bestIdx = i;
            }
        }
    }

    qsizetype spanStart = sentences[bestIdx].first;
    qsizetype spanEnd = sentences[bestIdx].second;
    // If the chosen sentence is very short, include the next sentence if still concise.
    if (spanEnd - spanStart < 45 && bestIdx + 1 < sentences.size() &&
        sentences[bestIdx + 1].second - spanStart <= 240)
        spanEnd = sentences[bestIdx + 1].second;

    // Cap overly long punctuationless sentences cleanly at a clause or word boundary.
    constexpr qsizetype maxSpan = 240;
    if (spanEnd - spanStart > maxSpan) {
        const qsizetype limit = spanStart + maxSpan;
        const qsizetype floor = spanStart + maxSpan / 2;
        qsizetype cut = -1;
        for (qsizetype i = limit - 1; i >= floor; --i) {
            const QChar c = chapterText[i];
            if ((c == QLatin1Char(';') || c == QLatin1Char(':') || c == QLatin1Char(',') || c == QChar(0x2014)) &&
                i + 1 < spanEnd && chapterText[i + 1].isSpace()) {
                cut = i + 1;
                break;
            }
        }
        if (cut < 0) {
            for (qsizetype i = limit; i >= floor; --i) {
                if (i < spanEnd && chapterText[i].isSpace()) {
                    cut = i;
                    break;
                }
            }
        }
        if (cut > spanStart)
            spanEnd = cut;
    }
    while (spanEnd > spanStart && chapterText[spanEnd - 1].isSpace())
        --spanEnd;
    return {qint64(spanStart), qint64(spanEnd)};
}

// --- By meaning -----------------------------------------------------------------

void BookSearch::setMeaning(AiServices *ai, const QString &databaseConnection) {
    Q_ASSERT(QThread::currentThread() == thread());
    m_ai = ai;
    m_index = new PassageIndex(ai, databaseConnection, this);
    connect(ai, &AiServices::changed, this, &BookSearch::changed);
    connect(ai, &AiServices::routingChanged, this, &BookSearch::changed);
}

bool BookSearch::canSearchByMeaning() const { return m_ai && m_ai->embedder(); }

int BookSearch::booksPrepared() const { return m_index ? m_index->booksPrepared() : 0; }

void BookSearch::searchLibrary(const QString &query) {
    Q_ASSERT(QThread::currentThread() == thread());
    const int run = ++m_libraryRun;
    if (!m_index || query.trimmed().size() < 3) {
        if (!m_libraryResults.isEmpty()) {
            m_libraryResults.clear();
            emit libraryResultsChanged();
        }
        return;
    }
    QPointer<BookSearch> self(this);
    m_index->searchLibrary(query, 6, [self, run](const QList<PassageIndex::LibraryHit> &hits) {
        if (!self || run != self->m_libraryRun)
            return;
        QVariantList list;
        for (const auto &hit : hits)
            list.append(QVariantMap{{"bookId", hit.bookId}, {"chapter", hit.chapter}, {"start", double(hit.start)},
                                    {"end", double(hit.end)}, {"score", hit.score}});
        self->m_libraryResults = list;
        emit self->libraryResultsChanged();
    });
}

QString BookSearch::where() const { return m_ai ? m_ai->whereFor(QStringLiteral("search")) : QString(); }

void BookSearch::setByMeaning(bool byMeaning) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (byMeaning == m_byMeaning)
        return;
    m_byMeaning = byMeaning;
    const QString again = m_query;
    clear();
    emit changed();
    if (!again.isEmpty())
        find(again);
}

void BookSearch::setSpoilerFree(bool spoilerFree) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (spoilerFree == m_spoilerFree)
        return;
    m_spoilerFree = spoilerFree;
    searchSettings().setValue(QStringLiteral("search/spoilerFree"), spoilerFree);
    emit changed();
    if (m_byMeaning && !m_query.isEmpty())
        findByMeaning(m_query);
}

void BookSearch::findByMeaning(const QString &query) {
    Q_ASSERT(QThread::currentThread() == thread());
    const QString wanted = query.trimmed();
    if (m_cancel)
        *m_cancel = true;
    if (m_index)
        m_index->cancel();
    m_query = wanted;
    m_results.clear();
    m_current = -1;
    m_capped = false;
    m_preparing.clear();
    const int run = ++m_meaningRun;
    const QString path = readerBookPath();
    if (wanted.size() < 3 || !canSearchByMeaning() || path.isEmpty()) {
        m_searching = false;
        emit changed();
        emit currentChanged();
        return;
    }
    m_searching = true;
    emit changed();
    emit currentChanged();
    const QString format = readerFormat();
    const int bookId = readerBookId();
    const bool spoilerFree = m_spoilerFree;
    const int limitChapter = spoilerFree ? readerChapter() : (1 << 30);
    const qint64 pageEnd = readerPageEnd();
    const qint64 limitOffset = spoilerFree ? (pageEnd > 0 ? pageEnd : readerPageStart()) : -1;
    auto cancel = std::make_shared<std::atomic_bool>(false);
    m_cancel = cancel;
    QPointer<BookSearch> self(this);
    QThreadPool::globalInstance()->start(
        [self, cancel, path, format, run, wanted, bookId, spoilerFree, limitChapter, limitOffset] {
        if (*cancel)
            return;
        // Either the whole book, or strictly up to the reader's current place when spoiler shield is on.
        const QList<BookContextReader::Chapter> chapters =
            BookContextReader::textUpTo(path, format, limitChapter, limitOffset, -1, cancel);
        if (*cancel)
            return;
        QList<PassageIndex::Passage> passages;
        QHash<int, QString> texts;
        for (const BookContextReader::Chapter &chapter : chapters) {
            passages += PassageIndex::split(chapter.index, chapter.text);
            texts.insert(chapter.index, chapter.text);
        }
        if (*cancel)
            return;
        QMetaObject::invokeMethod(
            qApp,
            [self, cancel, passages, texts, run, wanted, bookId, spoilerFree] {
                if (!self || *cancel || run != self->m_meaningRun)
                    return;
                const auto search = [self, cancel, run, wanted, bookId, passages, texts] {
                    self->m_index->search(
                        bookId, passages, wanted, 25,
                        [self, cancel, run, texts, wanted](const QList<PassageIndex::Hit> &hits, bool byMeaning) {
                            if (!self || *cancel || run != self->m_meaningRun)
                                return;
                            for (const PassageIndex::Hit &found : hits) {
                                const QString chapterText = texts.value(found.passage.chapter);
                                const auto [spanStart, spanEnd] =
                                    sentenceSpan(chapterText, found.passage.start, found.passage.end, wanted);
                                QVariantMap hit = BookSearch::hit(chapterText, found.passage.chapter, spanStart, spanEnd);
                                hit.insert(QStringLiteral("score"), found.score);
                                hit.insert(QStringLiteral("semantic"), found.semantic);
                                hit.insert(QStringLiteral("lexical"), found.lexical);
                                hit.insert(QStringLiteral("matchKind"),
                                           byMeaning ? (found.matchKind.isEmpty() ? QStringLiteral("semantic") : found.matchKind)
                                                     : QStringLiteral("lexical"));
                                self->m_results.append(hit);
                            }
                            self->m_searching = false;
                            self->m_preparing.clear();
                            emit self->changed();
                            emit self->currentChanged();
                        });
                };
                if (self->m_index->hasAllPassages(bookId, passages)) {
                    search();
                    return;
                }
                self->m_preparing = tr("Reading the book for meaning…");
                emit self->changed();
                self->m_index->build(
                    bookId, passages,
                    [self, cancel, run](double share) {
                        if (!self || *cancel || run != self->m_meaningRun)
                            return;
                        self->m_preparing = tr("Reading the book for meaning… %1%").arg(qRound(share * 100));
                        emit self->changed();
                    },
                    [self, cancel, run, search](const QString &problem) {
                        if (!self || *cancel || run != self->m_meaningRun)
                            return;
                        if (!problem.isEmpty()) {
                            self->m_preparing = problem;
                            self->m_searching = false;
                            emit self->changed();
                            return;
                        }
                        search();
                    },
                    !spoilerFree);
            },
            Qt::QueuedConnection);
    });
}
