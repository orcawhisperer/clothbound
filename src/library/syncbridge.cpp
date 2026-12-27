#include "library/syncbridge.h"

#include "formats/epubbook.h"
#include "formats/pdfbook.h"
#include "library/library.h"
#include "library/libraryreadstore.h"
#include "library/libraryschema.h"
#include "library/marks.h"
#include "library/scanner.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScopeGuard>
#include <QSet>
#include <QSettings>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QThread>
#include <QUrl>
#include <QUuid>
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>

namespace {

constexpr qsizetype kMaxLuaInputChars = 4 * 1024 * 1024;
constexpr int kMaxLuaNestingDepth = 32;
constexpr int kSyncJsonSchemaVersion = 1;

QSettings syncSettings() {
    return QSettings(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + QStringLiteral("/settings.ini"),
                     QSettings::IniFormat);
}

QString normalizeFolderPath(QString raw) {
    raw = raw.trimmed();
    if (raw.startsWith(QLatin1String("file://"), Qt::CaseInsensitive)) {
        const QUrl u(raw);
        if (u.isLocalFile())
            raw = u.toLocalFile();
    }
    return raw.isEmpty() ? QString() : QDir::cleanPath(raw);
}

bool isSafeFingerprint(const QString &fp) {
    static const QRegularExpression re(QStringLiteral("^[0-9A-Za-z_-]{8,128}$"));
    return re.match(fp).hasMatch();
}

QString safeNoteFileName(QString title) {
    title = title.trimmed();
    static const QRegularExpression bad(QStringLiteral(R"([\\/:*?"<>|\x00-\x1f]+)"));
    static const QRegularExpression spaces(QStringLiteral(R"(\s+)"));
    title.replace(bad, QStringLiteral("-"));
    title.replace(spaces, QStringLiteral(" "));
    title = title.left(120).trimmed();
    return title.isEmpty() ? QStringLiteral("clothbound-notes") : title;
}

bool atomicWriteBytes(const QString &targetPath, const QByteArray &payload, QString *errorOut = nullptr) {
    const QFileInfo fi(targetPath);
    if (!QFileInfo::exists(fi.absolutePath()) && !QDir().mkpath(fi.absolutePath())) {
        if (errorOut)
            *errorOut = QStringLiteral("Couldn't create directory %1.").arg(fi.absolutePath());
        return false;
    }
    // Never truncate a recoverable backup if writing or renaming its replacement fails.
    QSaveFile file(fi.absoluteFilePath());
    if (!file.open(QIODevice::WriteOnly) || file.write(payload) != payload.size() || !file.commit()) {
        if (errorOut)
            *errorOut = file.errorString();
        return false;
    }
    return true;
}

// toObject()/toArray() silently turn invalid input into empty collections.
// Only merge fields we can read without discarding a user's data.
QString invalidSyncField(const QJsonObject &doc, const QString &fingerprint) {
    if (doc["schema"].toInt(-1) != kSyncJsonSchemaVersion)
        return QStringLiteral("schema");
    if (doc["fingerprint"].toString() != fingerprint)
        return QStringLiteral("fingerprint");
    if (!doc["marks"].isArray())
        return QStringLiteral("marks");
    QSet<QString> seen;
    for (const auto &value : doc["marks"].toArray()) {
        const auto mark = value.toObject();
        const QString uuid = mark["uuid"].toString().trimmed();
        const QString kind = mark["kind"].toString();
        const qint64 start = mark["start"].toInteger(-1);
        if (uuid.isEmpty() || seen.contains(uuid) ||
            (kind != QLatin1String("bookmark") && kind != QLatin1String("highlight")) ||
            mark["chapter"].toInt(-1) < 0 || start < 0 || mark["end"].toInteger(-1) < start ||
            mark["updatedAt"].toInteger(-1) < 0 || (mark.contains("createdAt") && mark["createdAt"].toInteger(-1) < 0))
            return QStringLiteral("marks");
        for (const char *key : {"text", "note", "color", "label", "prefix", "suffix"})
            if (mark.contains(key) && !mark[key].isString())
                return QStringLiteral("marks.%1").arg(QLatin1String(key));
        seen.insert(uuid);
    }
    auto validCounters = [](const QJsonValue &value, qint64 minimum) {
        if (!value.isObject())
            return false;
        const auto counters = value.toObject();
        for (auto it = counters.begin(); it != counters.end(); ++it)
            if (it.key().trimmed().isEmpty() || it.value().toInteger(-1) < minimum)
                return false;
        return true;
    };
    if (!validCounters(doc["tombstones"], 1))
        return QStringLiteral("tombstones");
    const auto reading = doc["reading"].toObject();
    const double progress = reading["progress"].toDouble(-1);
    if (progress < 0 || progress > 1 || !reading["position"].isString() ||
        !validCounters(reading["secondsByDevice"], 0))
        return QStringLiteral("reading");
    for (const char *key : {"positionUpdatedAt", "openedAt", "finishedAt", "finishedUpdatedAt",
                            "wantAt", "wantUpdatedAt", "secondsRead"})
        if (reading.contains(key) && reading[key].toInteger(-1) < 0)
            return QStringLiteral("reading.%1").arg(QLatin1String(key));
    if (!doc["collections"].isArray())
        return QStringLiteral("collections");
    for (const auto &value : doc["collections"].toArray())
        if (value.toString().trimmed().isEmpty())
            return QStringLiteral("collections");
    if (doc.contains("overrides")) {
        const auto overrides = doc["overrides"].toObject();
        if (overrides["updatedAt"].toInteger(-1) < 0 ||
            (overrides.contains("seriesIndex") && !overrides["seriesIndex"].isNull() &&
             overrides["seriesIndex"].toDouble(-1) < 0))
            return QStringLiteral("overrides");
        for (const char *key : {"title", "author", "series"})
            if (overrides.contains(key) && !overrides[key].isNull() && !overrides[key].isString())
                return QStringLiteral("overrides.%1").arg(QLatin1String(key));
    }
    return {};
}

QHash<QString, qint64> parseSecondsByDevice(const QString &jsonText) {
    QHash<QString, qint64> out;
    if (jsonText.trimmed().isEmpty())
        return out;
    const QJsonObject obj = QJsonDocument::fromJson(jsonText.toUtf8()).object();
    for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
        const qint64 secs = qMax<qint64>(0, it.value().toVariant().toLongLong());
        if (!it.key().isEmpty() && secs > 0)
            out.insert(it.key(), secs);
    }
    return out;
}

QJsonObject serializeSecondsByDevice(const QHash<QString, qint64> &map) {
    QJsonObject obj;
    QStringList keys = map.keys();
    std::sort(keys.begin(), keys.end());
    for (const QString &k : std::as_const(keys)) {
        if (!k.isEmpty() && map.value(k) > 0)
            obj.insert(k, double(map.value(k)));
    }
    return obj;
}

QHash<QString, qint64> computeLocalDeviceSeconds(const Library *library, int bookId, qint64 localTotalSeconds,
                                                 const QString &myDeviceId) {
    QHash<QString, qint64> map =
        parseSecondsByDevice(library->bookSetting(bookId, QStringLiteral("sync_device_seconds")));
    qint64 otherSum = 0;
    for (auto it = map.cbegin(); it != map.cend(); ++it) {
        if (it.key() != myDeviceId)
            otherSum += qMax<qint64>(0, it.value());
    }
    const qint64 prevMine = map.value(myDeviceId, 0);
    const qint64 inferredMine = qMax<qint64>(0, localTotalSeconds - otherSum);
    const qint64 mine = qMax(prevMine, inferredMine);
    if (mine > 0)
        map.insert(myDeviceId, mine);
    return map;
}

QHash<QString, qint64> mergeDeviceSeconds(const QHash<QString, qint64> &a, const QHash<QString, qint64> &b,
                                          qint64 *totalOut = nullptr) {
    QHash<QString, qint64> merged = a;
    for (auto it = b.cbegin(); it != b.cend(); ++it) {
        if (it.key().isEmpty() || it.value() <= 0)
            continue;
        merged.insert(it.key(), qMax(merged.value(it.key(), 0), it.value()));
    }
    if (totalOut) {
        qint64 sum = 0;
        for (auto it = merged.cbegin(); it != merged.cend(); ++it)
            sum += qMax<qint64>(0, it.value());
        *totalOut = sum;
    }
    return merged;
}

struct SyncMark {
    QString uuid;
    QString kind;
    int chapter = 0;
    qint64 start = 0;
    qint64 end = 0;
    QString text;
    QString note;
    QString color;
    QString label;
    QString prefix;
    QString suffix;
    qint64 createdAt = 0;
    qint64 updatedAt = 0;
};

QJsonObject syncMarkToJson(const SyncMark &m) {
    return QJsonObject{
        {QStringLiteral("uuid"), m.uuid},
        {QStringLiteral("kind"), m.kind},
        {QStringLiteral("chapter"), m.chapter},
        {QStringLiteral("start"), double(m.start)},
        {QStringLiteral("end"), double(m.end)},
        {QStringLiteral("text"), m.text},
        {QStringLiteral("note"), m.note},
        {QStringLiteral("color"), m.color},
        {QStringLiteral("label"), m.label},
        {QStringLiteral("prefix"), m.prefix},
        {QStringLiteral("suffix"), m.suffix},
        {QStringLiteral("createdAt"), double(m.createdAt)},
        {QStringLiteral("updatedAt"), double(m.updatedAt)},
    };
}

SyncMark syncMarkFromJson(const QJsonObject &obj) {
    SyncMark m;
    m.uuid = obj.value(QStringLiteral("uuid")).toString().trimmed();
    m.kind = obj.value(QStringLiteral("kind")).toString().trimmed();
    if (m.kind != QLatin1String("bookmark") && m.kind != QLatin1String("highlight"))
        m.kind = QStringLiteral("highlight");
    m.chapter = qMax(0, obj.value(QStringLiteral("chapter")).toInt());
    m.start = qMax<qint64>(0, obj.value(QStringLiteral("start")).toVariant().toLongLong());
    m.end = qMax<qint64>(m.start, obj.value(QStringLiteral("end")).toVariant().toLongLong());
    m.text = obj.value(QStringLiteral("text")).toString();
    m.note = obj.value(QStringLiteral("note")).toString();
    m.color = obj.value(QStringLiteral("color")).toString();
    m.label = obj.value(QStringLiteral("label")).toString();
    m.prefix = obj.value(QStringLiteral("prefix")).toString();
    m.suffix = obj.value(QStringLiteral("suffix")).toString();
    m.createdAt = qMax<qint64>(0, obj.value(QStringLiteral("createdAt")).toVariant().toLongLong());
    m.updatedAt = qMax<qint64>(m.createdAt, obj.value(QStringLiteral("updatedAt")).toVariant().toLongLong());
    return m;
}

QHash<QString, SyncMark> loadLocalMarksByUuid(QSqlDatabase &db, int bookId, const QString &fingerprint,
                                               QString &error) {
    QHash<QString, SyncMark> out;
    bool hasUuid = false;
    if (!LibrarySchema::hasColumn(db, QStringLiteral("annotations"), QStringLiteral("uuid"), &hasUuid, &error))
        return out;
    QSqlQuery q(db);
    q.prepare(QStringLiteral(
                  "SELECT id, %1, kind, chapter, start, finish, text, note, color, label, prefix, suffix, "
                  "created_at, updated_at FROM annotations WHERE book_id = ? ORDER BY id ASC")
                  .arg(hasUuid ? QStringLiteral("uuid") : QStringLiteral("''")));
    q.addBindValue(bookId);
    if (!q.exec()) {
        error = q.lastError().text();
        return out;
    }
    while (q.next()) {
        SyncMark m;
        const int id = q.value(0).toInt();
        m.uuid = q.value(1).toString().trimmed();
        m.kind = q.value(2).toString();
        m.chapter = q.value(3).toInt();
        m.start = q.value(4).toLongLong();
        m.end = q.value(5).toLongLong();
        m.text = q.value(6).toString();
        m.note = q.value(7).toString();
        m.color = q.value(8).toString();
        m.label = q.value(9).toString();
        m.prefix = q.value(10).toString();
        m.suffix = q.value(11).toString();
        m.createdAt = q.value(12).toLongLong();
        m.updatedAt = q.value(13).toLongLong();
        if (m.uuid.isEmpty()) {
            const QString scope = fingerprint.isEmpty() ? QStringLiteral("book:%1").arg(bookId) : fingerprint;
            m.uuid = LibrarySchema::deterministicAnnotationUuid(scope, m.kind, m.chapter, m.start, m.end, m.text,
                                                                m.createdAt, id);
            if (hasUuid) {
                QSqlQuery fix(db);
                fix.prepare(QStringLiteral("UPDATE annotations SET uuid = ? WHERE id = ?"));
                fix.addBindValue(m.uuid);
                fix.addBindValue(id);
                if (!fix.exec() || fix.numRowsAffected() != 1) {
                    error = fix.lastError().isValid() ? fix.lastError().text() : QStringLiteral("Missing annotation");
                    return {};
                }
            }
        }
        if (out.contains(m.uuid)) {
            error = QStringLiteral("Duplicate annotation UUID");
            return {};
        }
        out.insert(m.uuid, std::move(m));
    }
    if (q.lastError().isValid())
        error = q.lastError().text();
    return out;
}

QVariant nonNullText(const QString &s) { return s.isNull() ? QStringLiteral("") : s; }

bool insertSyncMark(Library *library, int bookId, const SyncMark &mark, QString &error) {
    const int id = library->allocateAnnotationId();
    if (id <= 0) {
        error = QStringLiteral("Could not allocate annotation id");
        return false;
    }
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    QSqlQuery ins(library->database());
    ins.prepare(QStringLiteral(
        "INSERT INTO annotations (id, book_id, kind, chapter, start, finish, text, note, color, label, "
        "prefix, suffix, created_at, updated_at, uuid) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    ins.addBindValue(id);
    ins.addBindValue(bookId);
    ins.addBindValue(nonNullText(mark.kind));
    ins.addBindValue(mark.chapter);
    ins.addBindValue(mark.start);
    ins.addBindValue(mark.end);
    ins.addBindValue(nonNullText(mark.text));
    ins.addBindValue(nonNullText(mark.note));
    ins.addBindValue(nonNullText(mark.color));
    ins.addBindValue(nonNullText(mark.label));
    ins.addBindValue(nonNullText(mark.prefix));
    ins.addBindValue(nonNullText(mark.suffix));
    ins.addBindValue(mark.createdAt > 0 ? mark.createdAt : now);
    ins.addBindValue(mark.updatedAt > 0 ? mark.updatedAt : now);
    ins.addBindValue(nonNullText(mark.uuid));
    if (!ins.exec() || ins.numRowsAffected() != 1) {
        error = ins.lastError().text();
        return false;
    }
    return true;
}

bool pickRemoteMark(const SyncMark &local, const SyncMark &remote) {
    if (remote.updatedAt != local.updatedAt)
        return remote.updatedAt > local.updatedAt;
    if (remote.note.size() != local.note.size())
        return remote.note.size() > local.note.size();
    return false;
}

// ---------------------------------------------------------------------------
// Pure-C++, zero-eval Lua table literal parser & serializer (KOReader .sdr)
// ---------------------------------------------------------------------------
class LuaLiteralParser {
public:
    explicit LuaLiteralParser(QStringView src) : m_src(src) {}

    bool parseRoot(QVariantMap *out, QString *errorOut) {
        if (m_src.size() > kMaxLuaInputChars) {
            fail(QStringLiteral("Lua sidecar exceeds maximum allowed size."));
            if (errorOut)
                *errorOut = m_error;
            return false;
        }
        if (!skipWsAndComments()) {
            if (errorOut)
                *errorOut = m_error;
            return false;
        }
        if (matchKeyword(QStringLiteral("return"))) {
            if (!skipWsAndComments()) {
                if (errorOut)
                    *errorOut = m_error;
                return false;
            }
        }
        if (eof() || peek() != QLatin1Char('{')) {
            fail(QStringLiteral("Expected Lua table literal '{'."));
            if (errorOut)
                *errorOut = m_error;
            return false;
        }
        QVariantMap root;
        if (!parseTable(&root, 0)) {
            if (errorOut)
                *errorOut = m_error;
            return false;
        }
        if (!skipWsAndComments()) {
            if (errorOut)
                *errorOut = m_error;
            return false;
        }
        if (!eof() && peek() == QLatin1Char(';')) {
            ++m_pos;
            if (!skipWsAndComments()) {
                if (errorOut)
                    *errorOut = m_error;
                return false;
            }
        }
        if (!eof()) {
            fail(QStringLiteral("Unexpected trailing tokens after Lua table literal."));
            if (errorOut)
                *errorOut = m_error;
            return false;
        }
        if (out)
            *out = std::move(root);
        return true;
    }

private:
    bool eof() const { return m_pos >= m_src.size(); }
    QChar peek(qsizetype offset = 0) const {
        return (m_pos + offset < m_src.size()) ? m_src.at(m_pos + offset) : QChar();
    }
    void fail(const QString &msg) {
        if (m_error.isEmpty())
            m_error = msg;
    }

    static bool isIdentStart(QChar c) { return c == QLatin1Char('_') || (c >= QLatin1Char('a') && c <= QLatin1Char('z')) ||
                                             (c >= QLatin1Char('A') && c <= QLatin1Char('Z')); }
    static bool isIdentChar(QChar c) { return isIdentStart(c) || (c >= QLatin1Char('0') && c <= QLatin1Char('9')); }
    static bool isHexDigit(QChar c) {
        return (c >= QLatin1Char('0') && c <= QLatin1Char('9')) || (c >= QLatin1Char('a') && c <= QLatin1Char('f')) ||
               (c >= QLatin1Char('A') && c <= QLatin1Char('F'));
    }

    bool matchKeyword(QStringView kw) {
        if (m_pos + kw.size() > m_src.size())
            return false;
        if (m_src.sliced(m_pos, kw.size()) != kw)
            return false;
        if (m_pos + kw.size() < m_src.size() && isIdentChar(m_src.at(m_pos + kw.size())))
            return false;
        m_pos += kw.size();
        return true;
    }

    bool matchLongBracketOpen(int *eqCountOut) {
        if (eof() || peek() != QLatin1Char('['))
            return false;
        qsizetype p = m_pos + 1;
        int eq = 0;
        while (p < m_src.size() && m_src.at(p) == QLatin1Char('=')) {
            ++eq;
            ++p;
        }
        if (p < m_src.size() && m_src.at(p) == QLatin1Char('[')) {
            m_pos = p + 1;
            if (eqCountOut)
                *eqCountOut = eq;
            return true;
        }
        return false;
    }

    bool readLongBracketBody(int eqCount, QString *out) {
        if (!eof() && peek() == QLatin1Char('\r')) {
            ++m_pos;
            if (!eof() && peek() == QLatin1Char('\n'))
                ++m_pos;
        } else if (!eof() && peek() == QLatin1Char('\n')) {
            ++m_pos;
        }
        const qsizetype start = m_pos;
        while (!eof()) {
            if (peek() == QLatin1Char(']')) {
                qsizetype p = m_pos + 1;
                int eq = 0;
                while (p < m_src.size() && eq < eqCount && m_src.at(p) == QLatin1Char('=')) {
                    ++eq;
                    ++p;
                }
                if (eq == eqCount && p < m_src.size() && m_src.at(p) == QLatin1Char(']')) {
                    if (out)
                        *out = m_src.sliced(start, m_pos - start).toString();
                    m_pos = p + 1;
                    return true;
                }
            }
            ++m_pos;
        }
        fail(QStringLiteral("Unterminated Lua long bracket string/comment."));
        return false;
    }

    bool skipWsAndComments() {
        while (!eof()) {
            const QChar c = peek();
            if (c == QLatin1Char(' ') || c == QLatin1Char('\t') || c == QLatin1Char('\r') ||
                c == QLatin1Char('\n') || c == QLatin1Char('\v') || c == QLatin1Char('\f')) {
                ++m_pos;
                continue;
            }
            if (c == QLatin1Char('-') && peek(1) == QLatin1Char('-')) {
                m_pos += 2;
                int eq = 0;
                if (matchLongBracketOpen(&eq)) {
                    if (!readLongBracketBody(eq, nullptr))
                        return false;
                } else {
                    while (!eof() && peek() != QLatin1Char('\n'))
                        ++m_pos;
                }
                continue;
            }
            break;
        }
        return true;
    }

    bool parseQuotedString(QChar quote, QString *out) {
        ++m_pos;  // consume opening quote
        QString result;
        QByteArray pendingBytes;
        auto flushBytes = [&] {
            if (!pendingBytes.isEmpty()) {
                result.append(QString::fromUtf8(pendingBytes));
                pendingBytes.clear();
            }
        };
        while (!eof()) {
            const QChar c = peek();
            if (c == quote) {
                ++m_pos;
                flushBytes();
                if (out)
                    *out = std::move(result);
                return true;
            }
            if (c == QLatin1Char('\n') || c == QLatin1Char('\r')) {
                fail(QStringLiteral("Unterminated Lua string literal."));
                return false;
            }
            if (c == QLatin1Char('\\')) {
                ++m_pos;
                if (eof()) {
                    fail(QStringLiteral("Unterminated Lua escape sequence."));
                    return false;
                }
                const QChar esc = peek();
                ++m_pos;
                if (esc == QLatin1Char('n')) {
                    flushBytes();
                    result.append(QLatin1Char('\n'));
                } else if (esc == QLatin1Char('r')) {
                    flushBytes();
                    result.append(QLatin1Char('\r'));
                } else if (esc == QLatin1Char('t')) {
                    flushBytes();
                    result.append(QLatin1Char('\t'));
                } else if (esc == QLatin1Char('\\') || esc == QLatin1Char('"') || esc == QLatin1Char('\'')) {
                    flushBytes();
                    result.append(esc);
                } else if (esc == QLatin1Char('a')) {
                    flushBytes();
                    result.append(QLatin1Char('\a'));
                } else if (esc == QLatin1Char('b')) {
                    flushBytes();
                    result.append(QLatin1Char('\b'));
                } else if (esc == QLatin1Char('f')) {
                    flushBytes();
                    result.append(QLatin1Char('\f'));
                } else if (esc == QLatin1Char('v')) {
                    flushBytes();
                    result.append(QLatin1Char('\v'));
                } else if (esc == QLatin1Char('\n')) {
                    flushBytes();
                    result.append(QLatin1Char('\n'));
                } else if (esc == QLatin1Char('\r')) {
                    if (!eof() && peek() == QLatin1Char('\n'))
                        ++m_pos;
                    flushBytes();
                    result.append(QLatin1Char('\n'));
                } else if (esc == QLatin1Char('z')) {
                    while (!eof() && (peek() == QLatin1Char(' ') || peek() == QLatin1Char('\t') ||
                                      peek() == QLatin1Char('\r') || peek() == QLatin1Char('\n')))
                        ++m_pos;
                } else if (esc == QLatin1Char('x')) {
                    if (m_pos + 2 > m_src.size() || !isHexDigit(peek(0)) || !isHexDigit(peek(1))) {
                        fail(QStringLiteral("Invalid \\x escape in Lua string."));
                        return false;
                    }
                    bool ok = false;
                    const uint byteVal = m_src.sliced(m_pos, 2).toUInt(&ok, 16);
                    m_pos += 2;
                    if (!ok) {
                        fail(QStringLiteral("Invalid \\x escape in Lua string."));
                        return false;
                    }
                    pendingBytes.append(static_cast<char>(byteVal & 0xFFu));
                } else if (esc == QLatin1Char('u')) {
                    if (eof() || peek() != QLatin1Char('{')) {
                        fail(QStringLiteral("Invalid \\u escape in Lua string."));
                        return false;
                    }
                    ++m_pos;
                    const qsizetype hexStart = m_pos;
                    while (!eof() && isHexDigit(peek()))
                        ++m_pos;
                    if (m_pos == hexStart || eof() || peek() != QLatin1Char('}')) {
                        fail(QStringLiteral("Invalid \\u{} escape in Lua string."));
                        return false;
                    }
                    bool ok = false;
                    const uint cp = m_src.sliced(hexStart, m_pos - hexStart).toUInt(&ok, 16);
                    ++m_pos;  // consume '}'
                    if (!ok || cp > 0x10FFFFu) {
                        fail(QStringLiteral("Out-of-range \\u{} codepoint in Lua string."));
                        return false;
                    }
                    flushBytes();
                    const char32_t cp32 = char32_t(cp);
                    result.append(QString::fromUcs4(&cp32, 1));
                } else if (esc >= QLatin1Char('0') && esc <= QLatin1Char('9')) {
                    int val = esc.unicode() - '0';
                    for (int k = 0; k < 2 && !eof() && peek() >= QLatin1Char('0') && peek() <= QLatin1Char('9'); ++k) {
                        val = val * 10 + (peek().unicode() - '0');
                        ++m_pos;
                    }
                    if (val > 255) {
                        fail(QStringLiteral("Decimal byte escape > 255 in Lua string."));
                        return false;
                    }
                    pendingBytes.append(static_cast<char>(val & 0xFF));
                } else {
                    flushBytes();
                    result.append(esc);
                }
                continue;
            }
            flushBytes();
            result.append(c);
            ++m_pos;
        }
        fail(QStringLiteral("Unterminated Lua string literal."));
        return false;
    }

    bool parseNumber(QVariant *out) {
        const qsizetype start = m_pos;
        const bool negative = (peek() == QLatin1Char('-'));
        if (negative || peek() == QLatin1Char('+'))
            ++m_pos;
        if (peek() == QLatin1Char('0') && (peek(1) == QLatin1Char('x') || peek(1) == QLatin1Char('X'))) {
            m_pos += 2;
            const qsizetype hexStart = m_pos;
            while (!eof() && isHexDigit(peek()))
                ++m_pos;
            if (m_pos == hexStart || (!eof() && isIdentChar(peek()))) {
                fail(QStringLiteral("Malformed hex literal in Lua table."));
                return false;
            }
            bool ok = false;
            const quint64 mag = m_src.sliced(hexStart, m_pos - hexStart).toULongLong(&ok, 16);
            if (!ok || mag > quint64(std::numeric_limits<qint64>::max())) {
                fail(QStringLiteral("Hex literal out of range in Lua table."));
                return false;
            }
            if (out)
                *out = negative ? -qint64(mag) : qint64(mag);
            return true;
        }
        bool hasDigits = false;
        bool isFloat = false;
        while (!eof() && peek() >= QLatin1Char('0') && peek() <= QLatin1Char('9')) {
            hasDigits = true;
            ++m_pos;
        }
        if (!eof() && peek() == QLatin1Char('.')) {
            isFloat = true;
            ++m_pos;
            while (!eof() && peek() >= QLatin1Char('0') && peek() <= QLatin1Char('9')) {
                hasDigits = true;
                ++m_pos;
            }
        }
        if (!hasDigits) {
            fail(QStringLiteral("Malformed number literal in Lua table."));
            return false;
        }
        if (!eof() && (peek() == QLatin1Char('e') || peek() == QLatin1Char('E'))) {
            isFloat = true;
            ++m_pos;
            if (!eof() && (peek() == QLatin1Char('+') || peek() == QLatin1Char('-')))
                ++m_pos;
            const qsizetype expStart = m_pos;
            while (!eof() && peek() >= QLatin1Char('0') && peek() <= QLatin1Char('9'))
                ++m_pos;
            if (m_pos == expStart) {
                fail(QStringLiteral("Malformed exponent in Lua number literal."));
                return false;
            }
        }
        if (!eof() && isIdentChar(peek())) {
            fail(QStringLiteral("Unexpected identifier suffix on Lua number literal."));
            return false;
        }
        const QStringView token = m_src.sliced(start, m_pos - start);
        if (!isFloat) {
            bool okInt = false;
            const qint64 iv = token.toLongLong(&okInt);
            if (okInt) {
                if (out)
                    *out = iv;
                return true;
            }
        }
        bool okDbl = false;
        const double dv = token.toDouble(&okDbl);
        if (!okDbl || !std::isfinite(dv)) {
            fail(QStringLiteral("Non-finite number in Lua table."));
            return false;
        }
        if (out)
            *out = dv;
        return true;
    }

    bool parseValue(QVariant *out, int depth) {
        if (!skipWsAndComments())
            return false;
        if (eof()) {
            fail(QStringLiteral("Unexpected end of Lua input while expecting value."));
            return false;
        }
        const QChar c = peek();
        if (c == QLatin1Char('{')) {
            QVariantMap sub;
            if (!parseTable(&sub, depth + 1))
                return false;
            if (out)
                *out = std::move(sub);
            return true;
        }
        if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            QString s;
            if (!parseQuotedString(c, &s))
                return false;
            if (out)
                *out = std::move(s);
            return true;
        }
        if (c == QLatin1Char('[')) {
            int eq = 0;
            if (matchLongBracketOpen(&eq)) {
                QString s;
                if (!readLongBracketBody(eq, &s))
                    return false;
                if (out)
                    *out = std::move(s);
                return true;
            }
        }
        if ((c >= QLatin1Char('0') && c <= QLatin1Char('9')) || c == QLatin1Char('-') || c == QLatin1Char('+') ||
            (c == QLatin1Char('.') && peek(1) >= QLatin1Char('0') && peek(1) <= QLatin1Char('9'))) {
            return parseNumber(out);
        }
        if (isIdentStart(c)) {
            if (matchKeyword(QStringLiteral("true"))) {
                if (out)
                    *out = true;
                return true;
            }
            if (matchKeyword(QStringLiteral("false"))) {
                if (out)
                    *out = false;
                return true;
            }
            if (matchKeyword(QStringLiteral("nil"))) {
                if (out)
                    *out = QVariant();
                return true;
            }
            fail(QStringLiteral("Disallowed non-literal Lua expression."));
            return false;
        }
        fail(QStringLiteral("Unexpected token in Lua table literal."));
        return false;
    }

    bool parseTable(QVariantMap *out, int depth) {
        if (depth > kMaxLuaNestingDepth) {
            fail(QStringLiteral("Lua table nesting depth limit exceeded."));
            return false;
        }
        ++m_pos;  // consume '{'
        int nextArrayIndex = 1;
        while (true) {
            if (!skipWsAndComments())
                return false;
            if (eof()) {
                fail(QStringLiteral("Unterminated Lua table literal."));
                return false;
            }
            if (peek() == QLatin1Char('}')) {
                ++m_pos;
                return true;
            }

            QString key;
            bool hasExplicitKey = false;
            const QChar c = peek();
            const bool isLongStrElem =
                (c == QLatin1Char('[') && (peek(1) == QLatin1Char('[') || peek(1) == QLatin1Char('=')));

            if (c == QLatin1Char('[') && !isLongStrElem) {
                ++m_pos;  // consume '['
                if (!skipWsAndComments())
                    return false;
                QVariant keyVal;
                if (!parseValue(&keyVal, depth + 1))
                    return false;
                if (keyVal.typeId() == QMetaType::QVariantMap || !keyVal.isValid()) {
                    fail(QStringLiteral("Unsupported non-scalar Lua table key."));
                    return false;
                }
                if (keyVal.typeId() == QMetaType::QString)
                    key = keyVal.toString();
                else if (keyVal.typeId() == QMetaType::LongLong)
                    key = QString::number(keyVal.toLongLong());
                else if (keyVal.typeId() == QMetaType::Double)
                    key = QString::number(keyVal.toDouble(), 'g', 15);
                else if (keyVal.typeId() == QMetaType::Bool)
                    key = keyVal.toBool() ? QStringLiteral("true") : QStringLiteral("false");
                else
                    key = keyVal.toString();

                if (!skipWsAndComments())
                    return false;
                if (eof() || peek() != QLatin1Char(']')) {
                    fail(QStringLiteral("Expected ']' closing Lua table key."));
                    return false;
                }
                ++m_pos;
                if (!skipWsAndComments())
                    return false;
                if (eof() || peek() != QLatin1Char('=')) {
                    fail(QStringLiteral("Expected '=' after Lua table key."));
                    return false;
                }
                ++m_pos;
                hasExplicitKey = true;
            } else if (isIdentStart(c)) {
                const qsizetype saved = m_pos;
                while (!eof() && isIdentChar(peek()))
                    ++m_pos;
                const QString ident = m_src.sliced(saved, m_pos - saved).toString();
                if (!skipWsAndComments())
                    return false;
                if (!eof() && peek() == QLatin1Char('=') && peek(1) != QLatin1Char('=')) {
                    ++m_pos;
                    key = ident;
                    hasExplicitKey = true;
                } else {
                    m_pos = saved;
                }
            }

            QVariant val;
            if (!parseValue(&val, depth))
                return false;
            if (!hasExplicitKey)
                key = QString::number(nextArrayIndex++);
            if (out) {
                if (val.isValid())
                    out->insert(key, std::move(val));
                else
                    out->remove(key);
            }

            if (!skipWsAndComments())
                return false;
            if (!eof() && (peek() == QLatin1Char(',') || peek() == QLatin1Char(';'))) {
                ++m_pos;
                continue;
            }
            if (!eof() && peek() == QLatin1Char('}')) {
                ++m_pos;
                return true;
            }
            fail(QStringLiteral("Expected ',' or '}' in Lua table literal."));
            return false;
        }
    }

    QStringView m_src;
    qsizetype m_pos = 0;
    QString m_error;
};

QString luaEscapeString(const QString &raw) {
    QString out;
    out.reserve(raw.size() + 2);
    out.append(QLatin1Char('"'));
    for (const QChar c : raw) {
        const ushort u = c.unicode();
        if (u == '\\')
            out.append(QStringLiteral("\\\\"));
        else if (u == '"')
            out.append(QStringLiteral("\\\""));
        else if (u == '\n')
            out.append(QStringLiteral("\\n"));
        else if (u == '\r')
            out.append(QStringLiteral("\\r"));
        else if (u == '\t')
            out.append(QStringLiteral("\\t"));
        else if (u < 0x20u)
            out.append(QStringLiteral("\\x%1").arg(u, 2, 16, QLatin1Char('0')));
        else
            out.append(c);
    }
    out.append(QLatin1Char('"'));
    return out;
}

bool isCanonicalIntKey(const QString &key, qint64 *intOut) {
    if (key.isEmpty())
        return false;
    bool ok = false;
    const qint64 v = key.toLongLong(&ok);
    if (!ok || QString::number(v) != key)
        return false;
    if (intOut)
        *intOut = v;
    return true;
}

void writeLuaValue(QString &out, const QVariant &val, int indent);

void writeLuaTable(QString &out, const QVariantMap &map, int indent) {
    if (map.isEmpty()) {
        out.append(QStringLiteral("{}"));
        return;
    }
    QList<QPair<qint64, QString>> intKeys;
    QStringList strKeys;
    for (auto it = map.cbegin(); it != map.cend(); ++it) {
        qint64 iv = 0;
        if (isCanonicalIntKey(it.key(), &iv))
            intKeys.append({iv, it.key()});
        else
            strKeys.append(it.key());
    }
    std::sort(intKeys.begin(), intKeys.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    std::sort(strKeys.begin(), strKeys.end());

    const QString pad(indent + 4, QLatin1Char(' '));
    const QString closePad(indent, QLatin1Char(' '));
    out.append(QStringLiteral("{\n"));
    for (const auto &[iv, k] : std::as_const(intKeys)) {
        out.append(pad);
        out.append(QStringLiteral("[%1] = ").arg(iv));
        writeLuaValue(out, map.value(k), indent + 4);
        out.append(QStringLiteral(",\n"));
    }
    for (const QString &k : std::as_const(strKeys)) {
        out.append(pad);
        out.append(QLatin1Char('['));
        out.append(luaEscapeString(k));
        out.append(QStringLiteral("] = "));
        writeLuaValue(out, map.value(k), indent + 4);
        out.append(QStringLiteral(",\n"));
    }
    out.append(closePad);
    out.append(QLatin1Char('}'));
}

void writeLuaValue(QString &out, const QVariant &val, int indent) {
    switch (val.typeId()) {
    case QMetaType::Bool:
        out.append(val.toBool() ? QStringLiteral("true") : QStringLiteral("false"));
        break;
    case QMetaType::Int:
    case QMetaType::UInt:
    case QMetaType::LongLong:
    case QMetaType::ULongLong:
        out.append(QString::number(val.toLongLong()));
        break;
    case QMetaType::Float:
    case QMetaType::Double: {
        const double d = val.toDouble();
        out.append(std::isfinite(d) ? QString::number(d, 'g', 15) : QStringLiteral("0"));
        break;
    }
    case QMetaType::QVariantMap:
        writeLuaTable(out, val.toMap(), indent);
        break;
    case QMetaType::QString:
        out.append(luaEscapeString(val.toString()));
        break;
    default:
        out.append(val.isValid() ? luaEscapeString(val.toString()) : QStringLiteral("nil"));
        break;
    }
}

QString mapKoreaderColor(const QString &raw) {
    const QString c = raw.trimmed().toLower();
    if (c == QLatin1String("green") || c == QLatin1String("olive"))
        return QStringLiteral("green");
    if (c == QLatin1String("blue") || c == QLatin1String("cyan"))
        return QStringLiteral("blue");
    if (c == QLatin1String("pink") || c == QLatin1String("red") || c == QLatin1String("purple") ||
        c == QLatin1String("orange"))
        return QStringLiteral("pink");
    return QStringLiteral("yellow");
}

qint64 parseKoreaderDateTime(const QString &dt, qint64 fallbackEpoch) {
    if (dt.trimmed().isEmpty())
        return fallbackEpoch;
    QDateTime parsed = QDateTime::fromString(dt.trimmed(), QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    if (!parsed.isValid())
        parsed = QDateTime::fromString(dt.trimmed(), Qt::ISODate);
    return parsed.isValid() ? parsed.toSecsSinceEpoch() : fallbackEpoch;
}

}  // namespace

SyncBridge::SyncBridge(Library *library, QObject *parent) : QObject(parent), m_library(library) {
    QSettings s = syncSettings();
    m_folder = normalizeFolderPath(s.value(QStringLiteral("sync/folder")).toString());
    m_autoSync = s.value(QStringLiteral("sync/autoSync"), false).toBool();
    m_mirrorMarkdown = s.value(QStringLiteral("sync/mirrorMarkdown"), true).toBool();
    m_koreaderEnabled = s.value(QStringLiteral("sync/koreader"), false).toBool();
    m_deviceId = s.value(QStringLiteral("sync/deviceId")).toString().trimmed();
    if (m_deviceId.isEmpty())
        m_deviceId = QUuid::createUuid().toString(QUuid::WithoutBraces);

    m_autoSyncTimer.setSingleShot(true);
    m_autoSyncTimer.setInterval(1500);
    connect(&m_autoSyncTimer, &QTimer::timeout, this, &SyncBridge::flushAutoSync);

    if (m_library) {
        connect(m_library, &Library::bookUpdated, this, &SyncBridge::scheduleAutoSync);
        connect(m_library, &Library::bookChanged, this, &SyncBridge::scheduleAutoSync);
    }
}

SyncBridge::~SyncBridge() = default;

void SyncBridge::setFolder(const QString &folder) {
    const QString cleaned = normalizeFolderPath(folder);
    if (cleaned == m_folder)
        return;
    m_folder = cleaned;
    QSettings s = syncSettings();
    s.setValue(QStringLiteral("sync/folder"), m_folder);
    if (s.value(QStringLiteral("sync/deviceId")).toString().trimmed().isEmpty())
        s.setValue(QStringLiteral("sync/deviceId"), m_deviceId);
    emit changed();
}

void SyncBridge::setAutoSync(bool enabled) {
    if (enabled == m_autoSync)
        return;
    m_autoSync = enabled;
    QSettings s = syncSettings();
    s.setValue(QStringLiteral("sync/autoSync"), m_autoSync);
    if (!m_autoSync) {
        m_autoSyncTimer.stop();
        m_pendingAutoSyncIds.clear();
    }
    emit changed();
}

void SyncBridge::setMirrorMarkdown(bool enabled) {
    if (enabled == m_mirrorMarkdown)
        return;
    m_mirrorMarkdown = enabled;
    QSettings s = syncSettings();
    s.setValue(QStringLiteral("sync/mirrorMarkdown"), m_mirrorMarkdown);
    emit changed();
}

void SyncBridge::setKoreaderEnabled(bool enabled) {
    if (enabled == m_koreaderEnabled)
        return;
    m_koreaderEnabled = enabled;
    QSettings s = syncSettings();
    s.setValue(QStringLiteral("sync/koreader"), m_koreaderEnabled);
    emit changed();
}

void SyncBridge::setDeviceId(const QString &id) {
    const QString cleaned = id.trimmed();
    if (!cleaned.isEmpty())
        m_deviceId = cleaned;
}

QString SyncBridge::resolveFolder(const QString &folderOverride) const {
    const QString cleaned = normalizeFolderPath(folderOverride);
    return cleaned.isEmpty() ? m_folder : cleaned;
}

bool SyncBridge::parseLuaTableLiteral(const QString &luaText, QVariantMap *out, QString *errorOut) {
    LuaLiteralParser parser(luaText);
    return parser.parseRoot(out, errorOut);
}

QString SyncBridge::serializeLuaTableLiteral(const QVariantMap &table) {
    QString out = QStringLiteral("-- Saved by Clothbound\nreturn ");
    writeLuaTable(out, table, 0);
    out.append(QLatin1Char('\n'));
    return out;
}

QString SyncBridge::koreaderMetadataPathFor(const QString &bookPath) {
    if (bookPath.trimmed().isEmpty())
        return {};
    const QFileInfo fi(bookPath);
    const QString fileName = fi.fileName();
    const qsizetype dot = fileName.lastIndexOf(QLatin1Char('.'));
    const QString stem = dot > 0 ? fileName.left(dot) : fileName;
    const QString ext = dot > 0 ? fileName.mid(dot + 1).toLower() : QStringLiteral("epub");
    if (stem.isEmpty())
        return {};
    return QDir(fi.absolutePath()).filePath(QStringLiteral("%1.sdr/metadata.%2.lua").arg(stem, ext));
}

QVariantMap SyncBridge::status() const {
    int syncedFiles = 0;
    const bool folderExists = !m_folder.isEmpty() && QFileInfo(m_folder).isDir();
    if (folderExists) {
        const QDir booksDir(QDir(m_folder).filePath(QStringLiteral("books")));
        if (booksDir.exists())
            syncedFiles = int(booksDir.entryList({QStringLiteral("*.json")}, QDir::Files).size());
    }
    return {
        {QStringLiteral("folder"), m_folder},
        {QStringLiteral("configured"), !m_folder.isEmpty()},
        {QStringLiteral("folderExists"), folderExists},
        {QStringLiteral("autoSync"), m_autoSync},
        {QStringLiteral("mirrorMarkdown"), m_mirrorMarkdown},
        {QStringLiteral("koreaderEnabled"), m_koreaderEnabled},
        {QStringLiteral("deviceId"), m_deviceId},
        {QStringLiteral("syncedFiles"), syncedFiles},
        {QStringLiteral("lastSummary"), m_lastSummary},
        {QStringLiteral("lastError"), m_lastError},
    };
}

void SyncBridge::scheduleAutoSync(int bookId) {
    if (!m_autoSync || m_syncing || m_folder.isEmpty() || bookId <= 0)
        return;
    m_pendingAutoSyncIds.insert(bookId);
    m_autoSyncTimer.start();
}

void SyncBridge::flushAutoSync() {
    if (!m_autoSync || m_syncing || m_folder.isEmpty() || m_pendingAutoSyncIds.isEmpty())
        return;
    const QSet<int> ids = m_pendingAutoSyncIds;
    m_pendingAutoSyncIds.clear();
    QStringList errors;
    for (int id : ids)
        if (!syncBook(id) && !m_lastError.isEmpty())
            errors.append(m_lastError);
    if (!errors.isEmpty()) {
        m_lastError = errors.join(QLatin1Char('\n'));
        m_lastSummary = m_lastError;
        emit changed();
    }
}

bool SyncBridge::fail(const QString &path, const QString &reason) {
    if (!m_lastError.isEmpty())
        m_lastError += QLatin1Char('\n');
    QString source = path;
    const QFileInfo info(path);
    if (m_library && info.suffix() == QLatin1String("json")) {
        const auto ids = m_library->bookIdsForFingerprint(info.completeBaseName());
        if (!ids.isEmpty())
            source = QStringLiteral("%1 (%2)").arg(m_library->record(ids.first()).title, path);
    }
    m_lastError += QStringLiteral("%1: %2").arg(source, reason.isEmpty() ? QStringLiteral("Sync failed") : reason);
    return false;
}

bool SyncBridge::readBackup(const QString &path, QByteArray &bytes) {
    if (!QFileInfo(path).isFile())
        return fail(path, QStringLiteral("Expected a regular sync file"));
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return fail(path, file.errorString());
    bytes = file.readAll();
    if (file.error() != QFileDevice::NoError)
        return fail(path, file.errorString());
    return true;
}

bool SyncBridge::readKoreaderTable(const QString &path, QVariantMap &table) {
    QByteArray bytes;
    if (!readBackup(path, bytes))
        return false;
    QString parseError;
    if (!parseLuaTableLiteral(QString::fromUtf8(bytes), &table, &parseError))
        return fail(path, parseError);
    return true;
}

bool SyncBridge::readSyncDocument(const QString &path, const QString &fingerprint, QJsonObject &doc, bool allowMissing) {
    const QFileInfo info(path);
    if (allowMissing && !info.exists() && !info.isSymLink())
        return true;
    QByteArray bytes;
    if (!readBackup(path, bytes))
        return false;
    QJsonParseError error;
    const QJsonDocument parsed = QJsonDocument::fromJson(bytes, &error);
    if (error.error != QJsonParseError::NoError)
        return fail(path, error.errorString());
    if (!parsed.isObject())
        return fail(path, QStringLiteral("Expected a JSON object"));
    doc = parsed.object();
    const QString field = invalidSyncField(doc, fingerprint);
    if (!field.isEmpty())
        return fail(path, QStringLiteral("Invalid or unsupported sync field '%1'").arg(field));
    return true;
}

bool SyncBridge::exportBookToFolder(int bookId, const QString &syncFolder, bool *wroteMarkdown, bool *wroteKoreader) {
    if (wroteMarkdown)
        *wroteMarkdown = false;
    if (wroteKoreader)
        *wroteKoreader = false;
    if (!m_library || bookId <= 0)
        return false;

    const BookRecord rec = m_library->record(bookId);
    if (rec.id <= 0 || !rec.visible())
        return false;

    QString fp = m_library->fingerprintFor(bookId);
    if (fp.isEmpty() && !rec.path.isEmpty() && QFileInfo::exists(rec.path))
        fp = Scanner::fingerprintFor(rec.path);
    if (!isSafeFingerprint(fp))
        return false;

    const QString jsonPath = QDir(syncFolder).filePath(QStringLiteral("books/%1.json").arg(fp));
    QJsonObject remoteDoc;
    if (!readSyncDocument(jsonPath, fp, remoteDoc, true))
        return false;

    QSqlDatabase db = m_library->database();
    const QJsonObject remoteReading = remoteDoc.value(QStringLiteral("reading")).toObject();

    // 1. Reading state LWW merge with any existing remote JSON (never clobber newer remote data).
    const qint64 localPosTs = m_library->positionUpdatedAt(bookId);
    const qint64 remotePosTs = remoteReading.value(QStringLiteral("positionUpdatedAt")).toVariant().toLongLong();
    const double remoteProgress =
        std::clamp(remoteReading.value(QStringLiteral("progress")).toDouble(0.0), 0.0, 1.0);
    const QString remotePosition = remoteReading.value(QStringLiteral("position")).toString();

    double outProgress = rec.progress;
    QString outPosition = rec.position;
    qint64 outPosTs = localPosTs;
    if (remotePosTs > localPosTs ||
        (remotePosTs == localPosTs && remotePosTs > 0 && remoteProgress > rec.progress)) {
        outProgress = remoteProgress;
        outPosition = remotePosition;
        outPosTs = remotePosTs;
    }

    const qint64 outOpenedAt = qMax(rec.openedAt, remoteReading.value(QStringLiteral("openedAt")).toVariant().toLongLong());

    const qint64 localFinTs = m_library->finishedUpdatedAt(bookId);
    const qint64 remoteFinTs = remoteReading.value(QStringLiteral("finishedUpdatedAt")).toVariant().toLongLong();
    const qint64 remoteFinAt = remoteReading.value(QStringLiteral("finishedAt")).toVariant().toLongLong();
    qint64 outFinAt = rec.finishedAt;
    qint64 outFinTs = localFinTs;
    if (remoteFinTs > localFinTs) {
        outFinAt = remoteFinAt;
        outFinTs = remoteFinTs;
    } else if (remoteFinTs == localFinTs) {
        outFinAt = qMax(rec.finishedAt, remoteFinAt);
    }

    const qint64 localWantTs = m_library->wantUpdatedAt(bookId);
    const qint64 remoteWantTs = remoteReading.value(QStringLiteral("wantUpdatedAt")).toVariant().toLongLong();
    const qint64 remoteWantAt = remoteReading.value(QStringLiteral("wantAt")).toVariant().toLongLong();
    qint64 outWantAt = rec.wantAt;
    qint64 outWantTs = localWantTs;
    if (remoteWantTs > localWantTs) {
        outWantAt = remoteWantAt;
        outWantTs = remoteWantTs;
    } else if (remoteWantTs == localWantTs) {
        outWantAt = qMax(rec.wantAt, remoteWantAt);
    }

    // 2. Per-device G-Counter secondsRead map (no double counting across syncs).
    const QHash<QString, qint64> localDevSecs =
        computeLocalDeviceSeconds(m_library, bookId, rec.secondsRead, m_deviceId);
    QHash<QString, qint64> remoteDevSecs;
    const QJsonObject remoteSecObj = remoteReading.value(QStringLiteral("secondsByDevice")).toObject();
    for (auto it = remoteSecObj.constBegin(); it != remoteSecObj.constEnd(); ++it) {
        const qint64 v = qMax<qint64>(0, it.value().toVariant().toLongLong());
        if (!it.key().isEmpty() && v > 0)
            remoteDevSecs.insert(it.key(), v);
    }
    qint64 mergedTotalSecs = 0;
    const QHash<QString, qint64> mergedDevSecs = mergeDeviceSeconds(localDevSecs, remoteDevSecs, &mergedTotalSecs);
    if (!m_library->isReadOnly() && !localDevSecs.isEmpty()) {
        const QString serializedLocal =
            QString::fromUtf8(QJsonDocument(serializeSecondsByDevice(localDevSecs)).toJson(QJsonDocument::Compact));
        QString error;
        if (m_library->bookSetting(bookId, QStringLiteral("sync_device_seconds")) != serializedLocal &&
            !LibrarySchema::writeBookSetting(db, bookId, QStringLiteral("sync_device_seconds"), serializedLocal, &error))
            return fail(jsonPath, error);
    }

    // 3. Collections set-union (case-insensitive deduplication).
    QStringList collections;
    QSet<QString> seenColsLower;
    auto addColName = [&](const QString &name) {
        const QString trimmed = name.trimmed();
        const QString low = trimmed.toLower();
        if (!trimmed.isEmpty() && !seenColsLower.contains(low)) {
            seenColsLower.insert(low);
            collections.append(trimmed);
        }
    };
    for (const QVariant &v : m_library->collectionsForBook(bookId))
        addColName(v.toMap().value(QStringLiteral("name")).toString());
    for (const QJsonValue &v : remoteDoc.value(QStringLiteral("collections")).toArray())
        addColName(v.toString());
    std::sort(collections.begin(), collections.end(),
              [](const QString &a, const QString &b) { return a.compare(b, Qt::CaseInsensitive) < 0; });
    QJsonArray colsJson;
    for (const QString &c : std::as_const(collections))
        colsJson.append(c);

    // 4. Metadata overrides (LWW by updatedAt; excludes machine-local custom cover path).
    const BookOverride localOv = m_library->bookOverride(bookId);
    const QJsonObject remoteOvObj = remoteDoc.value(QStringLiteral("overrides")).toObject();
    const qint64 remoteOvTs = remoteOvObj.value(QStringLiteral("updatedAt")).toVariant().toLongLong();
    QJsonObject outOvObj;
    if (remoteOvTs > localOv.updatedAt) {
        outOvObj = remoteOvObj;
    } else if (!localOv.isEmpty() && (localOv.hasTitle || localOv.hasAuthor || localOv.hasSeries || localOv.hasSeriesIndex)) {
        if (localOv.hasTitle)
            outOvObj.insert(QStringLiteral("title"), localOv.title);
        if (localOv.hasAuthor)
            outOvObj.insert(QStringLiteral("author"), localOv.author);
        if (localOv.hasSeries)
            outOvObj.insert(QStringLiteral("series"), localOv.series);
        if (localOv.hasSeriesIndex)
            outOvObj.insert(QStringLiteral("seriesIndex"), localOv.seriesIndex);
        outOvObj.insert(QStringLiteral("updatedAt"), double(localOv.updatedAt));
    }

    // 5. UUID-keyed marks + deletion tombstones merge.
    QString error;
    const auto localMarks = loadLocalMarksByUuid(db, bookId, fp, error);
    const auto localTombs = LibrarySchema::loadAnnotationTombstones(db, fp, &error);
    if (!error.isEmpty())
        return fail(jsonPath, error);

    QHash<QString, SyncMark> remoteMarks;
    for (const QJsonValue &v : remoteDoc.value(QStringLiteral("marks")).toArray()) {
        const SyncMark rm = syncMarkFromJson(v.toObject());
        if (!rm.uuid.isEmpty())
            remoteMarks.insert(rm.uuid, rm);
    }
    QHash<QString, qint64> allTombs = localTombs;
    const QJsonObject remoteTombsObj = remoteDoc.value(QStringLiteral("tombstones")).toObject();
    for (auto it = remoteTombsObj.constBegin(); it != remoteTombsObj.constEnd(); ++it) {
        const qint64 ts = it.value().toVariant().toLongLong();
        if (!it.key().isEmpty() && ts > 0)
            allTombs.insert(it.key(), qMax(allTombs.value(it.key(), 0), ts));
    }

    QSet<QString> allUuids;
    for (auto it = localMarks.cbegin(); it != localMarks.cend(); ++it)
        allUuids.insert(it.key());
    for (auto it = remoteMarks.cbegin(); it != remoteMarks.cend(); ++it)
        allUuids.insert(it.key());
    for (auto it = allTombs.cbegin(); it != allTombs.cend(); ++it)
        allUuids.insert(it.key());

    QList<SyncMark> outMarks;
    QJsonObject outTombs;
    QStringList sortedUuids(allUuids.cbegin(), allUuids.cend());
    std::sort(sortedUuids.begin(), sortedUuids.end());

    for (const QString &uuid : std::as_const(sortedUuids)) {
        const bool hasL = localMarks.contains(uuid);
        const bool hasR = remoteMarks.contains(uuid);
        SyncMark winner;
        bool hasLive = false;
        if (hasL && hasR) {
            winner = pickRemoteMark(localMarks.value(uuid), remoteMarks.value(uuid)) ? remoteMarks.value(uuid)
                                                                                     : localMarks.value(uuid);
            hasLive = true;
        } else if (hasL) {
            winner = localMarks.value(uuid);
            hasLive = true;
        } else if (hasR) {
            winner = remoteMarks.value(uuid);
            hasLive = true;
        }
        const qint64 tombTs = allTombs.value(uuid, 0);
        if (tombTs > 0 && (!hasLive || tombTs >= winner.updatedAt)) {
            outTombs.insert(uuid, double(tombTs));
        } else if (hasLive) {
            outMarks.append(std::move(winner));
        }
    }

    std::sort(outMarks.begin(), outMarks.end(), [](const SyncMark &a, const SyncMark &b) {
        if (a.chapter != b.chapter)
            return a.chapter < b.chapter;
        if (a.start != b.start)
            return a.start < b.start;
        return a.uuid < b.uuid;
    });
    QJsonArray marksJson;
    for (const SyncMark &m : std::as_const(outMarks))
        marksJson.append(syncMarkToJson(m));

    const QJsonObject readingObj{
        {QStringLiteral("progress"), outProgress},
        {QStringLiteral("position"), outPosition},
        {QStringLiteral("positionUpdatedAt"), double(outPosTs)},
        {QStringLiteral("openedAt"), double(outOpenedAt)},
        {QStringLiteral("finishedAt"), double(outFinAt)},
        {QStringLiteral("finishedUpdatedAt"), double(outFinTs)},
        {QStringLiteral("wantAt"), double(outWantAt)},
        {QStringLiteral("wantUpdatedAt"), double(outWantTs)},
        {QStringLiteral("secondsByDevice"), serializeSecondsByDevice(mergedDevSecs)},
        {QStringLiteral("secondsRead"), double(mergedTotalSecs)},
    };

    QJsonObject doc{
        {QStringLiteral("schema"), kSyncJsonSchemaVersion},
        {QStringLiteral("fingerprint"), fp},
        {QStringLiteral("title"), rec.title},
        {QStringLiteral("author"), rec.author},
        {QStringLiteral("format"), rec.format},
        {QStringLiteral("updatedAt"), double(QDateTime::currentSecsSinceEpoch())},
        {QStringLiteral("reading"), readingObj},
        {QStringLiteral("collections"), colsJson},
        {QStringLiteral("marks"), marksJson},
        {QStringLiteral("tombstones"), outTombs},
    };
    if (!outOvObj.isEmpty())
        doc.insert(QStringLiteral("overrides"), outOvObj);

    QString writeErr;
    if (!atomicWriteBytes(jsonPath, QJsonDocument(doc).toJson(QJsonDocument::Indented), &writeErr))
        return fail(jsonPath, writeErr);

    // 6. Optional Markdown notes mirror under `<syncFolder>/notes/<Title>.md`.
    if (m_mirrorMarkdown && !outMarks.isEmpty()) {
        QList<LibraryReadStore::AnnotationRow> rows;
        rows.reserve(outMarks.size());
        for (const SyncMark &m : std::as_const(outMarks)) {
            LibraryReadStore::AnnotationRow r;
            r.uuid = m.uuid;
            r.bookId = rec.id;
            r.bookTitle = rec.title;
            r.bookAuthor = rec.author;
            r.bookFormat = rec.format;
            r.kind = m.kind;
            r.chapter = m.chapter;
            r.start = m.start;
            r.end = m.end;
            r.quote = m.text;
            r.note = m.note;
            r.color = m.color;
            r.label = m.label;
            r.prefix = m.prefix;
            r.suffix = m.suffix;
            r.createdAt = m.createdAt;
            r.updatedAt = m.updatedAt;
            rows.append(std::move(r));
        }
        const QString md = LibraryReadStore::formatAnnotationsMarkdown(rec.title, rec.author, rows, true);
        const QString mdPath = QDir(syncFolder).filePath(QStringLiteral("notes/%1.md").arg(safeNoteFileName(rec.title)));
        if (atomicWriteBytes(mdPath, md.toUtf8())) {
            if (wroteMarkdown)
                *wroteMarkdown = true;
        }
    }

    // 7. Opt-in KOReader `.sdr` sidecar export (NEVER touches watched folders unless koreaderEnabled == true).
    if (m_koreaderEnabled) {
        if (exportKoreaderForBook(bookId) && wroteKoreader)
            *wroteKoreader = true;
    }
    return true;
}

bool SyncBridge::importJsonForBook(int bookId, const QString &fingerprint, const QString &jsonPath,
                                   ImportCounts &counts) {
    if (!m_library || m_library->isReadOnly() || bookId <= 0)
        return fail(jsonPath, tr("Library is not writable."));
    QJsonObject doc;
    if (!readSyncDocument(jsonPath, fingerprint, doc, false))
        return false;

    const BookRecord rec = m_library->record(bookId);
    if (rec.id <= 0)
        return fail(jsonPath, tr("Library is not available."));

    const QJsonObject reading = doc.value(QStringLiteral("reading")).toObject();

    // 1. Reading state LWW merge.
    const qint64 localPosTs = m_library->positionUpdatedAt(bookId);
    const qint64 remotePosTs = reading.value(QStringLiteral("positionUpdatedAt")).toVariant().toLongLong();
    const double remoteProgress = std::clamp(reading.value(QStringLiteral("progress")).toDouble(0.0), 0.0, 1.0);
    const QString remotePosition = reading.value(QStringLiteral("position")).toString();

    double nextProgress = rec.progress;
    QString nextPosition = rec.position;
    qint64 nextPosTs = localPosTs;
    const bool takeRemotePos =
        (remotePosTs > localPosTs) ||
        (remotePosTs == localPosTs &&
         (remoteProgress > rec.progress ||
          (remoteProgress == rec.progress && rec.position.isEmpty() && !remotePosition.isEmpty())));
    if (takeRemotePos && (remoteProgress > 0.0 || !remotePosition.isEmpty() || remotePosTs > localPosTs)) {
        nextProgress = remoteProgress;
        nextPosition = remotePosition;
        nextPosTs = qMax(localPosTs, remotePosTs);
    }

    const qint64 nextOpenedAt = qMax(rec.openedAt, reading.value(QStringLiteral("openedAt")).toVariant().toLongLong());

    const qint64 localFinTs = m_library->finishedUpdatedAt(bookId);
    const qint64 remoteFinTs = reading.value(QStringLiteral("finishedUpdatedAt")).toVariant().toLongLong();
    const qint64 remoteFinAt = reading.value(QStringLiteral("finishedAt")).toVariant().toLongLong();
    qint64 nextFinAt = rec.finishedAt;
    qint64 nextFinTs = localFinTs;
    if (remoteFinTs > localFinTs) {
        nextFinAt = remoteFinAt;
        nextFinTs = remoteFinTs;
    } else if (remoteFinTs == localFinTs) {
        nextFinAt = qMax(rec.finishedAt, remoteFinAt);
    }

    const qint64 localWantTs = m_library->wantUpdatedAt(bookId);
    const qint64 remoteWantTs = reading.value(QStringLiteral("wantUpdatedAt")).toVariant().toLongLong();
    const qint64 remoteWantAt = reading.value(QStringLiteral("wantAt")).toVariant().toLongLong();
    qint64 nextWantAt = rec.wantAt;
    qint64 nextWantTs = localWantTs;
    if (remoteWantTs > localWantTs) {
        nextWantAt = remoteWantAt;
        nextWantTs = remoteWantTs;
    } else if (remoteWantTs == localWantTs) {
        nextWantAt = qMax(rec.wantAt, remoteWantAt);
    }

    // 2. Per-device G-Counter secondsRead merge (zero double counting).
    const QHash<QString, qint64> localDevSecs =
        computeLocalDeviceSeconds(m_library, bookId, rec.secondsRead, m_deviceId);
    QHash<QString, qint64> remoteDevSecs;
    const QJsonObject remoteSecObj = reading.value(QStringLiteral("secondsByDevice")).toObject();
    for (auto it = remoteSecObj.constBegin(); it != remoteSecObj.constEnd(); ++it) {
        const qint64 v = qMax<qint64>(0, it.value().toVariant().toLongLong());
        if (!it.key().isEmpty() && v > 0)
            remoteDevSecs.insert(it.key(), v);
    }
    qint64 mergedTotalSecs = rec.secondsRead;
    const QHash<QString, qint64> mergedDevSecs = mergeDeviceSeconds(localDevSecs, remoteDevSecs, &mergedTotalSecs);
    mergedTotalSecs = qMax(mergedTotalSecs, rec.secondsRead);

    // Commit the device breakdown with its total, or a retry can count it twice.
    QString deviceSeconds;
    if (!mergedDevSecs.isEmpty())
        deviceSeconds = QString::fromUtf8(QJsonDocument(serializeSecondsByDevice(mergedDevSecs)).toJson(QJsonDocument::Compact));
    const bool readingChanged = nextProgress != rec.progress || nextPosition != rec.position ||
                                nextOpenedAt != rec.openedAt || nextFinAt != rec.finishedAt ||
                                nextWantAt != rec.wantAt || mergedTotalSecs != rec.secondsRead ||
                                nextPosTs != localPosTs || nextFinTs != localFinTs || nextWantTs != localWantTs ||
                                (!deviceSeconds.isEmpty() &&
                                 deviceSeconds != m_library->bookSetting(bookId, QStringLiteral("sync_device_seconds")));
    if (readingChanged &&
        !m_library->applySyncedState(bookId, nextProgress, nextPosition, nextOpenedAt, nextFinAt, nextWantAt,
                                     mergedTotalSecs, nextPosTs, nextFinTs, nextWantTs, deviceSeconds))
        return fail(jsonPath, m_library->errorString());

    // 3. Collections set-union.
    for (const QJsonValue &v : doc.value(QStringLiteral("collections")).toArray()) {
        const QString colName = v.toString().trimmed();
        if (colName.isEmpty())
            continue;
        const int colId = m_library->createCollection(colName);
        if (colId <= 0 || !m_library->addToCollection(bookId, colId))
            return fail(jsonPath, m_library->errorString());
    }

    // 4. Metadata overrides LWW by updatedAt.
    if (doc.contains(QStringLiteral("overrides")) && doc.value(QStringLiteral("overrides")).isObject()) {
        const QJsonObject ovObj = doc.value(QStringLiteral("overrides")).toObject();
        const qint64 remoteOvTs = ovObj.value(QStringLiteral("updatedAt")).toVariant().toLongLong();
        const BookOverride localOv = m_library->bookOverride(bookId);
        if (remoteOvTs > localOv.updatedAt) {
            BookOverride remoteOv;
            remoteOv.bookId = bookId;
            remoteOv.updatedAt = remoteOvTs;
            if (ovObj.contains(QStringLiteral("title")) && !ovObj.value(QStringLiteral("title")).isNull()) {
                const QString t = ovObj.value(QStringLiteral("title")).toString().trimmed();
                if (!t.isEmpty()) {
                    remoteOv.hasTitle = true;
                    remoteOv.title = t;
                }
            }
            if (ovObj.contains(QStringLiteral("author")) && !ovObj.value(QStringLiteral("author")).isNull()) {
                remoteOv.hasAuthor = true;
                remoteOv.author = ovObj.value(QStringLiteral("author")).toString().trimmed();
            }
            if (ovObj.contains(QStringLiteral("series")) && !ovObj.value(QStringLiteral("series")).isNull()) {
                remoteOv.hasSeries = true;
                remoteOv.series = ovObj.value(QStringLiteral("series")).toString().trimmed();
            }
            if (ovObj.contains(QStringLiteral("seriesIndex")) && !ovObj.value(QStringLiteral("seriesIndex")).isNull()) {
                const double idx = ovObj.value(QStringLiteral("seriesIndex")).toDouble(0.0);
                if (std::isfinite(idx) && idx >= 0.0) {
                    remoteOv.hasSeriesIndex = true;
                    remoteOv.seriesIndex = idx;
                }
            }
            if (!remoteOv.isEmpty() && !m_library->applySyncedMetadataOverride(bookId, remoteOv))
                return fail(jsonPath, m_library->errorString());
        }
    }

    // 5. UUID-keyed marks + deletion tombstones merge into local SQLite.
    QSqlDatabase db = m_library->database();
    LibrarySavepoint sp(db, "sync_import_marks");
    if (!sp.isActive())
        return fail(jsonPath, db.lastError().text());
    QString error;
    const auto localMarks = loadLocalMarksByUuid(db, bookId, fingerprint, error);
    const auto localTombs = LibrarySchema::loadAnnotationTombstones(db, fingerprint, &error);
    if (!error.isEmpty())
        return fail(jsonPath, error);

    QHash<QString, SyncMark> remoteMarks;
    for (const QJsonValue &v : doc.value(QStringLiteral("marks")).toArray()) {
        const SyncMark rm = syncMarkFromJson(v.toObject());
        if (!rm.uuid.isEmpty())
            remoteMarks.insert(rm.uuid, rm);
    }
    QHash<QString, qint64> allTombs = localTombs;
    const QJsonObject remoteTombsObj = doc.value(QStringLiteral("tombstones")).toObject();
    for (auto it = remoteTombsObj.constBegin(); it != remoteTombsObj.constEnd(); ++it) {
        const qint64 ts = it.value().toVariant().toLongLong();
        if (!it.key().isEmpty() && ts > 0)
            allTombs.insert(it.key(), qMax(allTombs.value(it.key(), 0), ts));
    }

    // Publish only committed changes. Any failed statement rolls back both
    // the deletions and their replacements, and leaves the source file intact.
    int deleted = 0, added = 0, updated = 0;
    for (auto it = allTombs.cbegin(); it != allTombs.cend(); ++it) {
        const QString &uuid = it.key();
        const qint64 tombTs = it.value();
        if (tombTs < qMax(localMarks.value(uuid).updatedAt, remoteMarks.value(uuid).updatedAt))
            continue;
        if (tombTs > localTombs.value(uuid) &&
            !LibrarySchema::recordAnnotationTombstone(db, fingerprint, uuid, tombTs, &error))
            return fail(jsonPath, error);
        if (localMarks.contains(uuid)) {
            QSqlQuery del(db);
            del.prepare(QStringLiteral("DELETE FROM annotations WHERE book_id = ? AND uuid = ?"));
            del.addBindValue(bookId);
            del.addBindValue(uuid);
            if (!del.exec() || del.numRowsAffected() != 1)
                return fail(jsonPath, del.lastError().text());
            ++deleted;
        }
    }

    for (const SyncMark &rm : std::as_const(remoteMarks)) {
        const qint64 tombTs = allTombs.value(rm.uuid);
        if (tombTs > 0 && tombTs >= rm.updatedAt)
            continue;
        if (!localMarks.contains(rm.uuid)) {
            if (!insertSyncMark(m_library, bookId, rm, error))
                return fail(jsonPath, error);
            ++added;
        } else if (pickRemoteMark(localMarks.value(rm.uuid), rm)) {
            QSqlQuery upd(db);
            upd.prepare(QStringLiteral(
                "UPDATE annotations SET kind = ?, chapter = ?, start = ?, finish = ?, text = ?, note = ?, "
                "color = ?, label = ?, prefix = ?, suffix = ?, updated_at = ? WHERE book_id = ? AND uuid = ?"));
            upd.addBindValue(nonNullText(rm.kind));
            upd.addBindValue(rm.chapter);
            upd.addBindValue(rm.start);
            upd.addBindValue(rm.end);
            upd.addBindValue(nonNullText(rm.text));
            upd.addBindValue(nonNullText(rm.note));
            upd.addBindValue(nonNullText(rm.color));
            upd.addBindValue(nonNullText(rm.label));
            upd.addBindValue(nonNullText(rm.prefix));
            upd.addBindValue(nonNullText(rm.suffix));
            upd.addBindValue(rm.updatedAt);
            upd.addBindValue(bookId);
            upd.addBindValue(nonNullText(rm.uuid));
            if (!upd.exec() || upd.numRowsAffected() != 1)
                return fail(jsonPath, upd.lastError().text());
            ++updated;
        }
        if (localTombs.contains(rm.uuid) &&
            !LibrarySchema::removeAnnotationTombstone(db, fingerprint, rm.uuid, &error))
            return fail(jsonPath, error);
    }
    if (!sp.commit())
        return fail(jsonPath, db.lastError().text());
    counts.marksDeleted += deleted;
    counts.marksAdded += added;
    counts.marksUpdated += updated;
    if (deleted || added || updated)
        m_library->notifyAnnotationsImported(bookId);

    ++counts.imported;
    return true;
}

bool SyncBridge::importKoreaderForBook(int bookId, const QString &fingerprint, ImportCounts &counts) {
    if (!m_koreaderEnabled || !m_library || m_library->isReadOnly() || bookId <= 0)
        return false;
    const BookRecord rec = m_library->record(bookId);
    if (rec.id <= 0 || !rec.visible() || rec.path.isEmpty())
        return false;

    const QString sdrPath = koreaderMetadataPathFor(rec.path);
    const QFileInfo sdrInfo(sdrPath);
    if (!sdrInfo.exists() && !sdrInfo.isSymLink())
        return true;
    QVariantMap table;
    if (!readKoreaderTable(sdrPath, table))
        return false;

    const qint64 sdrMtime = sdrInfo.lastModified().toSecsSinceEpoch();
    const bool isPdf = rec.format.compare(QLatin1String("pdf"), Qt::CaseInsensitive) == 0;

    // 1. Progress, PDF last_page, and completion status.
    double nextProgress = rec.progress;
    QString nextPosition = rec.position;
    qint64 nextOpenedAt = rec.openedAt;
    qint64 nextFinAt = rec.finishedAt;
    qint64 nextPosTs = m_library->positionUpdatedAt(bookId);
    bool stateChanged = false;

    const QVariant pctVar = table.value(QStringLiteral("percent_finished"));
    const QVariant lastPageVar = table.value(QStringLiteral("last_page"));
    const bool hasKrProgress = pctVar.isValid() || (isPdf && lastPageVar.isValid());
    if (hasKrProgress) {
        double krProg = rec.progress;
        if (pctVar.isValid()) {
            const double raw = pctVar.toDouble();
            if (std::isfinite(raw))
                krProg = std::clamp(raw, 0.0, 1.0);
        }
        int krPage = 0;
        if (isPdf && lastPageVar.isValid())
            krPage = lastPageVar.toInt();

        const bool krIsNewer = (sdrMtime > nextPosTs) || (rec.progress <= 0.0 && (krProg > 0.0 || krPage > 0));
        if (krIsNewer) {
            if (pctVar.isValid())
                nextProgress = krProg;
            else if (isPdf && krPage > 0 && rec.pages > 0)
                nextProgress = std::clamp(double(krPage) / double(rec.pages), 0.0, 1.0);
            if (isPdf && krPage >= 1) {
                const int zeroPage = (rec.pages > 0) ? qBound(0, krPage - 1, rec.pages - 1) : (krPage - 1);
                QJsonObject posObj = rec.position.isEmpty()
                                         ? QJsonObject{}
                                         : QJsonDocument::fromJson(rec.position.toUtf8()).object();
                posObj.insert(QStringLiteral("chapter"), zeroPage);
                if (!posObj.contains(QStringLiteral("offset")))
                    posObj.insert(QStringLiteral("offset"), 0);
                nextPosition = QString::fromUtf8(QJsonDocument(posObj).toJson(QJsonDocument::Compact));
            }
            nextOpenedAt = qMax(nextOpenedAt, sdrMtime);
            nextPosTs = qMax(nextPosTs, sdrMtime);
            stateChanged = true;
        }
    }

    QString statusStr = table.value(QStringLiteral("status")).toString().trimmed().toLower();
    if (statusStr.isEmpty() && table.value(QStringLiteral("summary")).typeId() == QMetaType::QVariantMap) {
        statusStr = table.value(QStringLiteral("summary")).toMap().value(QStringLiteral("status")).toString().trimmed().toLower();
    }
    if (statusStr == QLatin1String("complete") && nextFinAt == 0) {
        nextFinAt = sdrMtime > 0 ? sdrMtime : QDateTime::currentSecsSinceEpoch();
        stateChanged = true;
    }

    if (stateChanged &&
        !m_library->applySyncedState(bookId, nextProgress, nextPosition, nextOpenedAt, nextFinAt, rec.wantAt,
                                     rec.secondsRead, nextPosTs, nextFinAt > rec.finishedAt ? nextFinAt : 0, 0))
        return fail(sdrPath, m_library->errorString());

    // 2. Import KOReader highlights (modern `annotations` array + legacy `highlight` page table),
    //    anchored via Marks::locateQuote() against the book's actual chapter/page text.
    struct KrHighlight {
        QString text;
        QString note;
        QString color;
        QString chapterTitle;
        QString pos0;
        int pageHint = -1;  // 0-based
        qint64 createdAt = 0;
    };
    QList<KrHighlight> krHighlights;

    auto collectEntry = [&](const QVariantMap &entry, int fallbackPageZeroBased) {
        const QString txt = entry.value(QStringLiteral("text")).toString().trimmed();
        if (txt.isEmpty())
            return;
        KrHighlight h;
        h.text = txt;
        h.note = entry.value(QStringLiteral("note")).toString().trimmed();
        h.color = mapKoreaderColor(entry.value(QStringLiteral("color")).toString());
        h.chapterTitle = entry.value(QStringLiteral("chapter")).toString().trimmed();
        h.pos0 = entry.value(QStringLiteral("pos0")).toString();
        if (h.pos0.isEmpty() && entry.value(QStringLiteral("page")).typeId() == QMetaType::QString)
            h.pos0 = entry.value(QStringLiteral("page")).toString();
        if (entry.value(QStringLiteral("pageno")).isValid())
            h.pageHint = qMax(0, entry.value(QStringLiteral("pageno")).toInt() - 1);
        else if (entry.value(QStringLiteral("page")).typeId() == QMetaType::Int ||
                 entry.value(QStringLiteral("page")).typeId() == QMetaType::LongLong ||
                 entry.value(QStringLiteral("page")).typeId() == QMetaType::Double)
            h.pageHint = qMax(0, entry.value(QStringLiteral("page")).toInt() - 1);
        else
            h.pageHint = fallbackPageZeroBased;
        h.createdAt = parseKoreaderDateTime(entry.value(QStringLiteral("datetime")).toString(), sdrMtime);
        krHighlights.append(std::move(h));
    };

    if (table.value(QStringLiteral("annotations")).typeId() == QMetaType::QVariantMap) {
        const QVariantMap annMap = table.value(QStringLiteral("annotations")).toMap();
        for (auto it = annMap.cbegin(); it != annMap.cend(); ++it) {
            if (it.value().typeId() == QMetaType::QVariantMap)
                collectEntry(it.value().toMap(), -1);
        }
    }
    if (table.value(QStringLiteral("highlight")).typeId() == QMetaType::QVariantMap) {
        const QVariantMap hlPages = table.value(QStringLiteral("highlight")).toMap();
        for (auto pIt = hlPages.cbegin(); pIt != hlPages.cend(); ++pIt) {
            bool okPage = false;
            const int pageNum = pIt.key().toInt(&okPage);
            const int pageZero = (okPage && pageNum > 0) ? (pageNum - 1) : -1;
            if (pIt.value().typeId() == QMetaType::QVariantMap) {
                const QVariantMap pageEntries = pIt.value().toMap();
                for (auto eIt = pageEntries.cbegin(); eIt != pageEntries.cend(); ++eIt) {
                    if (eIt.value().typeId() == QMetaType::QVariantMap)
                        collectEntry(eIt.value().toMap(), pageZero);
                }
            }
        }
    }

    if (!krHighlights.isEmpty()) {
        QSqlDatabase db = m_library->database();
        QString error;
        const auto existingByUuid = loadLocalMarksByUuid(db, bookId, fingerprint, error);
        const auto tombstones = LibrarySchema::loadAnnotationTombstones(db, fingerprint, &error);
        if (!error.isEmpty())
            return fail(sdrPath, error);
        QSet<QString> existingQuotes;
        for (auto it = existingByUuid.cbegin(); it != existingByUuid.cend(); ++it)
            existingQuotes.insert(it.value().text.simplified());

        std::unique_ptr<PdfBook> pdf;
        std::unique_ptr<EpubBook> epub;
        bool bookOpened = false;
        QHash<int, QString> chapterCache;
        auto loadChapter = [&](int ch) -> QString {
            if (ch < 0)
                return {};
            auto cached = chapterCache.constFind(ch);
            if (cached != chapterCache.cend())
                return *cached;
            if (!bookOpened) {
                bookOpened = true;
                if (isPdf) {
                    pdf = std::make_unique<PdfBook>(rec.path);
                    if (!pdf->open())
                        pdf.reset();
                } else {
                    epub = std::make_unique<EpubBook>(rec.path);
                    if (!epub->open() || epub->isDrmProtected())
                        epub.reset();
                }
            }
            QString txt;
            if (pdf && ch < pdf->pageCount())
                txt = pdf->pageText(ch);
            else if (epub && ch < int(epub->spine().size()))
                txt = epub->chapterText(ch);
            chapterCache.insert(ch, txt);
            return txt;
        };

        LibrarySavepoint sp(db, "sync_koreader_marks");
        if (!sp.isActive())
            return fail(sdrPath, db.lastError().text());
        int added = 0;
        {
            static const QRegularExpression docFragRe(QStringLiteral(R"(DocFragment\[(\d+)\])"));
            for (const KrHighlight &h : std::as_const(krHighlights)) {
                const QString simplifiedQuote = h.text.simplified();
                if (simplifiedQuote.isEmpty() || existingQuotes.contains(simplifiedQuote))
                    continue;
                const QString scope = fingerprint.isEmpty() ? QStringLiteral("book:%1").arg(bookId) : fingerprint;
                const QString uuid = LibrarySchema::deterministicAnnotationUuid(
                    scope, QStringLiteral("koreader"), qMax(0, h.pageHint), 0, simplifiedQuote.size(), simplifiedQuote,
                    h.createdAt, 0);
                const qint64 tombTs = tombstones.value(uuid, 0);
                if (existingByUuid.contains(uuid) || (tombTs > 0 && tombTs >= h.createdAt))
                    continue;

                // Ensure the book is opened so we know page/chapter counts and TOC.
                loadChapter(0);

                QList<int> order;
                auto pushCand = [&](int ch) {
                    if (ch >= 0 && !order.contains(ch))
                        order.append(ch);
                };
                if (isPdf && pdf) {
                    if (h.pageHint >= 0 && h.pageHint < pdf->pageCount())
                        pushCand(h.pageHint);
                    const int total = qMin(pdf->pageCount(), 500);
                    for (int p = 0; p < total; ++p)
                        pushCand(p);
                } else if (epub) {
                    const int spineCount = qMin(int(epub->spine().size()), 500);
                    if (const auto m = docFragRe.match(h.pos0); m.hasMatch()) {
                        const int frag = m.captured(1).toInt() - 1;
                        if (frag >= 0 && frag < spineCount)
                            pushCand(frag);
                    }
                    if (!h.chapterTitle.isEmpty()) {
                        for (const EpubTocEntry &toc : epub->toc()) {
                            if (toc.spine >= 0 && toc.spine < spineCount &&
                                toc.title.compare(h.chapterTitle, Qt::CaseInsensitive) == 0) {
                                pushCand(toc.spine);
                            }
                        }
                    }
                    for (int ch = 0; ch < spineCount; ++ch)
                        pushCand(ch);
                }

                int matchedCh = -1;
                QPair<qint64, qint64> span{-1, -1};
                QString prefix, suffix;
                for (int ch : std::as_const(order)) {
                    const QString body = loadChapter(ch);
                    if (body.isEmpty())
                        continue;
                    const auto loc = Marks::locateQuote(body, h.text, {}, {}, -1);
                    if (loc.first >= 0 && loc.second > loc.first) {
                        matchedCh = ch;
                        span = loc;
                        const qsizetype preStart = qMax<qsizetype>(0, qsizetype(loc.first) - 80);
                        prefix = body.mid(preStart, qsizetype(loc.first) - preStart).simplified().right(80);
                        suffix = body.mid(qsizetype(loc.second), 80).simplified().left(80);
                        break;
                    }
                }
                if (matchedCh < 0) {
                    matchedCh = qMax(0, h.pageHint);
                    span = {0, qint64(simplifiedQuote.size())};
                }

                QString label = h.chapterTitle;
                if (label.isEmpty()) {
                    if (isPdf)
                        label = QStringLiteral("p. %1").arg(matchedCh + 1);
                    else if (epub)
                        label = LibraryReadStore::epubChapterTitle(*epub, matchedCh);
                }

                const qint64 ts = h.createdAt > 0 ? h.createdAt : QDateTime::currentSecsSinceEpoch();
                const SyncMark mark{uuid, QStringLiteral("highlight"), matchedCh, span.first, span.second,
                                    simplifiedQuote, h.note, h.color, label, prefix, suffix, ts, ts};
                if (!insertSyncMark(m_library, bookId, mark, error))
                    return fail(sdrPath, error);
                existingQuotes.insert(simplifiedQuote);
                ++added;
            }
        }
        if (!sp.commit())
            return fail(sdrPath, db.lastError().text());
        if (added) {
            counts.marksAdded += added;
            m_library->notifyAnnotationsImported(bookId);
            stateChanged = true;
        }
    }

    if (stateChanged)
        ++counts.koreaderImported;
    return true;
}

bool SyncBridge::exportKoreaderForBook(int bookId) {
    if (!m_koreaderEnabled || !m_library || bookId <= 0)
        return false;
    const BookRecord rec = m_library->record(bookId);
    if (rec.id <= 0 || !rec.visible() || rec.path.isEmpty() || !QFileInfo::exists(rec.path))
        return false;

    const QString sdrPath = koreaderMetadataPathFor(rec.path);
    if (sdrPath.isEmpty())
        return false;

    QVariantMap table;
    const QFileInfo info(sdrPath);
    if ((info.exists() || info.isSymLink()) && !readKoreaderTable(sdrPath, table))
        return false;

    table.insert(QStringLiteral("percent_finished"), std::clamp(rec.progress, 0.0, 1.0));
    if (rec.format.compare(QLatin1String("pdf"), Qt::CaseInsensitive) == 0) {
        if (rec.pages > 0)
            table.insert(QStringLiteral("doc_pages"), rec.pages);
        int pageOneBased = 0;
        if (!rec.position.isEmpty()) {
            const QJsonObject posObj = QJsonDocument::fromJson(rec.position.toUtf8()).object();
            if (posObj.contains(QStringLiteral("chapter")))
                pageOneBased = posObj.value(QStringLiteral("chapter")).toInt() + 1;
        }
        if (pageOneBased <= 0 && rec.pages > 0 && rec.progress > 0.0)
            pageOneBased = qBound(1, qRound(rec.progress * rec.pages), rec.pages);
        if (pageOneBased > 0)
            table.insert(QStringLiteral("last_page"), pageOneBased);
    }
    if (rec.finishedAt > 0) {
        QVariantMap summary = table.value(QStringLiteral("summary")).toMap();
        summary.insert(QStringLiteral("status"), QStringLiteral("complete"));
        summary.insert(QStringLiteral("modified"),
                       QDateTime::fromSecsSinceEpoch(rec.finishedAt).date().toString(Qt::ISODate));
        table.insert(QStringLiteral("summary"), summary);
    }

    const QString serialized = serializeLuaTableLiteral(table);
    QString error;
    if (!atomicWriteBytes(sdrPath, serialized.toUtf8(), &error))
        return fail(sdrPath, error);
    return true;
}

QVariantMap SyncBridge::exportAll(const QString &folderOverride) {
    Q_ASSERT(QThread::currentThread() == thread());
    m_lastError.clear();
    m_lastSummary.clear();
    const QString target = resolveFolder(folderOverride);
    if (target.isEmpty()) {
        m_lastError = tr("No sync folder configured.");
        emit changed();
        return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), m_lastError}};
    }
    if (!m_library) {
        m_lastError = tr("Library is not available.");
        emit changed();
        return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), m_lastError}};
    }
    if (!QDir().mkpath(QDir(target).filePath(QStringLiteral("books")))) {
        m_lastError = tr("Couldn't create %1.").arg(target);
        emit changed();
        return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), m_lastError}};
    }

    const bool prevSyncing = m_syncing;
    m_syncing = true;
    auto restoreSyncing = qScopeGuard([&] { m_syncing = prevSyncing; });
    int exported = 0;
    int mdCount = 0;
    int krCount = 0;
    int skipped = 0;
    for (const BookRecord &rec : m_library->visibleRecords()) {
        bool wroteMd = false;
        bool wroteKr = false;
        if (exportBookToFolder(rec.id, target, &wroteMd, &wroteKr)) {
            ++exported;
            if (wroteMd)
                ++mdCount;
            if (wroteKr)
                ++krCount;
        } else {
            ++skipped;
        }
    }
    restoreSyncing.dismiss();
    m_syncing = prevSyncing;

    const bool ok = m_lastError.isEmpty();
    m_lastSummary = ok ? tr("Exported %1 book(s)").arg(exported) : m_lastError;
    emit changed();
    return {
        {QStringLiteral("ok"), ok},
        {QStringLiteral("folder"), target},
        {QStringLiteral("exported"), exported},
        {QStringLiteral("markdownWritten"), mdCount},
        {QStringLiteral("koreaderWritten"), krCount},
        {QStringLiteral("skipped"), skipped},
        {QStringLiteral("summary"), m_lastSummary},
        {QStringLiteral("error"), m_lastError},
    };
}

QVariantMap SyncBridge::importAll(const QString &folderOverride) {
    Q_ASSERT(QThread::currentThread() == thread());
    m_lastError.clear();
    m_lastSummary.clear();
    const QString target = resolveFolder(folderOverride);
    if (!m_library || m_library->isReadOnly()) {
        m_lastError = tr("Library is not writable.");
        emit changed();
        return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), m_lastError}};
    }
    if (target.isEmpty() && !m_koreaderEnabled) {
        m_lastError = tr("No sync folder configured.");
        emit changed();
        return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), m_lastError}};
    }

    const bool prevSyncing = m_syncing;
    m_syncing = true;
    auto restoreSyncing = qScopeGuard([&] { m_syncing = prevSyncing; });
    ImportCounts counts;

    if (!target.isEmpty()) {
        const QDir booksDir(QDir(target).filePath(QStringLiteral("books")));
        const QFileInfo dirInfo(booksDir.absolutePath());
        if ((dirInfo.exists() || dirInfo.isSymLink()) && (!dirInfo.isDir() || !dirInfo.isReadable())) {
            fail(booksDir.absolutePath(), QStringLiteral("Cannot read sync directory"));
        } else if (booksDir.exists()) {
            const QFileInfoList files = booksDir.entryInfoList({QStringLiteral("*.json")},
                                                               QDir::AllEntries | QDir::System, QDir::Name);
            for (const QFileInfo &fi : files) {
                const QString fp = fi.completeBaseName();
                if (!isSafeFingerprint(fp))
                    continue;
                const QList<int> bookIds = m_library->bookIdsForFingerprint(fp);
                if (bookIds.isEmpty()) {
                    ++counts.unmatched;
                    continue;
                }
                for (int bookId : bookIds)
                    importJsonForBook(bookId, fp, fi.absoluteFilePath(), counts);
            }
        }
    }

    // Opt-in KOReader sidecar import (only touches watched folders when explicitly enabled).
    if (m_koreaderEnabled) {
        for (const BookRecord &rec : m_library->visibleRecords())
            importKoreaderForBook(rec.id, m_library->fingerprintFor(rec.id), counts);
    }

    restoreSyncing.dismiss();
    m_syncing = prevSyncing;

    const bool ok = m_lastError.isEmpty();
    m_lastSummary = ok ? tr("Imported %1 book(s), %2 mark(s) added, %3 updated, %4 deleted")
                             .arg(counts.imported)
                             .arg(counts.marksAdded)
                             .arg(counts.marksUpdated)
                             .arg(counts.marksDeleted)
                       : m_lastError;
    emit changed();
    return {
        {QStringLiteral("ok"), ok},
        {QStringLiteral("folder"), target},
        {QStringLiteral("imported"), counts.imported},
        {QStringLiteral("marksAdded"), counts.marksAdded},
        {QStringLiteral("marksUpdated"), counts.marksUpdated},
        {QStringLiteral("marksDeleted"), counts.marksDeleted},
        {QStringLiteral("koreaderImported"), counts.koreaderImported},
        {QStringLiteral("unmatched"), counts.unmatched},
        {QStringLiteral("summary"), m_lastSummary},
        {QStringLiteral("error"), m_lastError},
    };
}

bool SyncBridge::syncBook(int bookId) {
    Q_ASSERT(QThread::currentThread() == thread());
    m_lastError.clear();
    m_lastSummary.clear();
    auto notify = qScopeGuard([this] {
        if (!m_lastError.isEmpty())
            m_lastSummary = m_lastError;
        emit changed();
    });
    if (!m_library || bookId <= 0 || m_folder.isEmpty())
        return false;
    const BookRecord rec = m_library->record(bookId);
    if (rec.id <= 0 || !rec.visible())
        return false;

    QString fp = m_library->fingerprintFor(bookId);
    if (fp.isEmpty() && !rec.path.isEmpty() && QFileInfo::exists(rec.path))
        fp = Scanner::fingerprintFor(rec.path);
    if (!isSafeFingerprint(fp))
        return false;

    const bool prevSyncing = m_syncing;
    m_syncing = true;
    auto restoreSyncing = qScopeGuard([&] { m_syncing = prevSyncing; });
    ImportCounts counts;
    if (!m_library->isReadOnly()) {
        const QString jsonPath = QDir(m_folder).filePath(QStringLiteral("books/%1.json").arg(fp));
        const QFileInfo info(jsonPath);
        if ((info.exists() || info.isSymLink()) && !importJsonForBook(bookId, fp, jsonPath, counts))
            return false;
        if (m_koreaderEnabled && !importKoreaderForBook(bookId, fp, counts))
            return false;
    }
    if (!exportBookToFolder(bookId, m_folder) || !m_lastError.isEmpty())
        return false;
    m_lastSummary = tr("Synced %1").arg(rec.title);
    return true;
}
