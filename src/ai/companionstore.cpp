#include "ai/companionstore.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QThread>

#include <algorithm>

namespace {

QString nonNullTrimmed(const QString &s) {
    const QString t = s.trimmed();
    return t.isEmpty() ? QStringLiteral("") : t;
}

QString charactersToJson(const QStringList &characters) {
    QJsonArray arr;
    QSet<QString> seen;
    for (const QString &raw : characters) {
        const QString cleaned = raw.simplified();
        if (cleaned.isEmpty())
            continue;
        const QString key = cleaned.toCaseFolded();
        if (seen.contains(key))
            continue;
        seen.insert(key);
        arr.append(cleaned);
    }
    return QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact));
}

QStringList charactersFromJson(const QString &json) {
    QStringList out;
    const QJsonArray arr = QJsonDocument::fromJson(json.toUtf8()).array();
    QSet<QString> seen;
    for (const QJsonValue &val : arr) {
        const QString cleaned = val.toString().simplified();
        if (cleaned.isEmpty())
            continue;
        const QString key = cleaned.toCaseFolded();
        if (seen.contains(key))
            continue;
        seen.insert(key);
        out.append(cleaned);
    }
    return out;
}

}  // namespace

CompanionStore::CompanionStore(const QString &databaseConnection)
    : m_connection(databaseConnection), m_ownerThread(QThread::currentThread()) {}

QVariantList CompanionStore::citationsToVariant(const QList<Citation> &citations) {
    QVariantList out;
    out.reserve(citations.size());
    for (const Citation &cite : citations) {
        QVariantMap map{{QStringLiteral("chapter"), cite.chapter},
                        {QStringLiteral("offset"), cite.offset},
                        {QStringLiteral("label"), cite.label},
                        {QStringLiteral("excerpt"), cite.excerpt}};
        if (cite.bookId > 0)
            map.insert(QStringLiteral("bookId"), cite.bookId);
        if (!cite.bookTitle.isEmpty())
            map.insert(QStringLiteral("bookTitle"), cite.bookTitle);
        out.append(map);
    }
    return out;
}

QJsonArray CompanionStore::citationsToJson(const QList<Citation> &citations) {
    QJsonArray out;
    for (const Citation &cite : citations) {
        QJsonObject obj{{QStringLiteral("chapter"), cite.chapter},
                        {QStringLiteral("offset"), cite.offset},
                        {QStringLiteral("label"), cite.label},
                        {QStringLiteral("excerpt"), cite.excerpt}};
        if (cite.bookId > 0)
            obj.insert(QStringLiteral("bookId"), cite.bookId);
        if (!cite.bookTitle.isEmpty())
            obj.insert(QStringLiteral("bookTitle"), cite.bookTitle);
        out.append(obj);
    }
    return out;
}

QList<CompanionStore::Citation> CompanionStore::citationsFromJson(const QByteArray &json) {
    QList<Citation> out;
    for (const QJsonValue &val : QJsonDocument::fromJson(json).array()) {
        const QJsonObject obj = val.toObject();
        Citation cite;
        cite.bookId = obj.value(QStringLiteral("bookId")).toInt();
        cite.bookTitle = obj.value(QStringLiteral("bookTitle")).toString();
        cite.chapter = obj.value(QStringLiteral("chapter")).toInt();
        cite.offset = obj.value(QStringLiteral("offset")).toInteger();
        cite.label = obj.value(QStringLiteral("label")).toString();
        cite.excerpt = obj.value(QStringLiteral("excerpt")).toString();
        if (!cite.label.isEmpty() || !cite.excerpt.isEmpty())
            out.append(cite);
    }
    return out;
}

void CompanionStore::ensureTables() {
    Q_ASSERT(QThread::currentThread() == m_ownerThread);
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return;
    QSqlQuery query(db);
    query.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS companion_threads ("
        " id INTEGER PRIMARY KEY,"
        " book_id INTEGER NOT NULL,"
        " seq INTEGER NOT NULL,"
        " from_user INTEGER NOT NULL,"
        " text TEXT NOT NULL,"
        " sources TEXT NOT NULL DEFAULT '[]',"
        " provenance TEXT NOT NULL DEFAULT '',"
        " is_local INTEGER NOT NULL DEFAULT 0,"
        " snip_url TEXT NOT NULL DEFAULT '',"
        " chapter INTEGER NOT NULL DEFAULT -1,"
        " offset INTEGER NOT NULL DEFAULT -1,"
        " created_at INTEGER NOT NULL)"));
    bool hasProvenance = false;
    bool hasIsLocal = false;
    bool hasSnipUrl = false;
    bool hasChapter = false;
    bool hasOffset = false;
    QSqlQuery info(db);
    if (info.exec(QStringLiteral("PRAGMA table_info(companion_threads)"))) {
        while (info.next()) {
            const QString col = info.value(1).toString();
            if (col == QLatin1String("provenance"))
                hasProvenance = true;
            else if (col == QLatin1String("is_local"))
                hasIsLocal = true;
            else if (col == QLatin1String("snip_url"))
                hasSnipUrl = true;
            else if (col == QLatin1String("chapter"))
                hasChapter = true;
            else if (col == QLatin1String("offset"))
                hasOffset = true;
        }
    }
    if (!hasProvenance)
        query.exec(QStringLiteral("ALTER TABLE companion_threads ADD COLUMN provenance TEXT NOT NULL DEFAULT ''"));
    if (!hasIsLocal)
        query.exec(QStringLiteral("ALTER TABLE companion_threads ADD COLUMN is_local INTEGER NOT NULL DEFAULT 0"));
    if (!hasSnipUrl)
        query.exec(QStringLiteral("ALTER TABLE companion_threads ADD COLUMN snip_url TEXT NOT NULL DEFAULT ''"));
    if (!hasChapter)
        query.exec(QStringLiteral("ALTER TABLE companion_threads ADD COLUMN chapter INTEGER NOT NULL DEFAULT -1"));
    if (!hasOffset)
        query.exec(QStringLiteral("ALTER TABLE companion_threads ADD COLUMN offset INTEGER NOT NULL DEFAULT -1"));
    query.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS companion_threads_book ON companion_threads (book_id, seq)"));

    query.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS companion_whoswho ("
        " book_id INTEGER NOT NULL,"
        " mode TEXT NOT NULL DEFAULT 'fiction',"
        " chapter INTEGER NOT NULL,"
        " offset INTEGER NOT NULL,"
        " page_start INTEGER NOT NULL DEFAULT 0,"
        " where_label TEXT NOT NULL DEFAULT '',"
        " is_local INTEGER NOT NULL DEFAULT -1,"
        " people TEXT NOT NULL,"
        " updated_at INTEGER NOT NULL,"
        " PRIMARY KEY (book_id, mode, chapter, offset))"));
    bool whoswhoHasLocal = false;
    bool whoswhoHasMode = false;
    QSqlQuery wInfo(db);
    if (wInfo.exec(QStringLiteral("PRAGMA table_info(companion_whoswho)"))) {
        while (wInfo.next()) {
            const QString col = wInfo.value(1).toString();
            if (col == QLatin1String("is_local"))
                whoswhoHasLocal = true;
            else if (col == QLatin1String("mode"))
                whoswhoHasMode = true;
        }
    }
    if (!whoswhoHasLocal)
        query.exec(QStringLiteral("ALTER TABLE companion_whoswho ADD COLUMN is_local INTEGER NOT NULL DEFAULT -1"));
    if (!whoswhoHasMode) {
        const bool inTx = db.transaction();
        const bool ok =
            query.exec(QStringLiteral(
                "CREATE TABLE companion_whoswho_v2 ("
                " book_id INTEGER NOT NULL,"
                " mode TEXT NOT NULL DEFAULT 'fiction',"
                " chapter INTEGER NOT NULL,"
                " offset INTEGER NOT NULL,"
                " page_start INTEGER NOT NULL DEFAULT 0,"
                " where_label TEXT NOT NULL DEFAULT '',"
                " is_local INTEGER NOT NULL DEFAULT -1,"
                " people TEXT NOT NULL,"
                " updated_at INTEGER NOT NULL,"
                " PRIMARY KEY (book_id, mode, chapter, offset))")) &&
            query.exec(QStringLiteral(
                "INSERT INTO companion_whoswho_v2 "
                "(book_id, mode, chapter, offset, page_start, where_label, is_local, people, updated_at) "
                "SELECT book_id, 'fiction', chapter, offset, page_start, where_label, is_local, people, updated_at "
                "FROM companion_whoswho")) &&
            query.exec(QStringLiteral("DROP TABLE companion_whoswho")) &&
            query.exec(QStringLiteral("ALTER TABLE companion_whoswho_v2 RENAME TO companion_whoswho"));
        if (inTx)
            ok ? db.commit() : db.rollback();
    }
    query.exec(QStringLiteral(
        "CREATE INDEX IF NOT EXISTS companion_whoswho_book ON companion_whoswho (book_id, mode, chapter DESC, offset DESC)"));

    query.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS companion_recaps ("
        " book_id INTEGER NOT NULL,"
        " mode TEXT NOT NULL DEFAULT 'fiction',"
        " chapter INTEGER NOT NULL,"
        " offset INTEGER NOT NULL,"
        " page_start INTEGER NOT NULL DEFAULT 0,"
        " where_label TEXT NOT NULL DEFAULT '',"
        " is_local INTEGER NOT NULL DEFAULT 0,"
        " text TEXT NOT NULL,"
        " updated_at INTEGER NOT NULL,"
        " PRIMARY KEY (book_id, mode, chapter, offset))"));
    bool recapsHasMode = false;
    QSqlQuery rInfo(db);
    if (rInfo.exec(QStringLiteral("PRAGMA table_info(companion_recaps)"))) {
        while (rInfo.next())
            if (rInfo.value(1).toString() == QLatin1String("mode"))
                recapsHasMode = true;
    }
    if (!recapsHasMode) {
        const bool inTx = db.transaction();
        const bool ok =
            query.exec(QStringLiteral(
                "CREATE TABLE companion_recaps_v2 ("
                " book_id INTEGER NOT NULL,"
                " mode TEXT NOT NULL DEFAULT 'fiction',"
                " chapter INTEGER NOT NULL,"
                " offset INTEGER NOT NULL,"
                " page_start INTEGER NOT NULL DEFAULT 0,"
                " where_label TEXT NOT NULL DEFAULT '',"
                " is_local INTEGER NOT NULL DEFAULT 0,"
                " text TEXT NOT NULL,"
                " updated_at INTEGER NOT NULL,"
                " PRIMARY KEY (book_id, mode, chapter, offset))")) &&
            query.exec(QStringLiteral(
                "INSERT INTO companion_recaps_v2 "
                "(book_id, mode, chapter, offset, page_start, where_label, is_local, text, updated_at) "
                "SELECT book_id, 'fiction', chapter, offset, page_start, where_label, is_local, text, updated_at "
                "FROM companion_recaps")) &&
            query.exec(QStringLiteral("DROP TABLE companion_recaps")) &&
            query.exec(QStringLiteral("ALTER TABLE companion_recaps_v2 RENAME TO companion_recaps"));
        if (inTx)
            ok ? db.commit() : db.rollback();
    }
    query.exec(QStringLiteral(
        "CREATE INDEX IF NOT EXISTS companion_recaps_book ON companion_recaps (book_id, mode, chapter DESC, offset DESC)"));

    // Clean up companion data automatically when a book is deleted from `books`.
    QSqlQuery hasBooks(db);
    if (hasBooks.exec(QStringLiteral("SELECT 1 FROM sqlite_master WHERE type='table' AND name='books'")) && hasBooks.next()) {
        query.exec(QStringLiteral(
            "CREATE TRIGGER IF NOT EXISTS companion_cleanup_book AFTER DELETE ON books BEGIN "
            "DELETE FROM companion_threads WHERE book_id = OLD.id; "
            "DELETE FROM companion_whoswho WHERE book_id = OLD.id; "
            "END"));
        query.exec(QStringLiteral(
            "CREATE TRIGGER IF NOT EXISTS companion_cleanup_recaps AFTER DELETE ON books BEGIN "
            "DELETE FROM companion_recaps WHERE book_id = OLD.id; "
            "END"));
    }
}

void CompanionStore::ensurePictureTable() {
    Q_ASSERT(QThread::currentThread() == m_ownerThread);
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return;
    QSqlQuery query(db);
    query.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS illustrations (id INTEGER PRIMARY KEY, book_id INTEGER NOT NULL, "
        "chapter INTEGER NOT NULL, offset INTEGER NOT NULL, caption TEXT NOT NULL, prompt TEXT NOT NULL, "
        "file TEXT NOT NULL, created INTEGER NOT NULL, style TEXT NOT NULL DEFAULT 'auto', "
        "passage TEXT NOT NULL DEFAULT '', characters TEXT NOT NULL DEFAULT '[]', "
        "provider TEXT NOT NULL DEFAULT '')"));
    query.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS illustrations_book ON illustrations (book_id)"));
    bool hasStyle = false, hasPassage = false, hasCharacters = false, hasProvider = false;
    QSqlQuery info(db);
    if (info.exec(QStringLiteral("PRAGMA table_info(illustrations)"))) {
        while (info.next()) {
            const QString col = info.value(1).toString();
            if (col == QLatin1String("style"))
                hasStyle = true;
            else if (col == QLatin1String("passage"))
                hasPassage = true;
            else if (col == QLatin1String("characters"))
                hasCharacters = true;
            else if (col == QLatin1String("provider"))
                hasProvider = true;
        }
    }
    if (!hasStyle)
        query.exec(QStringLiteral("ALTER TABLE illustrations ADD COLUMN style TEXT NOT NULL DEFAULT 'auto'"));
    if (!hasPassage)
        query.exec(QStringLiteral("ALTER TABLE illustrations ADD COLUMN passage TEXT NOT NULL DEFAULT ''"));
    if (!hasCharacters)
        query.exec(QStringLiteral("ALTER TABLE illustrations ADD COLUMN characters TEXT NOT NULL DEFAULT '[]'"));
    if (!hasProvider)
        query.exec(QStringLiteral("ALTER TABLE illustrations ADD COLUMN provider TEXT NOT NULL DEFAULT ''"));
    query.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS illustration_bible ("
        " book_id INTEGER PRIMARY KEY,"
        " era TEXT NOT NULL DEFAULT '',"
        " setting TEXT NOT NULL DEFAULT '',"
        " palette TEXT NOT NULL DEFAULT '',"
        " medium TEXT NOT NULL DEFAULT '',"
        " characters TEXT NOT NULL DEFAULT '{}',"
        " updated_at INTEGER NOT NULL DEFAULT 0)"));
    QSqlQuery hasBooks(db);
    if (hasBooks.exec(QStringLiteral("SELECT 1 FROM sqlite_master WHERE type='table' AND name='books'")) && hasBooks.next()) {
        query.exec(QStringLiteral(
            "CREATE TRIGGER IF NOT EXISTS illustrations_cleanup_book AFTER DELETE ON books BEGIN "
            "DELETE FROM illustrations WHERE book_id = OLD.id; "
            "END"));
        query.exec(QStringLiteral(
            "CREATE TRIGGER IF NOT EXISTS illustration_bible_cleanup_book AFTER DELETE ON books BEGIN "
            "DELETE FROM illustration_bible WHERE book_id = OLD.id; "
            "END"));
    }
}

QString CompanionStore::loadReadingMode(int bookId) const {
    Q_ASSERT(QThread::currentThread() == m_ownerThread);
    if (bookId <= 0)
        return {};
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return {};
    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT value FROM book_settings WHERE book_id = ? AND key = 'companion_mode'"));
    q.addBindValue(bookId);
    if (!q.exec() || !q.next())
        return {};
    const QString val = q.value(0).toString().trimmed().toLower();
    if (val == QLatin1String("study") || val == QLatin1String("fiction"))
        return val;
    return {};
}

void CompanionStore::saveReadingMode(int bookId, const QString &mode) {
    Q_ASSERT(QThread::currentThread() == m_ownerThread);
    if (bookId <= 0)
        return;
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return;
    QSqlQuery q(db);
    q.prepare(QStringLiteral("INSERT OR REPLACE INTO book_settings (book_id, key, value) VALUES (?, 'companion_mode', ?)"));
    q.addBindValue(bookId);
    q.addBindValue(mode);
    q.exec();
}

QList<CompanionStore::ShelfBook> CompanionStore::shelfBooksFor(int bookId, QString *labelOut) const {
    Q_ASSERT(QThread::currentThread() == m_ownerThread);
    QList<ShelfBook> out;
    if (labelOut)
        labelOut->clear();
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return out;

    // 1. Prefer the current book's collection(s) when it belongs to one.
    if (bookId > 0) {
        QSqlQuery colQ(db);
        colQ.prepare(QStringLiteral(
            "SELECT c.id, c.name FROM collections c "
            "JOIN book_collections bc ON bc.collection_id = c.id "
            "WHERE bc.book_id = ? ORDER BY c.name COLLATE NOCASE"));
        colQ.addBindValue(bookId);
        QList<int> colIds;
        QStringList colNames;
        if (colQ.exec()) {
            while (colQ.next()) {
                colIds.append(colQ.value(0).toInt());
                colNames.append(colQ.value(1).toString());
            }
        }
        if (!colIds.isEmpty()) {
            QStringList placeholders;
            for (int i = 0; i < colIds.size(); ++i)
                placeholders.append(QStringLiteral("?"));
            QSqlQuery booksQ(db);
            booksQ.prepare(QStringLiteral(
                               "SELECT DISTINCT b.id, b.title, b.format, b.path "
                               "FROM books b "
                               "JOIN book_collections bc ON bc.book_id = b.id "
                               "WHERE bc.collection_id IN (%1) AND b.missing = 0 AND b.hidden = 0 "
                               "ORDER BY b.opened_at DESC, b.id ASC")
                               .arg(placeholders.join(QLatin1Char(','))));
            for (int cid : colIds)
                booksQ.addBindValue(cid);
            if (booksQ.exec()) {
                while (booksQ.next())
                    out.append({booksQ.value(0).toInt(), booksQ.value(1).toString(), booksQ.value(2).toString(),
                                booksQ.value(3).toString()});
            }
            if (!out.isEmpty()) {
                if (labelOut)
                    *labelOut = colNames.first();
                return out;
            }
        }
    }

    // 2. Otherwise, check sibling books in the same folder.
    QList<ShelfBook> allVisible;
    QString currentFolder;
    {
        QSqlQuery allQ(db);
        if (allQ.exec(QStringLiteral(
                "SELECT id, title, format, path FROM books "
                "WHERE missing = 0 AND hidden = 0 ORDER BY opened_at DESC, id ASC"))) {
            while (allQ.next()) {
                ShelfBook b{allQ.value(0).toInt(), allQ.value(1).toString(), allQ.value(2).toString(),
                            allQ.value(3).toString()};
                if (b.id == bookId && !b.path.isEmpty())
                    currentFolder = QFileInfo(b.path).absolutePath();
                allVisible.append(std::move(b));
            }
        }
    }
    if (!currentFolder.isEmpty()) {
        QList<ShelfBook> sameFolder;
        for (const ShelfBook &b : std::as_const(allVisible)) {
            if (!b.path.isEmpty() && QFileInfo(b.path).absolutePath() == currentFolder)
                sameFolder.append(b);
        }
        if (sameFolder.size() >= 2) {
            if (labelOut)
                *labelOut = QFileInfo(currentFolder).fileName();
            return sameFolder;
        }
    }

    // 3. Fallback: whole library.
    return allVisible;
}

QList<CompanionStore::Turn> CompanionStore::loadConversation(int bookId) const {
    Q_ASSERT(QThread::currentThread() == m_ownerThread);
    QList<Turn> out;
    if (bookId <= 0)
        return out;
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return out;
    QSqlQuery query(db);
    query.prepare(QStringLiteral(
        "SELECT from_user, text, sources, provenance, is_local, snip_url, chapter, offset FROM companion_threads "
        "WHERE book_id = ? ORDER BY seq ASC, id ASC"));
    query.addBindValue(bookId);
    if (!query.exec())
        return out;
    while (query.next()) {
        Turn turn;
        turn.fromUser = query.value(0).toInt() != 0;
        turn.text = query.value(1).toString();
        turn.sources = citationsFromJson(query.value(2).toString().toUtf8());
        turn.provenance = query.value(3).toString();
        turn.local = query.value(4).toInt() != 0;
        const QString savedSnip = query.value(5).toString();
        if (turn.fromUser && savedSnip.startsWith(QLatin1String("data:image/png;base64,")))
            turn.snipDataUrl = savedSnip;
        turn.chapter = query.value(6).toInt();
        turn.offset = query.value(7).toLongLong();
        out.append(std::move(turn));
    }
    return out;
}

bool CompanionStore::saveConversation(int bookId, const QList<Turn> &turns) {
    Q_ASSERT(QThread::currentThread() == m_ownerThread);
    if (bookId <= 0)
        return false;
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return false;

    struct ExistingRow {
        qint64 id = 0;
        int fromUser = 0;
        QString text;
        QString sources;
        QString provenance;
        int isLocal = 0;
        QString snipUrl;
        int chapter = -1;
        qint64 offset = -1;
    };

    const bool inTx = db.transaction();
    QHash<int, ExistingRow> existingBySeq;
    QList<qint64> duplicateOrExtraIds;
    bool ok = true;
    {
        QSqlQuery sel(db);
        sel.prepare(QStringLiteral(
            "SELECT id, seq, from_user, text, sources, provenance, is_local, snip_url, chapter, offset "
            "FROM companion_threads WHERE book_id = ? ORDER BY seq ASC, id ASC"));
        sel.addBindValue(bookId);
        ok = sel.exec();
        while (ok && sel.next()) {
            const qint64 rowId = sel.value(0).toLongLong();
            const int seq = sel.value(1).toInt();
            if (seq < 0 || seq >= turns.size() || existingBySeq.contains(seq)) {
                duplicateOrExtraIds.append(rowId);
                continue;
            }
            ExistingRow row;
            row.id = rowId;
            row.fromUser = sel.value(2).toInt();
            row.text = sel.value(3).toString();
            row.sources = sel.value(4).toString();
            row.provenance = sel.value(5).toString();
            row.isLocal = sel.value(6).toInt();
            row.snipUrl = sel.value(7).toString();
            row.chapter = sel.value(8).toInt();
            row.offset = sel.value(9).toLongLong();
            existingBySeq.insert(seq, std::move(row));
        }
    }

    if (ok && !duplicateOrExtraIds.isEmpty()) {
        QSqlQuery delId(db);
        delId.prepare(QStringLiteral("DELETE FROM companion_threads WHERE id = ?"));
        for (qint64 rowId : std::as_const(duplicateOrExtraIds)) {
            delId.bindValue(0, rowId);
            if (!delId.exec()) {
                ok = false;
                break;
            }
        }
    }

    const qint64 now = QDateTime::currentSecsSinceEpoch();
    QSqlQuery upd(db);
    upd.prepare(QStringLiteral(
        "UPDATE companion_threads "
        "SET from_user = ?, text = ?, sources = ?, provenance = ?, is_local = ?, snip_url = ?, chapter = ?, offset = ?, created_at = ? "
        "WHERE id = ?"));
    QSqlQuery ins(db);
    ins.prepare(QStringLiteral(
        "INSERT INTO companion_threads "
        "(book_id, seq, from_user, text, sources, provenance, is_local, snip_url, chapter, offset, created_at) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));

    for (int i = 0; i < turns.size() && ok; ++i) {
        const Turn &turn = turns[i];
        const int fromUserInt = turn.fromUser ? 1 : 0;
        const QString textVal = turn.text.isNull() ? QStringLiteral("") : turn.text;
        const QString sourcesVal = QString::fromUtf8(QJsonDocument(citationsToJson(turn.sources)).toJson(QJsonDocument::Compact));
        const QString provVal = turn.provenance.isNull() ? QStringLiteral("") : turn.provenance;
        const int isLocalInt = turn.local ? 1 : 0;
        const QString snipVal = (turn.fromUser && !turn.snipDataUrl.isEmpty()) ? turn.snipDataUrl : QStringLiteral("");

        const auto it = existingBySeq.constFind(i);
        if (it != existingBySeq.cend()) {
            const ExistingRow &ex = *it;
            if (ex.fromUser == fromUserInt && ex.text == textVal && ex.sources == sourcesVal &&
                ex.provenance == provVal && ex.isLocal == isLocalInt && ex.snipUrl == snipVal &&
                ex.chapter == turn.chapter && ex.offset == turn.offset) {
                continue;  // unchanged turn: avoid unnecessary SQLite write
            }
            upd.bindValue(0, fromUserInt);
            upd.bindValue(1, textVal);
            upd.bindValue(2, sourcesVal);
            upd.bindValue(3, provVal);
            upd.bindValue(4, isLocalInt);
            upd.bindValue(5, snipVal);
            upd.bindValue(6, turn.chapter);
            upd.bindValue(7, turn.offset);
            upd.bindValue(8, now);
            upd.bindValue(9, ex.id);
            ok = upd.exec();
        } else {
            ins.bindValue(0, bookId);
            ins.bindValue(1, i);
            ins.bindValue(2, fromUserInt);
            ins.bindValue(3, textVal);
            ins.bindValue(4, sourcesVal);
            ins.bindValue(5, provVal);
            ins.bindValue(6, isLocalInt);
            ins.bindValue(7, snipVal);
            ins.bindValue(8, turn.chapter);
            ins.bindValue(9, turn.offset);
            ins.bindValue(10, now);
            ok = ins.exec();
        }
    }
    if (inTx)
        ok = ok ? db.commit() : (db.rollback(), false);
    return ok;
}

void CompanionStore::clearConversation(int bookId) {
    Q_ASSERT(QThread::currentThread() == m_ownerThread);
    if (bookId <= 0)
        return;
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return;
    QSqlQuery del(db);
    del.prepare(QStringLiteral("DELETE FROM companion_threads WHERE book_id = ?"));
    del.addBindValue(bookId);
    del.exec();
}

bool CompanionStore::loadWhosWhoSnapshot(int bookId, const QString &mode, bool wholeStudy, int chapter, qint64 pageEnd,
                                         qint64 pageStart, bool requireSameChapter, WhosWhoSnapshot *out) const {
    Q_ASSERT(QThread::currentThread() == m_ownerThread);
    if (bookId <= 0 || !out)
        return false;
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return false;
    QSqlQuery query(db);
    if (wholeStudy) {
        query.prepare(QStringLiteral(
            "SELECT chapter, offset, page_start, where_label, is_local, people FROM companion_whoswho "
            "WHERE book_id = ? AND mode = ? AND chapter = -1 ORDER BY updated_at DESC LIMIT 1"));
        query.addBindValue(bookId);
        query.addBindValue(mode);
    } else {
        query.prepare(QStringLiteral(
            "SELECT chapter, offset, page_start, where_label, is_local, people FROM companion_whoswho "
            "WHERE book_id = ? AND mode = ? AND chapter >= 0 ORDER BY chapter DESC, offset DESC"));
        query.addBindValue(bookId);
        query.addBindValue(mode);
    }
    if (!query.exec())
        return false;
    while (query.next()) {
        const int savedChapter = query.value(0).toInt();
        const qint64 savedOffset = query.value(1).toLongLong();
        const qint64 savedStart = query.value(2).toLongLong();
        if (!wholeStudy) {
            // Strictly spoiler-safe: never restore a checkpoint from ahead of the reader.
            if (savedChapter > chapter)
                continue;
            if (requireSameChapter && savedChapter != chapter)
                continue;
            if (savedChapter == chapter) {
                if (pageEnd > 0) {
                    if (savedOffset > pageEnd)
                        continue;
                } else if (savedStart > pageStart) {
                    continue;
                }
            }
        }
        const QJsonArray arr = QJsonDocument::fromJson(query.value(5).toString().toUtf8()).array();
        QVariantList loaded;
        loaded.reserve(arr.size());
        for (const QJsonValue &val : arr)
            if (val.isObject())
                loaded.append(val.toObject().toVariantMap());
        out->people = std::move(loaded);
        out->chapter = savedChapter;
        out->offset = savedOffset;
        out->whereLabel = query.value(3).toString();
        const int savedLocal = query.value(4).toInt();
        out->isLocal = savedLocal >= 0
                           ? (savedLocal != 0)
                           : out->whereLabel.contains(QLatin1String("this computer"), Qt::CaseInsensitive);
        return true;
    }
    return false;
}

bool CompanionStore::saveWhosWhoSnapshot(int bookId, const QString &mode, int chapter, qint64 offset, qint64 pageStart,
                                         const QString &whereLabel, bool isLocal, const QVariantList &people) {
    Q_ASSERT(QThread::currentThread() == m_ownerThread);
    if (bookId <= 0)
        return false;
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return false;
    QJsonArray arr;
    for (const QVariant &v : people)
        arr.append(QJsonObject::fromVariantMap(v.toMap()));
    const QString json = QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact));
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    QSqlQuery ins(db);
    ins.prepare(QStringLiteral(
        "INSERT OR REPLACE INTO companion_whoswho "
        "(book_id, mode, chapter, offset, page_start, where_label, is_local, people, updated_at) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    ins.addBindValue(bookId);
    ins.addBindValue(mode);
    ins.addBindValue(chapter);
    ins.addBindValue(offset);
    ins.addBindValue(pageStart);
    ins.addBindValue(whereLabel);
    ins.addBindValue(isLocal ? 1 : 0);
    ins.addBindValue(json);
    ins.addBindValue(now);
    if (!ins.exec())
        return false;
    // Keep the 12 most recent checkpoints per (book, mode).
    QSqlQuery prune(db);
    prune.prepare(QStringLiteral(
        "DELETE FROM companion_whoswho WHERE book_id = ? AND mode = ? AND rowid NOT IN ("
        "SELECT rowid FROM companion_whoswho WHERE book_id = ? AND mode = ? ORDER BY updated_at DESC LIMIT 12)"));
    prune.addBindValue(bookId);
    prune.addBindValue(mode);
    prune.addBindValue(bookId);
    prune.addBindValue(mode);
    prune.exec();
    return true;
}

bool CompanionStore::loadRecapSnapshot(int bookId, const QString &mode, bool wholeStudy, int chapter, qint64 pageEnd,
                                       qint64 pageStart, bool requireSameChapter, RecapSnapshot *out) const {
    Q_ASSERT(QThread::currentThread() == m_ownerThread);
    if (bookId <= 0 || !out)
        return false;
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return false;
    QSqlQuery query(db);
    if (wholeStudy) {
        query.prepare(QStringLiteral(
            "SELECT chapter, offset, page_start, where_label, is_local, text FROM companion_recaps "
            "WHERE book_id = ? AND mode = ? AND chapter = -1 ORDER BY updated_at DESC LIMIT 1"));
        query.addBindValue(bookId);
        query.addBindValue(mode);
    } else {
        query.prepare(QStringLiteral(
            "SELECT chapter, offset, page_start, where_label, is_local, text FROM companion_recaps "
            "WHERE book_id = ? AND mode = ? AND chapter >= 0 ORDER BY chapter DESC, offset DESC"));
        query.addBindValue(bookId);
        query.addBindValue(mode);
    }
    if (!query.exec())
        return false;
    while (query.next()) {
        const int savedChapter = query.value(0).toInt();
        const qint64 savedOffset = query.value(1).toLongLong();
        const qint64 savedStart = query.value(2).toLongLong();
        if (!wholeStudy) {
            // Strictly spoiler-safe: never restore a recap from ahead of the reader.
            if (savedChapter > chapter)
                continue;
            if (requireSameChapter && savedChapter != chapter)
                continue;
            if (savedChapter == chapter) {
                if (pageEnd > 0) {
                    if (savedOffset > pageEnd)
                        continue;
                } else if (savedStart > pageStart) {
                    continue;
                }
            }
        }
        const QString savedText = query.value(5).toString();
        if (savedText.trimmed().isEmpty())
            continue;
        out->text = savedText;
        out->chapter = savedChapter;
        out->offset = savedOffset;
        out->whereLabel = query.value(3).toString();
        out->isLocal = query.value(4).toInt() != 0;
        return true;
    }
    return false;
}

bool CompanionStore::saveRecapSnapshot(int bookId, const QString &mode, int chapter, qint64 offset, qint64 pageStart,
                                       const QString &whereLabel, bool isLocal, const QString &text) {
    Q_ASSERT(QThread::currentThread() == m_ownerThread);
    if (bookId <= 0 || text.trimmed().isEmpty())
        return false;
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return false;
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    QSqlQuery ins(db);
    ins.prepare(QStringLiteral(
        "INSERT OR REPLACE INTO companion_recaps "
        "(book_id, mode, chapter, offset, page_start, where_label, is_local, text, updated_at) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    ins.addBindValue(bookId);
    ins.addBindValue(mode);
    ins.addBindValue(chapter);
    ins.addBindValue(offset);
    ins.addBindValue(pageStart);
    ins.addBindValue(whereLabel);
    ins.addBindValue(isLocal ? 1 : 0);
    ins.addBindValue(text);
    ins.addBindValue(now);
    if (!ins.exec())
        return false;
    QSqlQuery prune(db);
    prune.prepare(QStringLiteral(
        "DELETE FROM companion_recaps WHERE book_id = ? AND mode = ? AND rowid NOT IN ("
        "SELECT rowid FROM companion_recaps WHERE book_id = ? AND mode = ? ORDER BY updated_at DESC LIMIT 12)"));
    prune.addBindValue(bookId);
    prune.addBindValue(mode);
    prune.addBindValue(bookId);
    prune.addBindValue(mode);
    prune.exec();
    return true;
}

void CompanionStore::clearBookHistory(int bookId) {
    Q_ASSERT(QThread::currentThread() == m_ownerThread);
    if (bookId <= 0)
        return;
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return;
    QSqlQuery q1(db);
    q1.prepare(QStringLiteral("DELETE FROM companion_threads WHERE book_id = ?"));
    q1.addBindValue(bookId);
    q1.exec();
    QSqlQuery q2(db);
    q2.prepare(QStringLiteral("DELETE FROM companion_whoswho WHERE book_id = ?"));
    q2.addBindValue(bookId);
    q2.exec();
    QSqlQuery q3(db);
    q3.prepare(QStringLiteral("DELETE FROM companion_recaps WHERE book_id = ?"));
    q3.addBindValue(bookId);
    q3.exec();
    QSqlQuery q4(db);
    q4.prepare(QStringLiteral("DELETE FROM illustration_bible WHERE book_id = ?"));
    q4.addBindValue(bookId);
    q4.exec();
}

CompanionStore::ArtBible CompanionStore::loadArtBible(int bookId) const {
    Q_ASSERT(QThread::currentThread() == m_ownerThread);
    ArtBible out;
    if (bookId <= 0)
        return out;
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return out;
    QSqlQuery query(db);
    query.prepare(QStringLiteral(
        "SELECT era, setting, palette, medium, characters FROM illustration_bible WHERE book_id = ?"));
    query.addBindValue(bookId);
    if (!query.exec() || !query.next())
        return out;
    out.era = query.value(0).toString().trimmed();
    out.setting = query.value(1).toString().trimmed();
    out.palette = query.value(2).toString().trimmed();
    out.medium = query.value(3).toString().trimmed();
    const QJsonObject charsObj = QJsonDocument::fromJson(query.value(4).toString().toUtf8()).object();
    for (auto it = charsObj.constBegin(); it != charsObj.constEnd(); ++it) {
        const QString name = it.key().trimmed();
        const QString desc = it.value().toString().trimmed();
        if (!name.isEmpty() && !desc.isEmpty())
            out.characters.insert(name, desc);
    }
    return out;
}

bool CompanionStore::saveArtBible(int bookId, const ArtBible &bible) {
    Q_ASSERT(QThread::currentThread() == m_ownerThread);
    if (bookId <= 0)
        return false;
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return false;
    QJsonObject charsObj;
    QStringList names = bible.characters.keys();
    names.sort(Qt::CaseInsensitive);
    for (const QString &rawName : std::as_const(names)) {
        const QString name = rawName.trimmed();
        const QString desc = bible.characters.value(rawName).trimmed();
        if (!name.isEmpty() && !desc.isEmpty())
            charsObj.insert(name, desc);
    }
    const QString charsJson = QString::fromUtf8(QJsonDocument(charsObj).toJson(QJsonDocument::Compact));
    QSqlQuery query(db);
    query.prepare(QStringLiteral(
        "INSERT OR REPLACE INTO illustration_bible (book_id, era, setting, palette, medium, characters, updated_at) "
        "VALUES (?, ?, ?, ?, ?, ?, ?)"));
    query.addBindValue(bookId);
    query.addBindValue(nonNullTrimmed(bible.era));
    query.addBindValue(nonNullTrimmed(bible.setting));
    query.addBindValue(nonNullTrimmed(bible.palette));
    query.addBindValue(nonNullTrimmed(bible.medium));
    query.addBindValue(charsJson);
    query.addBindValue(QDateTime::currentSecsSinceEpoch());
    return query.exec();
}

QList<CompanionStore::PictureRecord> CompanionStore::loadPictures(int bookId) const {
    Q_ASSERT(QThread::currentThread() == m_ownerThread);
    QList<PictureRecord> out;
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return out;
    QSqlQuery query(db);
    query.prepare(QStringLiteral(
        "SELECT id, book_id, chapter, offset, caption, prompt, file, created, style, passage, characters, provider "
        "FROM illustrations WHERE book_id = ? ORDER BY created DESC, id DESC"));
    query.addBindValue(bookId);
    if (!query.exec())
        return out;
    while (query.next()) {
        PictureRecord rec;
        rec.id = query.value(0).toInt();
        rec.bookId = query.value(1).toInt();
        rec.chapter = query.value(2).toInt();
        rec.offset = query.value(3).toLongLong();
        rec.caption = query.value(4).toString();
        rec.prompt = query.value(5).toString();
        rec.file = query.value(6).toString();
        rec.created = query.value(7).toLongLong();
        rec.style = query.value(8).toString();
        rec.passage = query.value(9).toString();
        rec.characters = charactersFromJson(query.value(10).toString());
        rec.provider = query.value(11).toString();
        out.append(std::move(rec));
    }
    return out;
}

int CompanionStore::insertPicture(const PictureRecord &record) {
    Q_ASSERT(QThread::currentThread() == m_ownerThread);
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return 0;
    QSqlQuery query(db);
    query.prepare(QStringLiteral(
        "INSERT INTO illustrations (book_id, chapter, offset, caption, prompt, file, created, style, passage, "
        "characters, provider) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    auto nonNull = [](const QString &s) { return s.isNull() ? QStringLiteral("") : s; };
    query.addBindValue(record.bookId);
    query.addBindValue(record.chapter);
    query.addBindValue(record.offset);
    query.addBindValue(nonNull(record.caption));
    query.addBindValue(nonNull(record.prompt));
    query.addBindValue(nonNull(record.file));
    query.addBindValue(record.created > 0 ? record.created : QDateTime::currentSecsSinceEpoch());
    query.addBindValue(record.style.isEmpty() ? QStringLiteral("auto") : record.style);
    query.addBindValue(nonNull(record.passage));
    query.addBindValue(charactersToJson(record.characters));
    query.addBindValue(nonNull(record.provider.trimmed().toLower()));
    return query.exec() ? query.lastInsertId().toInt() : 0;
}

bool CompanionStore::findPicture(int id, int bookId, PictureRecord *out) const {
    Q_ASSERT(QThread::currentThread() == m_ownerThread);
    if (id <= 0 || !out)
        return false;
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return false;
    QSqlQuery query(db);
    if (bookId > 0) {
        query.prepare(QStringLiteral(
            "SELECT id, book_id, chapter, offset, caption, prompt, file, created, style, passage, characters, provider "
            "FROM illustrations WHERE id = ? AND book_id = ?"));
        query.addBindValue(id);
        query.addBindValue(bookId);
    } else {
        query.prepare(QStringLiteral(
            "SELECT id, book_id, chapter, offset, caption, prompt, file, created, style, passage, characters, provider "
            "FROM illustrations WHERE id = ?"));
        query.addBindValue(id);
    }
    if (!query.exec() || !query.next())
        return false;
    out->id = query.value(0).toInt();
    out->bookId = query.value(1).toInt();
    out->chapter = query.value(2).toInt();
    out->offset = query.value(3).toLongLong();
    out->caption = query.value(4).toString();
    out->prompt = query.value(5).toString();
    out->file = query.value(6).toString();
    out->created = query.value(7).toLongLong();
    out->style = query.value(8).toString();
    out->passage = query.value(9).toString();
    out->characters = charactersFromJson(query.value(10).toString());
    out->provider = query.value(11).toString();
    return true;
}

QList<CompanionStore::PictureRecord> CompanionStore::findReferencePictures(int bookId,
                                                                           const QStringList &sceneCharacters,
                                                                           const QString &styleId, int limit) const {
    Q_ASSERT(QThread::currentThread() == m_ownerThread);
    QList<PictureRecord> out;
    if (bookId <= 0 || limit <= 0)
        return out;

    const QString normalizedStyle = styleId.trimmed().toLower();
    const bool filterStyle = !normalizedStyle.isEmpty() && normalizedStyle != QLatin1String("auto");

    QList<PictureRecord> all = loadPictures(bookId);
    QList<PictureRecord> candidates;
    candidates.reserve(all.size());
    for (PictureRecord &rec : all) {
        if (rec.file.isEmpty() || !QFileInfo(rec.file).isFile())
            continue;
        if (filterStyle && rec.style.trimmed().toLower() != normalizedStyle)
            continue;
        candidates.append(std::move(rec));
    }
    if (candidates.isEmpty())
        return out;

    QSet<QString> sceneSet;
    for (const QString &raw : sceneCharacters) {
        const QString key = raw.simplified().toCaseFolded();
        if (!key.isEmpty())
            sceneSet.insert(key);
    }

    if (!sceneSet.isEmpty()) {
        struct ScoredCandidate {
            int overlap = 0;
            qsizetype index = 0;
        };
        QList<ScoredCandidate> matched;
        for (qsizetype i = 0; i < candidates.size(); ++i) {
            int overlap = 0;
            QSet<QString> seen;
            for (const QString &c : std::as_const(candidates[i].characters)) {
                const QString key = c.simplified().toCaseFolded();
                if (!key.isEmpty() && !seen.contains(key) && sceneSet.contains(key)) {
                    seen.insert(key);
                    ++overlap;
                }
            }
            if (overlap > 0)
                matched.append({overlap, i});
        }
        if (!matched.isEmpty()) {
            std::stable_sort(matched.begin(), matched.end(),
                             [&candidates](const ScoredCandidate &a, const ScoredCandidate &b) {
                                 if (a.overlap != b.overlap)
                                     return a.overlap > b.overlap;
                                 const PictureRecord &ra = candidates[a.index];
                                 const PictureRecord &rb = candidates[b.index];
                                 if (ra.created != rb.created)
                                     return ra.created > rb.created;
                                 return ra.id > rb.id;
                             });
            const qsizetype take = qMin<qsizetype>(limit, matched.size());
            out.reserve(take);
            for (qsizetype i = 0; i < take; ++i)
                out.append(candidates[matched[i].index]);
            return out;
        }
    }

    // No recurring character match (or pure scenery page): attach up to 1 most recent
    // illustration matching the style so the book maintains consistent art direction.
    out.append(candidates.first());
    return out;
}

QString CompanionStore::deletePicture(int id) {
    Q_ASSERT(QThread::currentThread() == m_ownerThread);
    if (id <= 0)
        return {};
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return {};
    QString file;
    QSqlQuery find(db);
    find.prepare(QStringLiteral("SELECT file FROM illustrations WHERE id = ?"));
    find.addBindValue(id);
    if (find.exec() && find.next())
        file = find.value(0).toString();
    QSqlQuery del(db);
    del.prepare(QStringLiteral("DELETE FROM illustrations WHERE id = ?"));
    del.addBindValue(id);
    del.exec();
    return file;
}

int CompanionStore::pruneOrphanPictures(const QString &folder) {
    Q_ASSERT(QThread::currentThread() == m_ownerThread);
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return 0;

    int removed = 0;
    QSqlQuery hasBooks(db);
    if (hasBooks.exec(QStringLiteral("SELECT 1 FROM sqlite_master WHERE type='table' AND name='books'")) && hasBooks.next()) {
        QList<QPair<int, QString>> orphans;
        QSqlQuery q(db);
        if (q.exec(QStringLiteral("SELECT id, file FROM illustrations WHERE book_id NOT IN (SELECT id FROM books)"))) {
            while (q.next())
                orphans.append({q.value(0).toInt(), q.value(1).toString()});
        }
        if (!orphans.isEmpty()) {
            QSqlQuery del(db);
            del.prepare(QStringLiteral("DELETE FROM illustrations WHERE id = ?"));
            for (const auto &[id, file] : std::as_const(orphans)) {
                del.bindValue(0, id);
                if (del.exec())
                    ++removed;
                if (!file.isEmpty() && QFile::exists(file))
                    QFile::remove(file);
            }
        }
        QSqlQuery delBible(db);
        delBible.exec(QStringLiteral("DELETE FROM illustration_bible WHERE book_id NOT IN (SELECT id FROM books)"));
    }

    if (!folder.isEmpty() && QFileInfo::exists(folder)) {
        QSet<QString> referencedFiles;
        QSqlQuery live(db);
        if (live.exec(QStringLiteral("SELECT file FROM illustrations"))) {
            while (live.next()) {
                const QString path = live.value(0).toString();
                if (path.isEmpty())
                    continue;
                const QFileInfo fi(path);
                const QString canon = fi.canonicalFilePath();
                referencedFiles.insert(canon.isEmpty() ? fi.absoluteFilePath() : canon);
            }
        }
        static const QRegularExpression generatedName(QStringLiteral("^\\d+-\\d+\\.(png|jpe?g|webp)$"),
                                                      QRegularExpression::CaseInsensitiveOption);
        const QDir dir(folder);
        for (const QFileInfo &entry : dir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot)) {
            if (!generatedName.match(entry.fileName()).hasMatch())
                continue;
            const QString canon = entry.canonicalFilePath();
            const QString key = canon.isEmpty() ? entry.absoluteFilePath() : canon;
            if (!referencedFiles.contains(key)) {
                if (QFile::remove(entry.absoluteFilePath()))
                    ++removed;
            }
        }
    }
    return removed;
}

bool CompanionStore::isTurnVisible(const Turn &turn, bool filterSpoiler, int readerChapter, qint64 readerPageEnd) {
    if (!filterSpoiler || turn.chapter < 0)
        return true;
    if (turn.chapter > readerChapter)
        return false;
    if (turn.chapter == readerChapter && readerPageEnd > 0 && turn.offset > 0 && turn.offset > readerPageEnd)
        return false;
    return true;
}

QList<CompanionStore::Turn> CompanionStore::filterVisibleTurns(const QList<Turn> &turns, bool filterSpoiler,
                                                               int readerChapter, qint64 readerPageEnd) {
    if (!filterSpoiler)
        return turns;
    QList<Turn> kept;
    kept.reserve(turns.size());
    for (const Turn &turn : turns)
        if (isTurnVisible(turn, true, readerChapter, readerPageEnd))
            kept.append(turn);
    return kept;
}

QVariantList CompanionStore::conversationToVariant(const QList<Turn> &turns, bool filterSpoiler, int readerChapter,
                                                   qint64 readerPageEnd) {
    QVariantList out;
    out.reserve(turns.size());
    for (const Turn &turn : turns) {
        if (!isTurnVisible(turn, filterSpoiler, readerChapter, readerPageEnd))
            continue;
        QVariantMap entry{{QStringLiteral("fromUser"), turn.fromUser},
                          {QStringLiteral("text"), turn.text},
                          {QStringLiteral("sources"), citationsToVariant(turn.sources)},
                          {QStringLiteral("provenance"), turn.provenance},
                          {QStringLiteral("local"), turn.local}};
        if (turn.fromUser && !turn.snipDataUrl.isEmpty())
            entry.insert(QStringLiteral("snipUrl"), turn.snipDataUrl);
        out.append(entry);
    }
    return out;
}

QList<Ai::Message> CompanionStore::buildHistoryMessages(const QList<Turn> &turns, qint64 budget, bool filterSpoiler,
                                                        int readerChapter, qint64 readerPageEnd) {
    QList<Ai::Message> selected;
    selected.reserve(turns.size());
    for (qsizetype i = turns.size() - 1; i >= 0; --i) {
        const Turn &msg = turns[i];
        if (!isTurnVisible(msg, filterSpoiler, readerChapter, readerPageEnd))
            continue;
        if (!selected.isEmpty() && budget - msg.text.size() < 0)
            break;
        budget -= msg.text.size();
        selected.append({msg.fromUser, msg.text});
    }
    std::reverse(selected.begin(), selected.end());
    if (!selected.isEmpty() && !selected.first().fromUser)
        selected.removeFirst();
    QList<Ai::Message> normalized;
    for (const Ai::Message &msg : selected) {
        if (!normalized.isEmpty() && normalized.last().fromUser == msg.fromUser)
            normalized.last().text += QStringLiteral("\n\n") + msg.text;
        else
            normalized.append(msg);
    }
    return normalized;
}
