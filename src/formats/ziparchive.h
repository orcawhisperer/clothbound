#pragma once

#include <QByteArray>
#include <QFile>
#include <QHash>
#include <QMutex>
#include <QString>
#include <QStringList>
#include <atomic>

// Reads entries of a ZIP archive (an EPUB is one) by name, in any order and
// from any thread. It covers what books use: stored and deflated entries,
// with zip64 for very large archives. Nothing is ever written.
class ZipArchive {
public:
    static constexpr quint64 kMaxEntrySize = 128ull * 1024 * 1024;
    static constexpr quint64 kMaxDirectorySize = 16ull * 1024 * 1024;
    static constexpr quint64 kMaxEntryCount = 65536ull;
    static constexpr quint64 kDefaultMaxArchiveInflateBytes = 512ull * 1024 * 1024;

    explicit ZipArchive(const QString &path);

    bool open();
    bool isOpen() const { return m_open; }
    QString errorString() const { return m_error; }
    QString path() const { return m_path; }

    // Entry names in archive order, without directories.
    QStringList names() const { return m_names; }
    bool contains(const QString &name) const { return m_entries.contains(name); }
    // The stored name for `name`: itself, or a case-insensitive match, since
    // books sometimes link "Images/Cover.jpg" to "images/cover.jpg".
    QString resolve(const QString &name) const;
    // Uncompressed size, or -1 when there is no such entry.
    qint64 size(const QString &name) const;
    bool encrypted(const QString &name) const;
    QByteArray read(const QString &name, QString *error = nullptr) const;

    // Per-unique-entry inflation budget and active in-flight memory budget for
    // this archive instance (defaults to 512 MiB). Re-reading an already
    // accounted entry never exhausts the unique-entry budget.
    quint64 inflatedBytes() const { return m_inflatedBytes.load(std::memory_order_relaxed); }
    quint64 maxArchiveInflateBytes() const { return m_maxArchiveInflateBytes.load(std::memory_order_relaxed); }
    void setMaxArchiveInflateBytes(quint64 bytes) { m_maxArchiveInflateBytes.store(bytes, std::memory_order_relaxed); }

private:
    struct Entry {
        quint64 offset = 0;
        quint64 compressed = 0;
        quint64 uncompressed = 0;
        quint64 maxEnd = 0;
        quint32 crc = 0;
        quint16 method = 0;
        quint16 flags = 0;
    };

    bool fail(const QString &message);
    bool readCentralDirectory(const QByteArray &directory, quint64 count, quint64 fileSize, quint64 directoryOffset,
                              quint64 directorySize);

    QString m_path;
    QString m_error;
    bool m_open = false;
    mutable QFile m_file;
    mutable QMutex m_mutex;
    mutable QMutex m_budgetMutex;
    mutable std::atomic<quint64> m_inflatedBytes{0};
    std::atomic<quint64> m_maxArchiveInflateBytes{kDefaultMaxArchiveInflateBytes};
    mutable quint64 m_uniqueInflatedBytes = 0;
    mutable quint64 m_uniquePendingBytes = 0;
    mutable quint64 m_inFlightBytes = 0;
    mutable QHash<QString, quint64> m_entryInflated;
    QHash<QString, Entry> m_entries;
    QHash<QString, QString> m_folded;
    QStringList m_names;
};
