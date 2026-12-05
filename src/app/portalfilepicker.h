#pragma once

// The xdg-desktop-portal file chooser, from Omacut (MIT, David Heinemeier
// Hansson), choosing folders, books, save destinations, and cover images.

#include <QDBusContext>
#include <QDBusMessage>
#include <QPointer>
#include <QVariantMap>

#include "app/filepicker.h"

class QDBusPendingCallWatcher;
class QWindow;

class PortalFilePicker : public FilePicker, protected QDBusContext {
    Q_OBJECT

public:
    explicit PortalFilePicker(QObject *parent = nullptr);
    ~PortalFilePicker() override;

    void setParentWindow(QWindow *window);
    QString parentWindowIdentifier() const;

    void chooseFolders() override;
    void chooseBooks() override;
    void chooseSaveFile(const QString &title, const QString &suggestedName,
                        const QString &filterName, const QStringList &patterns,
                        const QString &tag = {}) override;
    void chooseSingleFolder(const QString &title, const QString &tag = {}) override;
    void chooseCoverImage(const QString &tag = {}) override;

private slots:
    void handleResponse(uint response, const QVariantMap &results, const QDBusMessage &msg);

private:
    friend class ClothboundTests;

    enum class Action {
        None,
        Open,
        SaveFile,
        SingleFolder,
        CoverImage
    };

    void requestFile(const QString &method, const QString &title,
                     QVariantMap options, Action action, const QString &tag = {});
    bool connectToRequestPath(const QString &path);
    void clearPending();
    // Best-effort Close of the pending portal request, if there is one.
    void closePendingRequest();

    QPointer<QWindow> m_parentWindow;
    QString m_pendingPath;
    QString m_pendingTag;
    Action m_pendingAction = Action::None;
    // Bumped per request, so a late reply for a replaced request is ignored.
    int m_pendingGeneration = 0;
    QDBusPendingCallWatcher *m_pendingWatcher = nullptr;
};
