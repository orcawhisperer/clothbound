#pragma once

#include <QObject>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QVariantMap>

class Library;
class QJsonObject;

// Portable folder-based sync engine (Syncthing / Nextcloud / Dropbox / Git)
// plus opt-in KOReader `.sdr` sidecar bridge. Strictly clothbound_headless-safe
// (zero QtQuick/Qml/WebEngine/Multimedia dependencies).
//
// Books are keyed by content fingerprint (`<syncFolder>/books/<fingerprint>.json`)
// with LWW + set-union CRDT merging (per-device reading seconds, progress/position,
// opened/finished/want timestamps, collections, v7 metadata overrides, and
// UUID-keyed marks with deletion tombstones). Never touches watched book folders
// unless `koreaderEnabled` is explicitly turned on.
class SyncBridge : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString folder READ folder WRITE setFolder NOTIFY changed)
    Q_PROPERTY(bool autoSync READ autoSync WRITE setAutoSync NOTIFY changed)
    Q_PROPERTY(bool mirrorMarkdown READ mirrorMarkdown WRITE setMirrorMarkdown NOTIFY changed)
    Q_PROPERTY(bool koreaderEnabled READ koreaderEnabled WRITE setKoreaderEnabled NOTIFY changed)
    Q_PROPERTY(QString lastSummary READ lastSummary NOTIFY changed)
    Q_PROPERTY(QString lastError READ lastError NOTIFY changed)

public:
    explicit SyncBridge(Library *library, QObject *parent = nullptr);
    ~SyncBridge() override;

    QString folder() const { return m_folder; }
    void setFolder(const QString &folder);
    bool autoSync() const { return m_autoSync; }
    void setAutoSync(bool enabled);
    bool mirrorMarkdown() const { return m_mirrorMarkdown; }
    void setMirrorMarkdown(bool enabled);
    bool koreaderEnabled() const { return m_koreaderEnabled; }
    void setKoreaderEnabled(bool enabled);
    QString lastSummary() const { return m_lastSummary; }
    QString lastError() const { return m_lastError; }

    // Stable per-installation device identifier (persisted under sync/deviceId),
    // overrideable in memory for multi-device unit tests.
    QString deviceId() const { return m_deviceId; }
    void setDeviceId(const QString &id);

    Q_INVOKABLE QVariantMap exportAll(const QString &folderOverride = {});
    Q_INVOKABLE QVariantMap importAll(const QString &folderOverride = {});
    Q_INVOKABLE bool syncBook(int bookId);
    Q_INVOKABLE QVariantMap status() const;

    // Pure-C++, zero-eval Lua table literal parser/writer for KOReader .sdr sidecars.
    static bool parseLuaTableLiteral(const QString &luaText, QVariantMap *out, QString *errorOut = nullptr);
    static QString serializeLuaTableLiteral(const QVariantMap &table);
    static QString koreaderMetadataPathFor(const QString &bookPath);

signals:
    void changed();

private:
    struct ImportCounts {
        int imported = 0;
        int marksAdded = 0;
        int marksUpdated = 0;
        int marksDeleted = 0;
        int koreaderImported = 0;
        int unmatched = 0;
    };

    QString resolveFolder(const QString &folderOverride) const;
    bool fail(const QString &path, const QString &reason);
    bool readBackup(const QString &path, QByteArray &bytes);
    bool readKoreaderTable(const QString &path, QVariantMap &table);
    bool readSyncDocument(const QString &path, const QString &fingerprint, QJsonObject &doc, bool allowMissing);
    bool exportBookToFolder(int bookId, const QString &syncFolder, bool *wroteMarkdown = nullptr,
                            bool *wroteKoreader = nullptr);
    bool importJsonForBook(int bookId, const QString &fingerprint, const QString &jsonPath, ImportCounts &counts);
    bool importKoreaderForBook(int bookId, const QString &fingerprint, ImportCounts &counts);
    bool exportKoreaderForBook(int bookId);
    void scheduleAutoSync(int bookId);
    void flushAutoSync();

    Library *m_library = nullptr;
    QString m_folder;
    QString m_deviceId;
    bool m_autoSync = false;
    bool m_mirrorMarkdown = true;
    bool m_koreaderEnabled = false;
    QString m_lastSummary;
    QString m_lastError;
    bool m_syncing = false;
    QSet<int> m_pendingAutoSyncIds;
    QTimer m_autoSyncTimer;
};
