#pragma once

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>

// Choosing files, folders, save destinations, and cover images. The window
// only sees this interface, so tests can hand it a picker that needs no portal.
class FilePicker : public QObject {
    Q_OBJECT

public:
    explicit FilePicker(QObject *parent = nullptr) : QObject(parent) {}
    ~FilePicker() override = default;

    Q_INVOKABLE virtual void chooseFolders() = 0;
    Q_INVOKABLE virtual void chooseBooks() = 0;
    Q_INVOKABLE virtual void chooseSaveFile(const QString &title, const QString &suggestedName,
                                            const QString &filterName, const QStringList &patterns,
                                            const QString &tag = {}) {
        Q_UNUSED(title);
        Q_UNUSED(suggestedName);
        Q_UNUSED(filterName);
        Q_UNUSED(patterns);
        Q_UNUSED(tag);
    }
    Q_INVOKABLE virtual void chooseSingleFolder(const QString &title, const QString &tag = {}) {
        Q_UNUSED(title);
        Q_UNUSED(tag);
    }
    Q_INVOKABLE virtual void chooseCoverImage(const QString &tag = {}) { Q_UNUSED(tag); }

signals:
    void chosen(const QList<QUrl> &urls);
    void saveFileChosen(const QUrl &url, const QString &tag);
    void folderChosen(const QUrl &url, const QString &tag);
    void coverImageChosen(const QUrl &url, const QString &tag);
    void failed(const QString &message);
};
