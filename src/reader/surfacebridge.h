#pragma once

#include <QObject>
#include <QPointer>
#include <QString>
#include <QVariantMap>

class Reader;

// Narrow QWebChannel bridge exposed to the untrusted EPUB web surface
// (`reader.js` as `channel.objects.bridge`). Exposes ONLY the twelve
// surface->host entry points required by reader.js, enforcing a mandatory
// active-session token check on every stateful callback so a compromised
// book/renderer cannot reach privileged Reader methods (openBook, copyText,
// passageFrom, formatBookCitation, saveBookAppearance, etc.).
class SurfaceBridge : public QObject {
    Q_OBJECT

public:
    explicit SurfaceBridge(Reader *reader, QObject *parent = nullptr);
    ~SurfaceBridge() override = default;

    Q_INVOKABLE void surfaceLoaded();
    Q_INVOKABLE void relocated(const QVariantMap &location);
    Q_INVOKABLE void tapped(const QString &zone);
    Q_INVOKABLE void keyPressed(const QString &key, int modifiers);
    Q_INVOKABLE void selectionChanged(const QVariantMap &selection);
    Q_INVOKABLE void markClicked(int id, const QVariantMap &rect);
    Q_INVOKABLE void imageClicked(const QVariantMap &info);
    Q_INVOKABLE void openExternal(const QString &url);
    Q_INVOKABLE void speakableReadyFor(qint64 session, int chapter, const QString &blocks);
    Q_INVOKABLE void listenFromSession(qint64 session, int chapter, qint64 offset);
    Q_INVOKABLE void notifyPageTurn(int direction);
    Q_INVOKABLE void log(const QString &message);

private:
    bool hasMatchingSession(const QVariantMap &payload) const;
    bool matchesSessionId(qint64 session) const;

    QPointer<Reader> m_reader;
};
