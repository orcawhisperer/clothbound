// From Omacut (MIT, David Heinemeier Hansson): the portal request and its
// response handling use async D-Bus calls without blocking Introspect.
#include "app/portalfilepicker.h"

#include <QCoreApplication>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QWindow>

namespace {
struct PortalFilterRule {
    uint type;
    QString pattern;
};

using PortalFilterRules = QList<PortalFilterRule>;

struct PortalFileFilter {
    QString name;
    PortalFilterRules rules;
};

using PortalFileFilters = QList<PortalFileFilter>;

QDBusArgument &operator<<(QDBusArgument &argument, const PortalFilterRule &rule) {
    argument.beginStructure();
    argument << rule.type << rule.pattern;
    argument.endStructure();
    return argument;
}

const QDBusArgument &operator>>(const QDBusArgument &argument, PortalFilterRule &rule) {
    argument.beginStructure();
    argument >> rule.type >> rule.pattern;
    argument.endStructure();
    return argument;
}

QDBusArgument &operator<<(QDBusArgument &argument, const PortalFileFilter &filter) {
    argument.beginStructure();
    argument << filter.name << filter.rules;
    argument.endStructure();
    return argument;
}

const QDBusArgument &operator>>(const QDBusArgument &argument, PortalFileFilter &filter) {
    argument.beginStructure();
    argument >> filter.name >> filter.rules;
    argument.endStructure();
    return argument;
}

void registerPortalFilterTypes() {
    static const bool registered = [] {
        qDBusRegisterMetaType<PortalFilterRule>();
        qDBusRegisterMetaType<PortalFilterRules>();
        qDBusRegisterMetaType<PortalFileFilter>();
        qDBusRegisterMetaType<PortalFileFilters>();
        return true;
    }();
    Q_UNUSED(registered);
}

PortalFileFilter bookFilter() {
    return {
        QCoreApplication::translate("PortalFilePicker", "Books"),
        {
            {1, QStringLiteral("application/epub+zip")},
            {1, QStringLiteral("application/pdf")},
            {0, QStringLiteral("*.epub")},
            {0, QStringLiteral("*.kepub")},
            {0, QStringLiteral("*.pdf")},
        },
    };
}

PortalFileFilters bookFilters() {
    return {
        bookFilter(),
        {QCoreApplication::translate("PortalFilePicker", "All files"), {{0, QStringLiteral("*")}}},
    };
}

PortalFileFilter coverImageFilter() {
    return {
        QCoreApplication::translate("PortalFilePicker", "Images"),
        {
            {1, QStringLiteral("image/png")},
            {1, QStringLiteral("image/jpeg")},
            {1, QStringLiteral("image/webp")},
            {0, QStringLiteral("*.png")},
            {0, QStringLiteral("*.jpg")},
            {0, QStringLiteral("*.jpeg")},
            {0, QStringLiteral("*.webp")},
        },
    };
}

PortalFileFilters coverImageFilters() {
    return {
        coverImageFilter(),
        {QCoreApplication::translate("PortalFilePicker", "All files"), {{0, QStringLiteral("*")}}},
    };
}

QString portalToken() {
    return QStringLiteral("clothbound_%1").arg(QRandomGenerator::global()->generate());
}

QByteArray portalPathBytes(const QString &path) {
    QByteArray bytes = path.toUtf8();
    bytes.append('\0');
    return bytes;
}

QString sanitizeSuggestedName(const QString &raw) {
    QString name = raw.trimmed();
    if (name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\')))
        name = QFileInfo(name).fileName();
    QString clean;
    clean.reserve(name.size());
    for (const QChar c : std::as_const(name)) {
        if (c.unicode() >= 0x20 && c.unicode() != 0x7F && c != QLatin1Char('/') && c != QLatin1Char('\\'))
            clean.append(c);
    }
    return clean.trimmed();
}

QString standardFolder(QStandardPaths::StandardLocation loc) {
    const QString path = QStandardPaths::writableLocation(loc);
    const bool inFlatpak = !qEnvironmentVariableIsEmpty("FLATPAK_ID");
    if (!path.isEmpty() && QDir(path).exists()) {
        // Inside a Flatpak sandbox, if xdg-user-dirs points a folder at $HOME itself,
        // avoid forcing the portal chooser onto $HOME.
        if (!inFlatpak || QDir::cleanPath(path) != QDir::cleanPath(QDir::homePath()))
            return path;
    }
    return {};
}

QString openFolder() {
    if (const QString docs = standardFolder(QStandardPaths::DocumentsLocation); !docs.isEmpty())
        return docs;
    // Inside a Flatpak sandbox, ~/Documents is typically not mounted directly.
    // Returning an empty path omits current_folder so xdg-desktop-portal opens
    // at the user's real desktop Documents or last-used folder instead of $HOME.
    if (!qEnvironmentVariableIsEmpty("FLATPAK_ID"))
        return {};
    return QDir::homePath();
}

QString picturesFolder() {
    if (const QString pics = standardFolder(QStandardPaths::PicturesLocation); !pics.isEmpty())
        return pics;
    return openFolder();
}
}  // namespace

PortalFilePicker::PortalFilePicker(QObject *parent) : FilePicker(parent) {
    registerPortalFilterTypes();
}

PortalFilePicker::~PortalFilePicker() {
    closePendingRequest();
    clearPending();
}

void PortalFilePicker::setParentWindow(QWindow *window) { m_parentWindow = window; }

QString PortalFilePicker::parentWindowIdentifier() const {
    if (!m_parentWindow || !m_parentWindow->isVisible())
        return {};
    if (QGuiApplication::platformName() == QLatin1String("xcb")) {
        const WId wid = m_parentWindow->winId();
        if (wid != 0)
            return QStringLiteral("x11:%1").arg(qulonglong(wid), 0, 16);
    }
    return {};
}

void PortalFilePicker::chooseFolders() {
    QVariantMap options;
    options.insert(QStringLiteral("accept_label"), tr("Add"));
    options.insert(QStringLiteral("modal"), true);
    options.insert(QStringLiteral("multiple"), true);
    options.insert(QStringLiteral("directory"), true);
    if (const QString folder = openFolder(); !folder.isEmpty())
        options.insert(QStringLiteral("current_folder"), portalPathBytes(folder));
    requestFile(QStringLiteral("OpenFile"), tr("Add Folders of Books"), options, Action::Open);
}

void PortalFilePicker::chooseBooks() {
    QVariantMap options;
    options.insert(QStringLiteral("accept_label"), tr("Add"));
    options.insert(QStringLiteral("modal"), true);
    options.insert(QStringLiteral("multiple"), true);
    if (const QString folder = openFolder(); !folder.isEmpty())
        options.insert(QStringLiteral("current_folder"), portalPathBytes(folder));
    options.insert(QStringLiteral("filters"), QVariant::fromValue(bookFilters()));
    options.insert(QStringLiteral("current_filter"), QVariant::fromValue(bookFilter()));
    requestFile(QStringLiteral("OpenFile"), tr("Add Books"), options, Action::Open);
}

void PortalFilePicker::chooseSaveFile(const QString &title, const QString &suggestedName,
                                      const QString &filterName, const QStringList &patterns,
                                      const QString &tag) {
    QVariantMap options;
    options.insert(QStringLiteral("modal"), true);
    if (const QString safeName = sanitizeSuggestedName(suggestedName); !safeName.isEmpty())
        options.insert(QStringLiteral("current_name"), safeName);
    if (const QString folder = openFolder(); !folder.isEmpty())
        options.insert(QStringLiteral("current_folder"), portalPathBytes(folder));

    PortalFilterRules rules;
    for (const QString &raw : patterns) {
        const QString pat = raw.trimmed();
        if (!pat.isEmpty())
            rules.append({0, pat});
    }
    if (!rules.isEmpty()) {
        const QString label = filterName.trimmed().isEmpty() ? tr("Files") : filterName.trimmed();
        const PortalFileFilter primary{label, rules};
        const PortalFileFilters all{
            primary,
            {tr("All files"), {{0, QStringLiteral("*")}}},
        };
        options.insert(QStringLiteral("filters"), QVariant::fromValue(all));
        options.insert(QStringLiteral("current_filter"), QVariant::fromValue(primary));
    }

    const QString dialogTitle = title.trimmed().isEmpty() ? tr("Save File") : title.trimmed();
    requestFile(QStringLiteral("SaveFile"), dialogTitle, options, Action::SaveFile, tag);
}

void PortalFilePicker::chooseSingleFolder(const QString &title, const QString &tag) {
    QVariantMap options;
    options.insert(QStringLiteral("modal"), true);
    options.insert(QStringLiteral("directory"), true);
    options.insert(QStringLiteral("multiple"), false);
    if (const QString folder = openFolder(); !folder.isEmpty())
        options.insert(QStringLiteral("current_folder"), portalPathBytes(folder));
    const QString dialogTitle = title.trimmed().isEmpty() ? tr("Choose Folder") : title.trimmed();
    requestFile(QStringLiteral("OpenFile"), dialogTitle, options, Action::SingleFolder, tag);
}

void PortalFilePicker::chooseCoverImage(const QString &tag) {
    QVariantMap options;
    options.insert(QStringLiteral("accept_label"), tr("Choose"));
    options.insert(QStringLiteral("modal"), true);
    options.insert(QStringLiteral("multiple"), false);
    if (const QString folder = picturesFolder(); !folder.isEmpty())
        options.insert(QStringLiteral("current_folder"), portalPathBytes(folder));
    options.insert(QStringLiteral("filters"), QVariant::fromValue(coverImageFilters()));
    options.insert(QStringLiteral("current_filter"), QVariant::fromValue(coverImageFilter()));
    requestFile(QStringLiteral("OpenFile"), tr("Choose Cover Image"), options, Action::CoverImage, tag);
}

bool PortalFilePicker::connectToRequestPath(const QString &path) {
    m_pendingPath = path;
    return QDBusConnection::sessionBus().connect(
        QStringLiteral("org.freedesktop.portal.Desktop"), m_pendingPath,
        QStringLiteral("org.freedesktop.portal.Request"), QStringLiteral("Response"),
        this, SLOT(handleResponse(uint,QVariantMap,QDBusMessage)));
}

void PortalFilePicker::closePendingRequest() {
    if (m_pendingPath.isEmpty())
        return;
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected())
        return;
    QDBusMessage message = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.portal.Desktop"), m_pendingPath,
        QStringLiteral("org.freedesktop.portal.Request"), QStringLiteral("Close"));
    bus.asyncCall(message);
}

void PortalFilePicker::requestFile(const QString &method, const QString &title,
                                   QVariantMap options, Action action, const QString &tag) {
    // A request whose Response never arrives (the portal crashed or was
    // killed with the dialog up) must not wedge every later dialog behind
    // it: close the stuck one best-effort and replace it.
    if (m_pendingAction != Action::None) {
        closePendingRequest();
        clearPending();
    }

    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        emit failed(tr("The XDG desktop portal file chooser is not available."));
        return;
    }

    // Subscribe to the Response signal at the request path the portal will
    // derive from our handle_token *before* making the call, so a response
    // can't slip past while our match rule is still being installed.
    const QString token = portalToken();
    options.insert(QStringLiteral("handle_token"), token);
    QString sender = bus.baseService().mid(1);
    sender.replace(QLatin1Char('.'), QLatin1Char('_'));
    const QString predictedPath =
        QStringLiteral("/org/freedesktop/portal/desktop/request/%1/%2").arg(sender, token);

    m_pendingAction = action;
    m_pendingTag = tag;
    if (!connectToRequestPath(predictedPath)) {
        clearPending();
        emit failed(tr("Could not listen for the portal file picker response."));
        return;
    }

    QDBusMessage message = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.portal.Desktop"),
        QStringLiteral("/org/freedesktop/portal/desktop"),
        QStringLiteral("org.freedesktop.portal.FileChooser"),
        method);
    message << parentWindowIdentifier() << title << options;

    const int generation = ++m_pendingGeneration;
    auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(message), this);
    m_pendingWatcher = watcher;

    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher, generation]() {
        QDBusPendingReply<QDBusObjectPath> reply = *watcher;
        watcher->deleteLater();
        if (m_pendingWatcher == watcher)
            m_pendingWatcher = nullptr;

        // Superseded by a newer request, or a response may already have
        // been handled while the reply was in flight.
        if (generation != m_pendingGeneration || m_pendingAction == Action::None)
            return;

        if (reply.isError()) {
            clearPending();
            emit failed(tr("The portal file picker failed: %1")
                            .arg(reply.error().message()));
            return;
        }

        // Old portal versions can hand back a different request path than the
        // handle_token predicts; move our subscription over if so.
        const QString actualPath = reply.value().path();
        if (actualPath != m_pendingPath) {
            QDBusConnection::sessionBus().disconnect(
                QStringLiteral("org.freedesktop.portal.Desktop"), m_pendingPath,
                QStringLiteral("org.freedesktop.portal.Request"), QStringLiteral("Response"),
                this, SLOT(handleResponse(uint,QVariantMap,QDBusMessage)));
            if (!connectToRequestPath(actualPath)) {
                clearPending();
                emit failed(tr("Could not listen for the portal file picker response."));
            }
        }
    });
}

void PortalFilePicker::handleResponse(uint response, const QVariantMap &results, const QDBusMessage &msg) {
    // Reject late or superseded responses whose D-Bus object path does not
    // match the currently active request path.
    const QString incomingPath = !msg.path().isEmpty() ? msg.path()
                               : calledFromDBus()       ? message().path()
                                                        : QString();
    if (m_pendingAction == Action::None || m_pendingPath.isEmpty() || incomingPath != m_pendingPath)
        return;

    const Action action = m_pendingAction;
    const QString tag = m_pendingTag;
    clearPending();

    if (response == 1)
        return;
    if (response != 0) {
        emit failed(tr("The portal file picker could not complete the request."));
        return;
    }

    const QStringList uris = results.value(QStringLiteral("uris")).toStringList();
    if (uris.isEmpty())
        return;

    auto parseUri = [](const QString &uri) {
        QUrl url = QUrl::fromEncoded(uri.toUtf8(), QUrl::StrictMode);
        if (!url.isValid())
            url = QUrl(uri);
        return url;
    };

    if (action == Action::Open) {
        QList<QUrl> urls;
        urls.reserve(uris.size());
        for (const QString &uri : uris)
            urls.append(parseUri(uri));
        emit chosen(urls);
    } else if (action == Action::SaveFile) {
        emit saveFileChosen(parseUri(uris.first()), tag);
    } else if (action == Action::SingleFolder) {
        emit folderChosen(parseUri(uris.first()), tag);
    } else if (action == Action::CoverImage) {
        emit coverImageChosen(parseUri(uris.first()), tag);
    }
}

void PortalFilePicker::clearPending() {
    // Bump generation so any in-flight reply watcher belonging to this request
    // becomes a no-op if it finishes after clearPending().
    ++m_pendingGeneration;
    // A caller that never gets its reply must not outlive the request it
    // belonged to (repeated stuck requests would otherwise pile them up).
    if (m_pendingWatcher) {
        m_pendingWatcher->deleteLater();
        m_pendingWatcher = nullptr;
    }
    if (!m_pendingPath.isEmpty()) {
        QDBusConnection::sessionBus().disconnect(
            QStringLiteral("org.freedesktop.portal.Desktop"), m_pendingPath,
            QStringLiteral("org.freedesktop.portal.Request"), QStringLiteral("Response"),
            this, SLOT(handleResponse(uint,QVariantMap,QDBusMessage)));
    }

    m_pendingPath.clear();
    m_pendingTag.clear();
    m_pendingAction = Action::None;
}
