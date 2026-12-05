#include "library/libraryreadstore.h"

#include "formats/epubbook.h"
#include "formats/pdfbook.h"
#include "library/libraryindex.h"
#include "library/librarymodel.h"
#include "library/libraryschema.h"

#include <QDate>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSet>
#include <QSqlQuery>
#include <QUuid>
#include <algorithm>
#ifdef Q_OS_UNIX
#include <sys/stat.h>
#endif

namespace LibraryReadStore {

namespace {

QString colorTitle(const QString &color) {
    if (color.isEmpty())
        return {};
    return color.left(1).toUpper() + color.mid(1).toLower();
}

QString yamlEscape(QString value) {
    value.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    value.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    value.replace(QStringLiteral("\r\n"), QStringLiteral(" "));
    value.replace(QLatin1Char('\r'), QLatin1Char(' '));
    value.replace(QLatin1Char('\n'), QLatin1Char(' '));
    return QLatin1Char('"') + value + QLatin1Char('"');
}

QString sanitizeInline(QString value) {
    value.replace(QStringLiteral("\r\n"), QStringLiteral(" "));
    value.replace(QLatin1Char('\r'), QLatin1Char(' '));
    value.replace(QLatin1Char('\n'), QLatin1Char(' '));
    return value;
}

QString normalizeLf(QString value) {
    value.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    value.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    return value;
}

QString makeLexicalSnippet(const QString &body, qsizetype pos, qsizetype matchLen) {
    const qsizetype start = qMax<qsizetype>(0, pos - 60);
    const qsizetype end = qMin<qsizetype>(body.size(), pos + matchLen + 80);
    QString raw = body.mid(start, end - start).simplified();
    if (start > 0)
        raw.prepend(QStringLiteral("… "));
    if (end < body.size())
        raw.append(QStringLiteral(" …"));
    return raw;
}

QJsonArray collectionNamesFromList(const QVariantList &cols) {
    QJsonArray names;
    for (const QVariant &v : cols) {
        const QString name = v.toMap().value(QStringLiteral("name")).toString();
        if (!name.isEmpty())
            names.append(name);
    }
    return names;
}

}  // namespace

ScopedReadOnlyConnection::ScopedReadOnlyConnection(const QString &dbPath, bool validateSchema, const QString &prefix)
    : m_connName(prefix + QUuid::createUuid().toString(QUuid::WithoutBraces)) {
    if (dbPath.isEmpty())
        return;
    m_open = LibrarySchema::openConnection(m_connName, dbPath, true, &m_error, validateSchema);
}

ScopedReadOnlyConnection::~ScopedReadOnlyConnection() {
    if (!m_connName.isEmpty())
        LibrarySchema::closeConnection(m_connName);
}

QSqlDatabase ScopedReadOnlyConnection::database() const {
    return m_open ? QSqlDatabase::database(m_connName, false) : QSqlDatabase();
}

IndexHandle::~IndexHandle() { close(); }

void IndexHandle::close() {
    if (!m_connName.isEmpty()) {
        LibrarySchema::closeConnection(m_connName);
        m_connName.clear();
    }
    m_path.clear();
    m_open = false;
    m_dev = 0;
    m_ino = 0;
}

bool IndexHandle::ensureOpen(const QString &indexPath, QSqlDatabase *dbOut) {
    if (indexPath.isEmpty()) {
        close();
        return false;
    }
    quint64 dev = 0;
    quint64 ino = 0;
#ifdef Q_OS_UNIX
    struct stat st {};
    if (::stat(QFile::encodeName(indexPath).constData(), &st) != 0) {
        close();
        return false;
    }
    dev = quint64(st.st_dev);
    ino = quint64(st.st_ino);
#else
    if (!QFileInfo::exists(indexPath)) {
        close();
        return false;
    }
#endif
    if (m_open && m_path == indexPath && m_dev == dev && m_ino == ino) {
        QSqlDatabase db = QSqlDatabase::database(m_connName, false);
        if (db.isOpen()) {
            Q_ASSERT(db.connectOptions().contains(QLatin1String("QSQLITE_OPEN_READONLY")));
            if (dbOut)
                *dbOut = db;
            return true;
        }
    }

    close();
    const QString connName = QStringLiteral("idx-ro-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
    if (!LibrarySchema::openConnection(connName, indexPath, true, nullptr, false))
        return false;
    QSqlDatabase db = QSqlDatabase::database(connName, false);
    if (!db.isOpen()) {
        LibrarySchema::closeConnection(connName);
        return false;
    }
    Q_ASSERT(db.connectOptions().contains(QLatin1String("QSQLITE_OPEN_READONLY")));
    m_connName = connName;
    m_path = indexPath;
    m_open = true;
    m_dev = dev;
    m_ino = ino;
    ++m_openCount;
    if (dbOut)
        *dbOut = db;
    return true;
}

QList<FtsHit> searchFts(const QSqlDatabase &indexDb, const QString &query, int limit, int bookId,
                        const std::function<bool()> &isCancelled) {
    QList<FtsHit> results;
    if (!indexDb.isOpen() || limit <= 0)
        return results;
    const QString match = LibraryIndex::matchExpression(query);
    if (match.isEmpty())
        return results;
    if (isCancelled && isCancelled())
        return results;

    QSqlQuery q(indexDb);
    if (bookId > 0) {
        q.prepare(QStringLiteral(
            "SELECT book, chapter, snippet(chapter_text, 0, '‹', '›', '…', 14), body "
            "FROM chapter_text WHERE chapter_text MATCH ? AND book = ? ORDER BY rank LIMIT ?"));
        q.addBindValue(match);
        q.addBindValue(bookId);
        q.addBindValue(qMax(1, limit));
    } else {
        q.prepare(QStringLiteral(
            "SELECT book, chapter, snippet(chapter_text, 0, '‹', '›', '…', 14), body "
            "FROM chapter_text WHERE chapter_text MATCH ? ORDER BY rank LIMIT ?"));
        q.addBindValue(match);
        q.addBindValue(qMax(1, limit));
    }
    if (!q.exec())
        return results;

    static const QRegularExpression firstWord(QStringLiteral("[\\p{L}\\p{N}]+"));
    const QString first = firstWord.match(query).captured(0);
    while (q.next()) {
        if (isCancelled && isCancelled())
            return {};
        const QString rawSnippet = q.value(2).toString();
        const QString body = q.value(3).toString();
        qint64 offset = first.isEmpty() ? 0 : body.indexOf(first, 0, Qt::CaseInsensitive);
        if (offset < 0) {
            const qsizetype a = rawSnippet.indexOf(QStringLiteral("‹"));
            const qsizetype b = rawSnippet.indexOf(QStringLiteral("›"));
            offset = a >= 0 && b > a
                         ? qMax<qint64>(0, body.indexOf(rawSnippet.mid(a + 1, b - a - 1), 0, Qt::CaseInsensitive))
                         : 0;
        }
        results.append({q.value(0).toInt(), q.value(1).toInt(), offset, rawSnippet.simplified()});
    }
    return results;
}

QString readPassageFromIndex(const QSqlDatabase &indexDb, int bookId, int chapter, qint64 start, qint64 end) {
    if (!indexDb.isOpen() || end <= start)
        return {};
    {
        QSqlQuery fast(indexDb);
        if (fast.prepare(QStringLiteral(
                "SELECT substr(c.body, ?, ?) FROM chapter_rows r "
                "JOIN chapter_text c ON c.rowid = r.fts_rowid "
                "WHERE r.book = ? AND r.chapter = ? LIMIT 1"))) {
            fast.addBindValue(start + 1);
            fast.addBindValue(end - start);
            fast.addBindValue(bookId);
            fast.addBindValue(chapter);
            if (fast.exec() && fast.next())
                return fast.value(0).toString().simplified();
        }
    }
    QSqlQuery q(indexDb);
    if (q.prepare(QStringLiteral(
            "SELECT substr(body, ?, ?) FROM chapter_text WHERE book = ? AND chapter = ? LIMIT 1"))) {
        q.addBindValue(start + 1);
        q.addBindValue(end - start);
        q.addBindValue(bookId);
        q.addBindValue(chapter);
        if (q.exec() && q.next())
            return q.value(0).toString().simplified();
    }
    return {};
}

QString readChapterBodyFromIndex(const QSqlDatabase &indexDb, int bookId, int chapter) {
    if (!indexDb.isOpen())
        return {};
    {
        QSqlQuery fast(indexDb);
        if (fast.prepare(QStringLiteral(
                "SELECT c.body FROM chapter_rows r "
                "JOIN chapter_text c ON c.rowid = r.fts_rowid "
                "WHERE r.book = ? AND r.chapter = ? LIMIT 1"))) {
            fast.addBindValue(bookId);
            fast.addBindValue(chapter);
            if (fast.exec() && fast.next())
                return fast.value(0).toString();
        }
    }
    QSqlQuery q(indexDb);
    if (q.prepare(QStringLiteral("SELECT body FROM chapter_text WHERE book = ? AND chapter = ? LIMIT 1"))) {
        q.addBindValue(bookId);
        q.addBindValue(chapter);
        if (q.exec() && q.next())
            return q.value(0).toString();
    }
    return {};
}

QHash<int, QPair<qint64, QString>> readIndexedMap(const QSqlDatabase &indexDb) {
    QHash<int, QPair<qint64, QString>> indexed;
    if (!indexDb.isOpen())
        return indexed;
    QSqlQuery q(indexDb);
    if (q.exec(QStringLiteral("SELECT book, mtime, path FROM indexed"))) {
        while (q.next())
            indexed.insert(q.value(0).toInt(), {q.value(1).toLongLong(), q.value(2).toString()});
    }
    return indexed;
}

bool databaseHasPassageVectors(const QSqlDatabase &db) {
    if (!db.isOpen())
        return false;
    QSqlQuery q(db);
    if (!q.exec(QStringLiteral("SELECT 1 FROM sqlite_master WHERE type='table' AND name='passage_vectors'")) ||
        !q.next())
        return false;
    QSqlQuery c(db);
    return c.exec(QStringLiteral("SELECT 1 FROM passage_vectors LIMIT 1")) && c.next();
}

QString cleanSnippet(QString snippet) {
    snippet.remove(QChar(0x2039));  // ‹
    snippet.remove(QChar(0x203A));  // ›
    return snippet.simplified();
}

QStringList significantQueryTerms(const QString &query) {
    static const QSet<QString> stop = {
        QStringLiteral("a"),     QStringLiteral("an"),    QStringLiteral("and"),   QStringLiteral("are"),
        QStringLiteral("as"),    QStringLiteral("at"),    QStringLiteral("be"),    QStringLiteral("but"),
        QStringLiteral("by"),    QStringLiteral("did"),   QStringLiteral("do"),    QStringLiteral("does"),
        QStringLiteral("for"),   QStringLiteral("from"),  QStringLiteral("had"),   QStringLiteral("has"),
        QStringLiteral("have"),  QStringLiteral("he"),    QStringLiteral("her"),   QStringLiteral("him"),
        QStringLiteral("his"),   QStringLiteral("how"),   QStringLiteral("if"),    QStringLiteral("in"),
        QStringLiteral("into"),  QStringLiteral("is"),    QStringLiteral("it"),    QStringLiteral("me"),
        QStringLiteral("my"),    QStringLiteral("no"),    QStringLiteral("not"),   QStringLiteral("of"),
        QStringLiteral("on"),    QStringLiteral("or"),    QStringLiteral("she"),   QStringLiteral("so"),
        QStringLiteral("that"),  QStringLiteral("the"),   QStringLiteral("their"), QStringLiteral("there"),
        QStringLiteral("they"),  QStringLiteral("this"),  QStringLiteral("to"),    QStringLiteral("up"),
        QStringLiteral("us"),    QStringLiteral("was"),   QStringLiteral("we"),    QStringLiteral("were"),
        QStringLiteral("what"),  QStringLiteral("when"),  QStringLiteral("where"), QStringLiteral("which"),
        QStringLiteral("who"),   QStringLiteral("why"),   QStringLiteral("with"),  QStringLiteral("you"),
        QStringLiteral("about"),
    };
    static const QRegularExpression wordRe(QStringLiteral("[\\p{L}\\p{N}][\\p{L}\\p{N}\\p{M}'’]*"));
    QStringList all;
    QStringList kept;
    auto it = wordRe.globalMatch(query.toLower());
    while (it.hasNext()) {
        const QString w = it.next().captured(0);
        if (!all.contains(w))
            all.append(w);
        if (w.size() >= 2 && !stop.contains(w) && !kept.contains(w))
            kept.append(w);
    }
    return kept.isEmpty() ? all : kept;
}

QString epubChapterTitle(const EpubBook &epub, int spineIndex) {
    QString best;
    for (const EpubTocEntry &entry : epub.toc()) {
        if (entry.spine == spineIndex && !entry.title.isEmpty())
            return entry.title;
        if (entry.spine >= 0 && entry.spine < spineIndex && !entry.title.isEmpty())
            best = entry.title;
    }
    return best;
}

QString pdfSectionTitle(const PdfBook &pdf, int pageIndex) {
    QString best;
    int bestPage = -1;
    for (const PdfOutlineEntry &entry : pdf.outline()) {
        if (entry.page <= pageIndex && entry.page >= bestPage && !entry.title.isEmpty()) {
            best = entry.title;
            bestPage = entry.page;
        }
    }
    return best;
}

QString extractChapterText(const BookRecord &rec, int chapter) {
    if (!rec.visible() || rec.path.isEmpty() || chapter < 0)
        return {};
    if (rec.format.compare(QLatin1String("pdf"), Qt::CaseInsensitive) == 0) {
        PdfBook pdf(rec.path);
        if (pdf.open() && chapter < pdf.pageCount())
            return pdf.pageText(chapter);
        return {};
    }
    EpubBook epub(rec.path);
    if (epub.open() && !epub.isDrmProtected() && chapter < int(epub.spine().size()))
        return epub.chapterText(chapter);
    return {};
}

QString extractBookPassage(const BookRecord &rec, int chapter, qint64 start, qint64 end) {
    const QString full = extractChapterText(rec, chapter);
    if (full.isEmpty())
        return {};
    const qsizetype s = std::clamp<qsizetype>(qsizetype(start), 0, full.size());
    const qsizetype len = end > start ? qMin<qsizetype>(qsizetype(end - start), full.size() - s)
                                      : qMin<qsizetype>(1100, full.size() - s);
    return full.mid(s, len).trimmed();
}

QList<QPair<int, int>> findCandidateChapters(const QSqlDatabase &indexDb, const QString &query, int limit, int bookId,
                                             const QSet<int> &allowedBooks) {
    QList<QPair<int, int>> candidates;
    if (!indexDb.isOpen() || allowedBooks.isEmpty())
        return candidates;
    QSet<QPair<int, int>> seen;
    auto add = [&](int bId, int ch) {
        if (!allowedBooks.contains(bId) || seen.contains({bId, ch}))
            return;
        seen.insert({bId, ch});
        candidates.append({bId, ch});
    };
    const int ftsLimit = qMin(60, qMax(24, limit * 4));
    for (const FtsHit &h : searchFts(indexDb, query, ftsLimit, bookId))
        add(h.bookId, h.chapter);
    if (candidates.size() < qMax(limit, 8)) {
        const QStringList terms = significantQueryTerms(query);
        if (terms.size() > 1) {
            for (const FtsHit &h : searchFts(indexDb, terms.join(QLatin1Char(' ')), ftsLimit, bookId))
                add(h.bookId, h.chapter);
        }
        if (candidates.size() < qMax(limit, 8)) {
            for (const QString &term : terms) {
                for (const FtsHit &h : searchFts(indexDb, term, qMin(20, ftsLimit), bookId))
                    add(h.bookId, h.chapter);
                if (candidates.size() >= 32)
                    break;
            }
        }
    }
    return candidates;
}

void readBookChapters(const QSqlDatabase &indexDb, bool indexReady,
                      const QHash<int, QPair<qint64, QString>> &indexedMap, const BookRecord &rec,
                      const QList<int> &chaptersToRead,
                      const std::function<void(int chapter, const QString &text)> &emitChapter) {
    if (!rec.visible() || rec.path.isEmpty() || !emitChapter)
        return;
    const auto found = indexedMap.constFind(rec.id);
    const bool fresh = (found != indexedMap.cend() && found->first == rec.mtime && found->second == rec.path);
    QList<int> remaining;
    if (!chaptersToRead.isEmpty() && indexReady && fresh) {
        for (int ch : chaptersToRead) {
            const QString body = readChapterBodyFromIndex(indexDb, rec.id, ch);
            if (!body.isEmpty())
                emitChapter(ch, body);
            else
                remaining.append(ch);
        }
        if (remaining.isEmpty())
            return;
    } else {
        remaining = chaptersToRead;
    }
    if (!QFileInfo::exists(rec.path))
        return;
    if (rec.format.compare(QLatin1String("pdf"), Qt::CaseInsensitive) == 0) {
        PdfBook pdf(rec.path);
        if (!pdf.open())
            return;
        const int total = pdf.pageCount();
        if (remaining.isEmpty()) {
            for (int p = 0; p < qMin(total, 80); ++p)
                emitChapter(p, pdf.pageText(p));
        } else {
            for (int p : std::as_const(remaining))
                if (p >= 0 && p < total)
                    emitChapter(p, pdf.pageText(p));
        }
    } else {
        EpubBook epub(rec.path);
        if (!epub.open() || epub.isDrmProtected())
            return;
        const int total = int(epub.spine().size());
        if (remaining.isEmpty()) {
            for (int ch = 0; ch < qMin(total, 80); ++ch)
                emitChapter(ch, epub.chapterText(ch));
        } else {
            for (int ch : std::as_const(remaining))
                if (ch >= 0 && ch < total)
                    emitChapter(ch, epub.chapterText(ch));
        }
    }
}

QList<BookRecord> matchBooks(const QList<BookRecord> &visibleBooks, const QString &selector,
                             const std::function<BookRecord(int)> &lookupById) {
    const QString wanted = selector.trimmed();
    if (wanted.isEmpty())
        return {};
    bool okId = false;
    const int numericId = wanted.toInt(&okId);
    if (okId && numericId > 0 && lookupById) {
        const BookRecord rec = lookupById(numericId);
        if (rec.visible())
            return {rec};
    }
    const QFileInfo fi(wanted);
    if (fi.isFile()) {
        const QString canonical = fi.canonicalFilePath().isEmpty() ? fi.absoluteFilePath() : fi.canonicalFilePath();
        for (const BookRecord &book : visibleBooks) {
            const QFileInfo bookInfo(book.path);
            const QString bookCanonical =
                bookInfo.canonicalFilePath().isEmpty() ? bookInfo.absoluteFilePath() : bookInfo.canonicalFilePath();
            if (bookCanonical == canonical)
                return {book};
        }
    }
    QList<BookRecord> found;
    for (const BookRecord &book : visibleBooks) {
        if ((book.title + QLatin1Char(' ') + book.author).contains(wanted, Qt::CaseInsensitive))
            found.append(book);
    }
    std::sort(found.begin(), found.end(), [](const BookRecord &a, const BookRecord &b) {
        return a.sortTitle.localeAwareCompare(b.sortTitle) < 0;
    });
    return found;
}

QVariantList searchUnindexedBooksLexical(const QList<BookRecord> &candidateBooks,
                                         const QHash<int, QPair<qint64, QString>> &indexedMap, const QString &query,
                                         int limit) {
    QVariantList out;
    if (candidateBooks.isEmpty() || limit <= 0)
        return out;
    static const QRegularExpression wordRe(QStringLiteral("[\\p{L}\\p{N}][\\p{L}\\p{N}\\p{M}'’]*"));
    QStringList terms;
    auto it = wordRe.globalMatch(query);
    while (it.hasNext()) {
        const QString t = it.next().captured(0);
        if (!t.isEmpty() && !terms.contains(t, Qt::CaseInsensitive))
            terms.append(t);
    }
    if (terms.isEmpty())
        return out;

    auto isIndexedFresh = [&indexedMap](const BookRecord &r) {
        const auto found = indexedMap.constFind(r.id);
        return found != indexedMap.cend() && found->first == r.mtime && found->second == r.path;
    };

    QList<BookRecord> toScan;
    for (const BookRecord &rec : candidateBooks) {
        if (!rec.visible() || rec.path.isEmpty() || !QFileInfo::exists(rec.path) || isIndexedFresh(rec))
            continue;
        toScan.append(rec);
    }

    QElapsedTimer budget;
    budget.start();
    int booksScanned = 0;
    constexpr int kMaxFallbackBooks = 25;
    constexpr qint64 kMaxFallbackMs = 3000;

    auto scanChapter = [&](int bId, int ch, const QString &text) {
        if (text.isEmpty() || out.size() >= limit)
            return;
        qsizetype firstPos = -1;
        qsizetype firstLen = 0;
        for (const QString &term : terms) {
            const qsizetype pos = text.indexOf(term, 0, Qt::CaseInsensitive);
            if (pos < 0)
                return;
            if (firstPos < 0 || pos < firstPos) {
                firstPos = pos;
                firstLen = term.size();
            }
        }
        out.append(QVariantMap{{QStringLiteral("bookId"), bId},
                               {QStringLiteral("chapter"), ch},
                               {QStringLiteral("offset"), double(qMax<qsizetype>(0, firstPos))},
                               {QStringLiteral("snippet"), makeLexicalSnippet(text, qMax<qsizetype>(0, firstPos), firstLen)}});
    };

    for (const BookRecord &rec : std::as_const(toScan)) {
        if (out.size() >= limit || booksScanned >= kMaxFallbackBooks || budget.elapsed() >= kMaxFallbackMs)
            break;
        ++booksScanned;
        if (rec.format.compare(QLatin1String("pdf"), Qt::CaseInsensitive) == 0) {
            PdfBook pdf(rec.path);
            if (!pdf.open())
                continue;
            const int pages = qMin(pdf.pageCount(), 500);
            for (int p = 0; p < pages && out.size() < limit && budget.elapsed() < kMaxFallbackMs; ++p)
                scanChapter(rec.id, p, pdf.pageText(p));
        } else {
            EpubBook epub(rec.path);
            if (!epub.open() || epub.isDrmProtected())
                continue;
            const int chapters = qMin(int(epub.spine().size()), 500);
            for (int ch = 0; ch < chapters && out.size() < limit && budget.elapsed() < kMaxFallbackMs; ++ch)
                scanChapter(rec.id, ch, epub.chapterText(ch));
        }
    }
    return out;
}

QJsonObject buildBookOutline(const BookRecord &rec, const QVariantList &collections, QString *errorOut) {
    if (!rec.visible()) {
        if (errorOut)
            *errorOut = QStringLiteral("Book %1 not found in the library.").arg(rec.id);
        return {};
    }
    if (!QFileInfo::exists(rec.path)) {
        if (errorOut)
            *errorOut = QStringLiteral("Book file is missing on disk: %1").arg(rec.path);
        return {};
    }

    QJsonObject out{
        {QStringLiteral("book_id"), rec.id},
        {QStringLiteral("id"), rec.id},
        {QStringLiteral("title"), rec.title},
        {QStringLiteral("author"), rec.author},
        {QStringLiteral("format"), rec.format},
        {QStringLiteral("progress"), rec.progress},
        {QStringLiteral("pages"), rec.pages},
        {QStringLiteral("chapters"), rec.chapters},
        {QStringLiteral("collections"), collectionNamesFromList(collections)},
        {QStringLiteral("filePath"), rec.path},
    };
    if (!rec.editor.isEmpty())
        out.insert(QStringLiteral("editor"), rec.editor);
    if (!rec.publisher.isEmpty())
        out.insert(QStringLiteral("publisher"), rec.publisher);
    if (rec.year > 0)
        out.insert(QStringLiteral("year"), rec.year);
    if (!rec.language.isEmpty())
        out.insert(QStringLiteral("language"), rec.language);
    if (!rec.series.isEmpty())
        out.insert(QStringLiteral("series"), rec.series);
    if (!rec.description.isEmpty())
        out.insert(QStringLiteral("description"), rec.description);

    QJsonArray toc;
    QJsonArray pageMap;

    if (rec.format.compare(QLatin1String("pdf"), Qt::CaseInsensitive) == 0) {
        PdfBook pdf(rec.path);
        if (!pdf.open()) {
            if (errorOut)
                *errorOut = pdf.errorString();
            return {};
        }
        const int pageCount = pdf.pageCount();
        out.insert(QStringLiteral("pages"), pageCount);
        const QList<PdfOutlineEntry> outline = pdf.outline();
        out.insert(QStringLiteral("chapters"), int(outline.size()));
        for (const PdfOutlineEntry &entry : outline) {
            toc.append(QJsonObject{
                {QStringLiteral("title"), entry.title},
                {QStringLiteral("depth"), entry.depth},
                {QStringLiteral("page"), entry.page + 1},
            });
        }
        constexpr int kMaxPageMap = 500;
        bool hasCustomLabels = false;
        for (int p = 0; p < qMin(pageCount, kMaxPageMap); ++p) {
            const QString label = pdf.pageLabel(p).trimmed();
            if (!label.isEmpty() && label != QString::number(p + 1)) {
                hasCustomLabels = true;
                break;
            }
        }
        if (hasCustomLabels) {
            for (int p = 0; p < qMin(pageCount, kMaxPageMap); ++p) {
                const QString label = pdf.pageLabel(p).trimmed();
                if (!label.isEmpty())
                    pageMap.append(QJsonObject{{QStringLiteral("page"), p + 1}, {QStringLiteral("label"), label}});
            }
        }
    } else {
        EpubBook epub(rec.path);
        if (!epub.open()) {
            if (errorOut)
                *errorOut = epub.errorString();
            return {};
        }
        if (epub.isDrmProtected()) {
            if (errorOut)
                *errorOut = QStringLiteral("This book is protected by DRM.");
            return {};
        }
        const int spineCount = int(epub.spine().size());
        out.insert(QStringLiteral("chapters"), spineCount);
        if (!epub.pageList().isEmpty())
            out.insert(QStringLiteral("pages"), int(epub.pageList().size()));

        QHash<int, QString> spineTitle;
        for (const EpubTocEntry &entry : epub.toc()) {
            toc.append(QJsonObject{
                {QStringLiteral("title"), entry.title},
                {QStringLiteral("depth"), entry.depth},
                {QStringLiteral("chapter"), entry.spine},
            });
            if (entry.spine >= 0 && !entry.title.isEmpty() && !spineTitle.contains(entry.spine))
                spineTitle.insert(entry.spine, entry.title);
        }

        QJsonArray spineJson;
        for (int i = 0; i < spineCount; ++i) {
            const EpubSpineItem &item = epub.spine()[i];
            QJsonObject entry{
                {QStringLiteral("chapter"), i},
                {QStringLiteral("linear"), item.linear},
            };
            if (spineTitle.contains(i))
                entry.insert(QStringLiteral("title"), spineTitle.value(i));
            spineJson.append(entry);
        }
        out.insert(QStringLiteral("spine"), spineJson);

        constexpr int kMaxPageMap = 2000;
        const auto &pageList = epub.pageList();
        for (int i = 0; i < qMin(int(pageList.size()), kMaxPageMap); ++i) {
            const EpubPageTarget &pt = pageList[i];
            pageMap.append(QJsonObject{
                {QStringLiteral("label"), pt.label},
                {QStringLiteral("chapter"), pt.spine},
            });
        }
    }

    out.insert(QStringLiteral("toc"), toc);
    if (!pageMap.isEmpty())
        out.insert(QStringLiteral("page_map"), pageMap);
    return out;
}

QJsonObject PassageExcerpt::toJson() const {
    return QJsonObject{
        {QStringLiteral("book_id"), book.id},
        {QStringLiteral("title"), book.title},
        {QStringLiteral("author"), book.author},
        {QStringLiteral("format"), book.format},
        {QStringLiteral("chapter"), chapter},
        {QStringLiteral("chapter_title"), chapterTitle},
        {QStringLiteral("page"), page > 0 ? QJsonValue(page) : QJsonValue(QJsonValue::Null)},
        {QStringLiteral("page_end"), pageEnd > 0 ? QJsonValue(pageEnd) : QJsonValue(QJsonValue::Null)},
        {QStringLiteral("offset"), double(offset)},
        {QStringLiteral("total_chars"), double(totalChars)},
        {QStringLiteral("truncated"), truncated},
        {QStringLiteral("citation"), citation},
        {QStringLiteral("text"), text},
    };
}

PassageExcerpt readBookPassage(const BookRecord &rec, const PassageRequest &req, int minMaxChars, int hardCapMaxChars) {
    PassageExcerpt res;
    if (!rec.visible()) {
        res.error = QStringLiteral("Book %1 not found in the library.").arg(req.bookId);
        return res;
    }
    if (!QFileInfo::exists(rec.path)) {
        res.error = QStringLiteral("Book file is missing on disk: %1").arg(rec.path);
        return res;
    }

    const int maxChars = qBound(minMaxChars, req.maxChars, hardCapMaxChars);
    const int offsetArg = qMax(0, req.offset);
    const bool isPdf = rec.format.compare(QLatin1String("pdf"), Qt::CaseInsensitive) == 0;

    QString rawText;
    QString citationLocation;
    QString sectionTitle;
    int resolvedChapter = 0;
    int resolvedPage = 0;
    int resolvedPageEnd = 0;

    if (isPdf) {
        PdfBook pdf(rec.path);
        if (!pdf.open()) {
            res.error = pdf.errorString();
            return res;
        }
        const int totalPages = pdf.pageCount();
        if (totalPages <= 0) {
            res.error = QStringLiteral("This PDF has no pages.");
            return res;
        }

        int startPage = 1;
        if (req.hasPage)
            startPage = req.page;
        else if (req.hasChapter)
            startPage = req.chapter + 1;

        if (startPage < 1 || startPage > totalPages) {
            res.error = QStringLiteral("Page %1 is out of range (valid pages: 1–%2).").arg(startPage).arg(totalPages);
            return res;
        }

        int endPage = req.hasPageEnd ? req.pageEnd : startPage;
        if (endPage < startPage) {
            res.error = QStringLiteral("'page_end' (%1) must be >= starting page (%2).").arg(endPage).arg(startPage);
            return res;
        }
        endPage = qMin(endPage, totalPages);
        endPage = qMin(endPage, startPage + 49);

        resolvedChapter = startPage - 1;
        resolvedPage = startPage;
        resolvedPageEnd = endPage;
        sectionTitle = pdfSectionTitle(pdf, startPage - 1);

        QStringList pieces;
        qsizetype accumulated = 0;
        const qsizetype stopCollectingAt = qsizetype(offsetArg) + qsizetype(maxChars) + 256;
        for (int p = startPage; p <= endPage; ++p) {
            const QString pageText = pdf.pageText(p - 1);
            if (endPage > startPage) {
                const QString label = pdf.pageLabel(p - 1).trimmed();
                const QString header = (!label.isEmpty() && label != QString::number(p))
                                           ? QStringLiteral("--- Page %1 (%2) ---\n").arg(QString::number(p), label)
                                           : QStringLiteral("--- Page %1 ---\n").arg(p);
                pieces.append(header + pageText);
                accumulated += header.size() + pageText.size() + 2;
            } else {
                pieces.append(pageText);
                accumulated += pageText.size();
            }
            if (accumulated >= stopCollectingAt) {
                resolvedPageEnd = p;
                break;
            }
        }
        rawText = pieces.join(QStringLiteral("\n\n"));

        const QString printedLabel = pdf.pageLabel(startPage - 1).trimmed();
        if (resolvedPageEnd > startPage) {
            citationLocation = QStringLiteral("pages %1–%2 of %3").arg(startPage).arg(resolvedPageEnd).arg(totalPages);
        } else if (!printedLabel.isEmpty() && printedLabel != QString::number(startPage)) {
            citationLocation = QStringLiteral("page %1 (printed %2) of %3")
                                   .arg(QString::number(startPage), printedLabel, QString::number(totalPages));
        } else {
            citationLocation = QStringLiteral("page %1 of %2").arg(startPage).arg(totalPages);
        }
        if (!sectionTitle.isEmpty())
            citationLocation += QStringLiteral(" · ") + sectionTitle;
    } else {
        EpubBook epub(rec.path);
        if (!epub.open()) {
            res.error = epub.errorString();
            return res;
        }
        if (epub.isDrmProtected()) {
            res.error = QStringLiteral("This book is protected by DRM.");
            return res;
        }
        const int spineCount = int(epub.spine().size());
        if (spineCount <= 0) {
            res.error = QStringLiteral("This EPUB has no readable chapters.");
            return res;
        }

        int spineIdx = 0;
        if (req.hasChapter) {
            spineIdx = req.chapter;
        } else if (req.hasPage) {
            int matchedSpine = -1;
            const QString targetLabel = QString::number(req.page);
            for (const EpubPageTarget &pt : epub.pageList()) {
                if (pt.label.trimmed() == targetLabel && pt.spine >= 0) {
                    matchedSpine = pt.spine;
                    break;
                }
            }
            if (matchedSpine >= 0) {
                spineIdx = matchedSpine;
                resolvedPage = req.page;
            } else if (req.page >= 1 && req.page <= spineCount) {
                spineIdx = req.page - 1;
            } else {
                res.error = QStringLiteral("Page %1 could not be mapped to a chapter in this EPUB (chapters: 0–%2).")
                                .arg(req.page)
                                .arg(spineCount - 1);
                return res;
            }
        }

        if (spineIdx < 0 || spineIdx >= spineCount) {
            res.error = QStringLiteral("Chapter %1 is out of range (valid chapters: 0–%2).")
                            .arg(spineIdx)
                            .arg(spineCount - 1);
            return res;
        }

        resolvedChapter = spineIdx;
        sectionTitle = epubChapterTitle(epub, spineIdx);
        rawText = epub.chapterText(spineIdx);

        citationLocation = QStringLiteral("chapter %1/%2").arg(spineIdx).arg(spineCount - 1);
        if (resolvedPage > 0)
            citationLocation += QStringLiteral(" (print p. %1)").arg(resolvedPage);
        if (!sectionTitle.isEmpty())
            citationLocation += QStringLiteral(" · ") + sectionTitle;
    }

    const qsizetype totalChars = rawText.size();
    const qsizetype clampedOffset = std::clamp<qsizetype>(qsizetype(offsetArg), 0, totalChars);
    const QString slice = rawText.mid(clampedOffset, maxChars);
    const bool truncated = (clampedOffset + slice.size()) < totalChars;

    const QString authorPart = rec.author.isEmpty() ? QString() : QStringLiteral(" — ") + rec.author;
    const QString citation = QStringLiteral("[Citation: %1%2 | book_id=%3 | %4]")
                                 .arg(rec.title, authorPart, QString::number(rec.id), citationLocation);

    res.ok = true;
    res.book = rec;
    res.chapter = resolvedChapter;
    res.chapterTitle = sectionTitle;
    res.page = resolvedPage;
    res.pageEnd = resolvedPageEnd;
    res.offset = clampedOffset;
    res.totalChars = totalChars;
    res.truncated = truncated;
    res.citation = citation;
    res.text = slice;
    return res;
}

QList<AnnotationRow> loadVisibleAnnotations(const QSqlDatabase &db, int scopeBookId,
                                            const std::function<bool()> &isCancelled) {
    QList<AnnotationRow> rows;
    if (!db.isOpen())
        return rows;

    bool hasOverrides = false;
    bool hasUuid = false;
    bool hasPrefix = false;
    bool hasSuffix = false;
    LibrarySchema::hasTable(db, QStringLiteral("book_overrides"), &hasOverrides);
    LibrarySchema::hasColumn(db, QStringLiteral("annotations"), QStringLiteral("uuid"), &hasUuid);
    LibrarySchema::hasColumn(db, QStringLiteral("annotations"), QStringLiteral("prefix"), &hasPrefix);
    LibrarySchema::hasColumn(db, QStringLiteral("annotations"), QStringLiteral("suffix"), &hasSuffix);

    QString sql = QStringLiteral(
                      "SELECT a.id, a.book_id, %1, a.kind, a.chapter, a.start, a.finish, a.text, a.note, "
                      "a.color, a.label, %2, %3, a.created_at, a.updated_at, %4, %5, b.format "
                      "FROM annotations a "
                      "JOIN books b ON b.id = a.book_id %6 "
                      "WHERE b.hidden = 0 AND b.missing = 0")
                      .arg(hasUuid ? QStringLiteral("a.uuid") : QStringLiteral("''"),
                           hasPrefix ? QStringLiteral("a.prefix") : QStringLiteral("''"),
                           hasSuffix ? QStringLiteral("a.suffix") : QStringLiteral("''"),
                           hasOverrides ? QStringLiteral("COALESCE(o.title, b.title)") : QStringLiteral("b.title"),
                           hasOverrides ? QStringLiteral("COALESCE(o.author, b.author)") : QStringLiteral("b.author"),
                           hasOverrides ? QStringLiteral("LEFT JOIN book_overrides o ON o.book_id = b.id") : QString());
    if (scopeBookId > 0)
        sql += QStringLiteral(" AND a.book_id = ?");
    sql += QStringLiteral(" ORDER BY a.updated_at DESC, a.id DESC");

    QSqlQuery q(db);
    if (!q.prepare(sql))
        return rows;
    if (scopeBookId > 0)
        q.addBindValue(scopeBookId);
    if (!q.exec())
        return rows;

    int rowNum = 0;
    while (q.next()) {
        if ((++rowNum & 63) == 0 && isCancelled && isCancelled())
            return {};
        AnnotationRow r;
        r.id = q.value(0).toInt();
        r.bookId = q.value(1).toInt();
        r.uuid = q.value(2).toString();
        r.kind = q.value(3).toString();
        r.chapter = q.value(4).toInt();
        r.start = q.value(5).toLongLong();
        r.end = q.value(6).toLongLong();
        r.quote = q.value(7).toString();
        r.note = q.value(8).toString();
        r.color = q.value(9).toString();
        r.label = q.value(10).toString();
        r.prefix = q.value(11).toString();
        r.suffix = q.value(12).toString();
        r.createdAt = q.value(13).toLongLong();
        r.updatedAt = q.value(14).toLongLong();
        r.bookTitle = q.value(15).toString();
        r.bookAuthor = q.value(16).toString();
        r.bookFormat = q.value(17).toString();
        rows.append(std::move(r));
    }
    return rows;
}

QList<AnnotationRow> searchAnnotations(const QSqlDatabase &db, const QString &query, int limit, int scopeBookId,
                                       int currentBookId, QHash<int, NormalizedMarkCacheEntry> *cache,
                                       const std::function<bool()> &isCancelled) {
    QList<AnnotationRow> out;
    if (!db.isOpen() || limit <= 0)
        return out;

    const QString trimmed = query.trimmed();
    const QStringList tokens = WorksModel::searchable(trimmed).split(QLatin1Char(' '), Qt::SkipEmptyParts);
    QList<AnnotationRow> rows = loadVisibleAnnotations(db, scopeBookId, isCancelled);
    if (isCancelled && isCancelled())
        return {};

    QSet<int> seenIds;
    QList<AnnotationRow> hits;
    int idx = 0;
    for (AnnotationRow &r : rows) {
        if ((++idx & 63) == 0 && isCancelled && isCancelled())
            return {};
        int score = (r.bookId == currentBookId && currentBookId > 0) ? 20 : 0;
        if (!tokens.isEmpty()) {
            QString hayNote, hayText, hayMeta;
            const QString *hayNotePtr = &hayNote;
            const QString *hayTextPtr = &hayText;
            const QString *hayMetaPtr = &hayMeta;
            if (cache) {
                seenIds.insert(r.id);
                auto it = cache->find(r.id);
                if (it == cache->end() || it->updatedAt != r.updatedAt || it->rawNote != r.note ||
                    it->rawQuote != r.quote || it->rawLabel != r.label || it->rawBookTitle != r.bookTitle ||
                    it->rawBookAuthor != r.bookAuthor) {
                    NormalizedMarkCacheEntry entry;
                    entry.updatedAt = r.updatedAt;
                    entry.rawNote = r.note;
                    entry.rawQuote = r.quote;
                    entry.rawLabel = r.label;
                    entry.rawBookTitle = r.bookTitle;
                    entry.rawBookAuthor = r.bookAuthor;
                    entry.hayNote = r.note.isEmpty() ? QString() : WorksModel::searchable(r.note);
                    entry.hayText = r.quote.isEmpty() ? QString() : WorksModel::searchable(r.quote);
                    entry.hayMeta = WorksModel::searchable(r.label + QLatin1Char(' ') + r.bookTitle + QLatin1Char(' ') +
                                                           r.bookAuthor);
                    it = cache->insert(r.id, std::move(entry));
                }
                hayNotePtr = &it->hayNote;
                hayTextPtr = &it->hayText;
                hayMetaPtr = &it->hayMeta;
            } else {
                hayNote = r.note.isEmpty() ? QString() : WorksModel::searchable(r.note);
                hayText = r.quote.isEmpty() ? QString() : WorksModel::searchable(r.quote);
                hayMeta = WorksModel::searchable(r.label + QLatin1Char(' ') + r.bookTitle + QLatin1Char(' ') +
                                                 r.bookAuthor);
            }
            bool ok = true;
            for (const QString &tok : tokens) {
                const bool inNote = !hayNotePtr->isEmpty() && hayNotePtr->contains(tok);
                const bool inText = !hayTextPtr->isEmpty() && hayTextPtr->contains(tok);
                const bool inMeta = !hayMetaPtr->isEmpty() && hayMetaPtr->contains(tok);
                if (!inNote && !inText && !inMeta) {
                    ok = false;
                    break;
                }
                if (inNote)
                    score += 30;
                if (inText)
                    score += 20;
                if (inMeta)
                    score += 10;
            }
            if (!ok)
                continue;
            if (!trimmed.isEmpty()) {
                if (r.note.contains(trimmed, Qt::CaseInsensitive))
                    score += 40;
                if (r.quote.contains(trimmed, Qt::CaseInsensitive))
                    score += 30;
            }
        }
        r.score = score;
        hits.append(std::move(r));
        if (tokens.isEmpty() && hits.size() >= limit)
            break;
    }

    if (cache && !tokens.isEmpty() && scopeBookId <= 0 && cache->size() > seenIds.size()) {
        for (auto it = cache->begin(); it != cache->end();)
            it = seenIds.contains(it.key()) ? std::next(it) : cache->erase(it);
    }

    if (!tokens.isEmpty()) {
        std::sort(hits.begin(), hits.end(), [](const AnnotationRow &a, const AnnotationRow &b) {
            return a.score != b.score ? a.score > b.score : a.updatedAt > b.updatedAt;
        });
    }
    const int take = qMin(limit, int(hits.size()));
    out.reserve(take);
    for (int i = 0; i < take; ++i)
        out.append(std::move(hits[i]));
    return out;
}

QList<AnnotationRow> listBookAnnotations(const QSqlDatabase &db, const BookRecord &book, const QString &query,
                                         int limit) {
    QList<AnnotationRow> out;
    if (!db.isOpen() || book.id <= 0 || limit <= 0)
        return out;

    const QStringList tokens = WorksModel::searchable(query).split(QLatin1Char(' '), Qt::SkipEmptyParts);
    bool hasUuid = false;
    bool hasPrefix = false;
    bool hasSuffix = false;
    LibrarySchema::hasColumn(db, QStringLiteral("annotations"), QStringLiteral("uuid"), &hasUuid);
    LibrarySchema::hasColumn(db, QStringLiteral("annotations"), QStringLiteral("prefix"), &hasPrefix);
    LibrarySchema::hasColumn(db, QStringLiteral("annotations"), QStringLiteral("suffix"), &hasSuffix);

    QSqlQuery sql(db);
    sql.prepare(QStringLiteral(
                    "SELECT id, %1, kind, chapter, start, finish, text, note, color, label, %2, %3, created_at, updated_at "
                    "FROM annotations WHERE book_id = ? ORDER BY chapter ASC, start ASC, id ASC")
                    .arg(hasUuid ? QStringLiteral("uuid") : QStringLiteral("''"),
                         hasPrefix ? QStringLiteral("prefix") : QStringLiteral("''"),
                         hasSuffix ? QStringLiteral("suffix") : QStringLiteral("''")));
    sql.addBindValue(book.id);
    if (!sql.exec())
        return out;

    while (sql.next() && out.size() < limit) {
        const QString quote = sql.value(6).toString();
        const QString note = sql.value(7).toString();
        const QString label = sql.value(9).toString();
        if (!tokens.isEmpty()) {
            const QString hay = WorksModel::searchable(quote + QLatin1Char(' ') + note + QLatin1Char(' ') + label +
                                                       QLatin1Char(' ') + book.title + QLatin1Char(' ') + book.author);
            bool ok = true;
            for (const QString &tok : tokens) {
                if (!hay.contains(tok)) {
                    ok = false;
                    break;
                }
            }
            if (!ok)
                continue;
        }
        AnnotationRow r;
        r.id = sql.value(0).toInt();
        r.bookId = book.id;
        r.uuid = sql.value(1).toString();
        r.bookTitle = book.title;
        r.bookAuthor = book.author;
        r.bookFormat = book.format;
        r.kind = sql.value(2).toString();
        r.chapter = sql.value(3).toInt();
        r.start = sql.value(4).toLongLong();
        r.end = sql.value(5).toLongLong();
        r.quote = quote;
        r.note = note;
        r.color = sql.value(8).toString();
        r.label = label;
        r.prefix = sql.value(10).toString();
        r.suffix = sql.value(11).toString();
        r.createdAt = sql.value(12).toLongLong();
        r.updatedAt = sql.value(13).toLongLong();
        out.append(std::move(r));
    }
    return out;
}

QString formatBlockquote(const QString &raw) {
    QString quote = raw;
    quote.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    quote.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    const QStringList lines = quote.split(QLatin1Char('\n'));
    QStringList out;
    out.reserve(lines.size());
    for (const QString &line : lines)
        out.append(line.isEmpty() ? QStringLiteral(">") : QStringLiteral("> ") + line);
    return out.join(QLatin1Char('\n'));
}

QString formatAnnotationsMarkdown(const QString &title, const QString &author, const QList<AnnotationRow> &marks,
                                  bool obsidian) {
    QString out;
    if (obsidian) {
        int highlightCount = 0;
        int bookmarkCount = 0;
        for (const AnnotationRow &mark : marks) {
            if (mark.kind == QLatin1String("bookmark"))
                ++bookmarkCount;
            else
                ++highlightCount;
        }
        out += QStringLiteral("---\n");
        out += QStringLiteral("title: %1\n").arg(yamlEscape(title));
        if (!author.isEmpty())
            out += QStringLiteral("author: %1\n").arg(yamlEscape(author));
        out += QStringLiteral("exported: %1\n").arg(QDate::currentDate().toString(Qt::ISODate));
        out += QStringLiteral("highlights: %1\n").arg(highlightCount);
        if (bookmarkCount > 0)
            out += QStringLiteral("bookmarks: %1\n").arg(bookmarkCount);
        out += QStringLiteral("tags:\n  - clothbound\n  - reading-notes\n");
        out += QStringLiteral("---\n\n");
    }
    out += QStringLiteral("# %1\n").arg(sanitizeInline(title));
    if (!author.isEmpty())
        out += QStringLiteral("\n*%1*\n").arg(sanitizeInline(author));
    QString place;
    for (const AnnotationRow &mark : marks) {
        const QString cleanLabel = sanitizeInline(mark.label);
        if (cleanLabel != place && !cleanLabel.isEmpty()) {
            place = cleanLabel;
            out += QStringLiteral("\n## %1\n").arg(place);
        }
        const QString dateStr = mark.createdAt > 0
                                    ? QDateTime::fromSecsSinceEpoch(mark.createdAt).date().toString(Qt::ISODate)
                                    : QString();
        if (mark.kind == QLatin1String("bookmark")) {
            out += QStringLiteral("\n- \U0001F516 %1").arg(sanitizeInline(mark.quote));
            if (obsidian && !dateStr.isEmpty())
                out += QStringLiteral(" *(%1)*").arg(dateStr);
            out += QLatin1Char('\n');
        } else if (!mark.quote.isEmpty() || obsidian) {
            out += QLatin1Char('\n') + formatBlockquote(mark.quote) + QLatin1Char('\n');
        }
        if (!mark.note.isEmpty())
            out += QStringLiteral("\n%1\n").arg(normalizeLf(mark.note));
        if (obsidian) {
            QStringList meta;
            if (!mark.color.isEmpty())
                meta << colorTitle(mark.color);
            if (!cleanLabel.isEmpty())
                meta << cleanLabel;
            if (!dateStr.isEmpty())
                meta << dateStr;
            if (!meta.isEmpty())
                out += QStringLiteral("\n— *%1*\n").arg(meta.join(QStringLiteral(" · ")));
        }
    }
    return out;
}

QString formatGroupedAnnotationsMarkdown(const QList<AnnotationRow> &marks, bool obsidian) {
    if (marks.isEmpty())
        return {};
    QList<int> bookOrder;
    QHash<int, QList<AnnotationRow>> grouped;
    QHash<int, QPair<QString, QString>> meta;
    for (const AnnotationRow &m : marks) {
        if (!grouped.contains(m.bookId)) {
            bookOrder.append(m.bookId);
            meta.insert(m.bookId, {m.bookTitle, m.bookAuthor});
        }
        grouped[m.bookId].append(m);
    }
    QStringList sections;
    sections.reserve(bookOrder.size());
    for (int bId : std::as_const(bookOrder)) {
        const auto m = meta.value(bId);
        sections.append(formatAnnotationsMarkdown(m.first, m.second, grouped.value(bId), obsidian));
    }
    return sections.join(QLatin1Char('\n'));
}

}  // namespace LibraryReadStore
