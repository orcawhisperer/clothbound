#include "app/appcontext.h"

#include "ai/aiservices.h"
#include "ai/anthropicprovider.h"
#include "ai/booksearch.h"
#include "ai/companion.h"
#include "ai/gemini.h"
#include "ai/illustrator.h"
#include "ai/keystore.h"
#include "ai/localmodels.h"
#include "ai/localsetup.h"
#include "ai/openaicompatprovider.h"
#include "app/instance.h"
#include "app/notifier.h"
#include "app/portalfilepicker.h"
#include "app/surfacewatcher.h"
#include "app/systemcheck.h"
#include "app/theme.h"
#include "app/translator.h"
#include "app/trayicon.h"
#include "audio/audiobook.h"
#include "audio/audiocache.h"
#include "audio/cast.h"
#include "audio/download.h"
#include "audio/localspeech.h"
#include "audio/mpris.h"
#include "audio/narration.h"
#include "audio/voicecatalog.h"
#include "audio/voicepacks.h"
#include "formats/bookscheme.h"
#include "formats/coverprovider.h"
#include "formats/pdfpages.h"
#include "library/library.h"
#include "library/libraryfinder.h"
#include "library/libraryindex.h"
#include "library/marks.h"
#include "library/syncbridge.h"
#include "online/opdsclient.h"
#include "online/webimporter.h"
#include "reader/reader.h"
#include "reader/readerimageprovider.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusVariant>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlError>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>
#include <cstdio>

namespace {
AppContext *g_appContext = nullptr;

constexpr qsizetype kMaxDeepLinkBytes = 4096;

bool containsControlChars(const QString &text) {
    for (const QChar c : text) {
        if (c.unicode() < 0x20 || c.unicode() == 0x7F)
            return true;
    }
    return false;
}

bool containsPercentEncodedControl(const QString &encoded) {
    auto hexDigit = [](QChar c) -> int {
        const ushort u = c.unicode();
        if (u >= '0' && u <= '9')
            return u - '0';
        if (u >= 'a' && u <= 'f')
            return 10 + (u - 'a');
        if (u >= 'A' && u <= 'F')
            return 10 + (u - 'A');
        return -1;
    };
    const qsizetype n = encoded.size();
    for (qsizetype i = 0; i + 2 < n; ++i) {
        if (encoded[i] != QLatin1Char('%'))
            continue;
        const int hi = hexDigit(encoded[i + 1]);
        const int lo = hexDigit(encoded[i + 2]);
        if (hi >= 0 && lo >= 0) {
            const int byte = (hi << 4) | lo;
            if (byte < 0x20 || byte == 0x7F)
                return true;
        }
    }
    return false;
}

// The desktop's interface font, e.g. "Adwaita Sans 11", from the settings
// portal (as Hype does), queried asynchronously so cold start never blocks.
void adoptDesktopFont(QObject *context) {
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected())
        return;
    auto call = QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.portal.Desktop"),
                                               QStringLiteral("/org/freedesktop/portal/desktop"),
                                               QStringLiteral("org.freedesktop.portal.Settings"),
                                               QStringLiteral("ReadOne"));
    call.setArguments({QStringLiteral("org.gnome.desktop.interface"), QStringLiteral("font-name")});
    auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(call), context);
    QObject::connect(watcher, &QDBusPendingCallWatcher::finished, context, [](QDBusPendingCallWatcher *pending) {
        const QDBusPendingReply<QDBusVariant> reply = *pending;
        pending->deleteLater();
        if (!reply.isValid())
            return;
        const QString name = reply.value().variant().toString();
        const int space = name.lastIndexOf(QLatin1Char(' '));
        const double size = name.mid(space + 1).toDouble();
        if (space <= 0 || size <= 0)
            return;
        QFont font(name.left(space));
        font.setPointSizeF(size);
        QGuiApplication::setFont(font);
    });
}
}  // namespace

bool isDeepLinkArg(const QString &arg) {
    return arg.startsWith(QLatin1String("clothbound://"), Qt::CaseInsensitive);
}

QString normalizeBookArg(const QString &arg) {
    if (arg.isEmpty())
        return {};
    if (isDeepLinkArg(arg))
        return arg;
    if (arg.startsWith(QLatin1String("file://"), Qt::CaseInsensitive)) {
        QUrl url = QUrl::fromEncoded(arg.toUtf8(), QUrl::StrictMode);
        if (!url.isValid())
            url = QUrl(arg);
        if (url.isLocalFile())
            return QFileInfo(url.toLocalFile()).absoluteFilePath();
    }
    return QFileInfo(arg).absoluteFilePath();
}

bool parseDeepLinkAddUrl(const QString &raw, QString *decodedUrlOut, QString *errorOut) {
    if (decodedUrlOut)
        decodedUrlOut->clear();
    if (errorOut)
        errorOut->clear();

    auto reject = [errorOut](const QString &reason) {
        if (errorOut)
            *errorOut = reason;
        return false;
    };

    if (raw.isEmpty())
        return reject(QStringLiteral("Deep link is empty."));
    if (raw.toUtf8().size() > kMaxDeepLinkBytes)
        return reject(QStringLiteral("Deep link exceeds maximum allowed length (4096 bytes)."));
    if (containsControlChars(raw))
        return reject(QStringLiteral("Deep link contains control characters."));

    const QUrl uri(raw, QUrl::StrictMode);
    if (!uri.isValid())
        return reject(QStringLiteral("Deep link is not a valid URI."));
    if (uri.scheme().compare(QLatin1String("clothbound"), Qt::CaseInsensitive) != 0)
        return reject(QStringLiteral("Deep link must use the clothbound:// scheme."));
    if (!uri.userInfo().isEmpty() || uri.port() != -1 || uri.hasFragment())
        return reject(QStringLiteral("Deep link contains unsupported authority or fragment."));
    if (uri.host().compare(QLatin1String("add"), Qt::CaseInsensitive) != 0)
        return reject(QStringLiteral("Unknown clothbound:// deep link host (expected clothbound://add)."));
    if (!uri.path().isEmpty())
        return reject(QStringLiteral("Unexpected path in clothbound://add deep link."));

    const QUrlQuery query(uri);
    const QStringList encodedValues = query.allQueryItemValues(QStringLiteral("url"), QUrl::FullyEncoded);
    if (encodedValues.isEmpty())
        return reject(QStringLiteral("Deep link is missing the required url parameter."));
    if (encodedValues.size() > 1)
        return reject(QStringLiteral("Deep link must specify only one url parameter."));
    if (containsPercentEncodedControl(encodedValues.first()))
        return reject(QStringLiteral("Deep link URL contains encoded control characters."));

    const QString decoded = query.queryItemValue(QStringLiteral("url"), QUrl::FullyDecoded);
    if (decoded.isEmpty())
        return reject(QStringLiteral("Deep link url parameter is empty."));
    if (decoded.toUtf8().size() > kMaxDeepLinkBytes)
        return reject(QStringLiteral("Deep link target URL exceeds maximum allowed length."));
    if (containsControlChars(decoded))
        return reject(QStringLiteral("Deep link target URL contains control characters."));
    for (const QChar c : decoded) {
        if (c.isSpace())
            return reject(QStringLiteral("Deep link target URL contains whitespace."));
    }

    if (decoded.startsWith(QLatin1String("arxiv:"), Qt::CaseInsensitive)) {
        const QString arxivId = WebImporter::parseArxivId(decoded);
        if (arxivId.isEmpty())
            return reject(QStringLiteral("Invalid arXiv identifier in deep link."));
        if (decodedUrlOut)
            *decodedUrlOut = QStringLiteral("arxiv:") + arxivId;
        return true;
    }

    if (decoded.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) ||
        decoded.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)) {
        const QUrl target(decoded, QUrl::StrictMode);
        const QString scheme = target.scheme().toLower();
        if (!target.isValid() || (scheme != QLatin1String("http") && scheme != QLatin1String("https")) ||
            target.host().isEmpty())
            return reject(QStringLiteral("Invalid HTTP(S) URL in deep link."));
        if (decodedUrlOut)
            *decodedUrlOut = decoded;
        return true;
    }

    return reject(QStringLiteral("Deep link URL must start with http://, https://, or arxiv:."));
}

AppContext::AppContext() { g_appContext = this; }

AppContext::~AppContext() {
    if (g_appContext == this)
        g_appContext = nullptr;
}

AppContext *AppContext::instance() { return g_appContext; }

bool AppContext::initialize(QGuiApplication &app, const QSettings &appearance,
                            std::function<void(const char *)> markPhase) {
    auto mark = [&markPhase](const char *phase) {
        if (markPhase)
            markPhase(phase);
    };

    // Installed before anything is translated, and every qsTr() binding is
    // re-evaluated when the language changes.
    m_translator = std::make_unique<Translator>();
    app.installTranslator(m_translator.get());
    for (const char *font : {":/fonts/Literata.ttf", ":/fonts/Literata-Italic.ttf"})
        QFontDatabase::addApplicationFont(QString::fromLatin1(font));
    // Inter's variable font names its family "Inter Variable".
    const QStringList interFamilies =
        QFontDatabase::applicationFontFamilies(QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/Inter.ttf")));
    // The interface is set in Inter at 13 px, as designed, unless the reader
    // asked for the desktop's own font in Settings.
    if (appearance.value(QStringLiteral("appearance/desktopFont"), false).toBool()) {
        adoptDesktopFont(&app);
    } else {
        QFont inter(interFamilies.value(0, QStringLiteral("Inter")));
        inter.setPixelSize(13);
        inter.setHintingPreference(QFont::PreferNoHinting);
        QGuiApplication::setFont(inter);
    }
    // Clothbound's own Controls style (src/ui/style/Clothbound), on top of Basic.
    QQuickStyle::setStyle(QStringLiteral("Clothbound"));
    mark("fonts_and_style");

    m_theme = std::make_unique<Theme>();
    m_theme->setAppearance(appearance.value(QStringLiteral("appearance/mode"), QStringLiteral("match")).toString());
    m_theme->setCorners(appearance.value(QStringLiteral("appearance/corners"), QStringLiteral("match")).toString());
    m_theme->setReducedMotion(appearance.value(QStringLiteral("appearance/reducedMotion"), false).toBool());

    m_library = std::make_unique<Library>();
    if (!m_library->open()) {
        m_error = m_library->errorString();
        return false;
    }
    m_picker = std::make_unique<PortalFilePicker>();
    mark("theme_and_library");

    // The reading surface's own profile: Qt's default QQuickWebEngineProfile is
    // off-the-record with an in-memory HTTP cache (nothing written to disk, no
    // cookies), serves books solely from their ZIPs, and blocks all network I/O.
    // LazyWebProfile defers creating defaultProfile() (and Chromium's child
    // processes) until the first EPUB is opened.
    m_bookScheme = std::make_unique<BookScheme>();
    m_offline = std::make_unique<OfflineInterceptor>();
    m_webProfile = std::make_unique<LazyWebProfile>(m_bookScheme.get(), m_offline.get());
    m_reader = std::make_unique<Reader>(m_library.get(), m_bookScheme.get());
    mark("webengine_profile");

    // The composition root for intelligence: Gemini, OpenAI, Anthropic, and
    // OpenRouter cloud providers plus local servers and built-in offline voices.
    // Features only ever see AiServices.
    const QString dataDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    const QString cacheDir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    const QString dbConn = m_library->database().connectionName();

    m_keys = std::make_unique<SecretKeyStore>();
    m_gemini = std::make_unique<GeminiProvider>();
    m_openai = std::make_unique<OpenAiCompatProvider>(OpenAiCompatProvider::Preset::OpenAi);
    m_openrouter = std::make_unique<OpenAiCompatProvider>(OpenAiCompatProvider::Preset::OpenRouter);
    m_anthropic = std::make_unique<AnthropicProvider>();
    m_localModels = std::make_unique<LocalModels>();
    m_voicePacks = std::make_unique<VoicePacks>(dataDir + QStringLiteral("/voices"));
    m_localSpeech = std::make_unique<LocalSpeech>(m_voicePacks.get());

    m_ai = std::make_unique<AiServices>(m_gemini.get(), nullptr, dbConn);
    m_ai->registerCloudProvider(QStringLiteral("openai"), m_openai.get());
    m_ai->registerCloudProvider(QStringLiteral("anthropic"), m_anthropic.get());
    m_ai->registerCloudProvider(QStringLiteral("openrouter"), m_openrouter.get());
    m_ai->lookUpKeyIn(m_keys.get());
    m_ai->setLocalModels(m_localModels.get());
    m_ai->setLocalSpeech(m_localSpeech.get());
    mark("services_ai");

    m_audioCache = std::make_unique<AudioCache>(cacheDir + QStringLiteral("/audio"), dbConn);
    m_systemCheck = std::make_unique<SystemCheck>(m_ai.get(), m_localSpeech.get());
    m_localSetup = std::make_unique<LocalSetup>(m_ai.get());
    m_voices = std::make_unique<VoiceCatalog>(m_ai.get(), m_audioCache.get(), m_reader.get(), dbConn,
                                              cacheDir + QStringLiteral("/voices.json"));
    m_cast = std::make_unique<Cast>(m_ai.get(), m_audioCache.get(), m_reader.get(), m_library.get(), m_voices.get(),
                                    m_voicePacks.get());
    m_narration = std::make_unique<Narration>(m_ai.get(), m_audioCache.get(), m_reader.get(), m_library.get());
    QObject::connect(&app, &QCoreApplication::aboutToQuit, m_narration.get(), &Narration::stop);
    m_mpris = std::make_unique<Mpris>(m_narration.get(), m_reader.get(), m_library.get());
    m_download = std::make_unique<Download>(m_ai.get(), m_audioCache.get(), m_reader.get(), m_narration.get());
    m_narration->setCast(m_cast.get());
    m_download->setCast(m_cast.get());
    m_audiobook = std::make_unique<Audiobook>(m_audioCache.get(), m_download.get(), m_reader.get(), m_library.get());
    mark("services_audio");

    m_bookSearch = std::make_unique<BookSearch>(m_reader.get());
    m_bookSearch->setMeaning(m_ai.get(), dbConn);
    m_marks = std::make_unique<Marks>(m_library.get());
    m_companion = std::make_unique<Companion>(m_ai.get(), m_reader.get(), dbConn);
    m_illustrator = std::make_unique<Illustrator>(m_ai.get(), m_reader.get(), dbConn,
                                                  dataDir + QStringLiteral("/illustrations"));
    m_webImporter = std::make_unique<WebImporter>(m_library.get(), dataDir);
    m_opds = std::make_unique<OpdsClient>(m_library.get(), m_keys.get(), dataDir);
    m_syncBridge = std::make_unique<SyncBridge>(m_library.get());
    QObject::connect(m_reader.get(), &Reader::bookChanged, m_marks.get(),
                     [marks = m_marks.get(), reader = m_reader.get()] { marks->setBook(reader->bookId()); });

    m_libraryFinder = std::make_unique<LibraryFinder>();
    m_libraryIndex = std::make_unique<LibraryIndex>();
    m_notifier = std::make_unique<Notifier>();
    m_trayIcon = std::make_unique<TrayIcon>();
    m_surfaceWatcher = std::make_unique<SurfaceWatcher>();
    QObject::connect(m_translator.get(), &Translator::changed, m_trayIcon.get(), &TrayIcon::retranslate);
    mark("services_reader_online");

    // Every book's words, searchable from the palette, read in gently after
    // start-up and after each scan.
    auto indexLibrary = [library = m_library.get(), index = m_libraryIndex.get()] {
        QList<LibraryIndex::Source> books;
        for (const BookRecord &r : library->visibleRecords())
            books.append({r.id, r.path, r.format, r.mtime});
        index->update(books);
    };
    QObject::connect(m_library.get(), &Library::scanFinished, m_libraryIndex.get(),
                     [indexLibrary] { indexLibrary(); });
    QTimer::singleShot(8000, m_libraryIndex.get(), indexLibrary);

    return true;
}

void AppContext::wireEngine(QQmlApplicationEngine &engine, Instance &instance, bool debugMode) {
    engine.addImportPath(QStringLiteral("qrc:/ui/style"));
    QObject::connect(m_translator.get(), &Translator::changed, &engine, &QQmlEngine::retranslate);
    QObject::connect(&engine, &QQmlEngine::warnings, [](const QList<QQmlError> &errors) {
        for (const auto &error : errors)
            fprintf(stderr, "%s\n", qPrintable(error.toString()));
    });

    QQmlContext *rootCtx = engine.rootContext();
    rootCtx->setContextProperty(QStringLiteral("translator"), m_translator.get());
    rootCtx->setContextProperty(QStringLiteral("theme"), m_theme.get());
    rootCtx->setContextProperty(QStringLiteral("library"), m_library.get());
    rootCtx->setContextProperty(QStringLiteral("syncBridge"), m_syncBridge.get());
    rootCtx->setContextProperty(QStringLiteral("libraryFinder"), m_libraryFinder.get());
    rootCtx->setContextProperty(QStringLiteral("libraryIndex"), m_libraryIndex.get());
    rootCtx->setContextProperty(QStringLiteral("picker"), m_picker.get());
    rootCtx->setContextProperty(QStringLiteral("reader"), m_reader.get());
    rootCtx->setContextProperty(QStringLiteral("ai"), m_ai.get());
    rootCtx->setContextProperty(QStringLiteral("narration"), m_narration.get());
    rootCtx->setContextProperty(QStringLiteral("voices"), m_voices.get());
    rootCtx->setContextProperty(QStringLiteral("download"), m_download.get());
    rootCtx->setContextProperty(QStringLiteral("bookSearch"), m_bookSearch.get());
    rootCtx->setContextProperty(QStringLiteral("marks"), m_marks.get());
    rootCtx->setContextProperty(QStringLiteral("companion"), m_companion.get());
    rootCtx->setContextProperty(QStringLiteral("cast"), m_cast.get());
    rootCtx->setContextProperty(QStringLiteral("audiobook"), m_audiobook.get());
    rootCtx->setContextProperty(QStringLiteral("illustrator"), m_illustrator.get());
    rootCtx->setContextProperty(QStringLiteral("voicePacks"), m_voicePacks.get());
    rootCtx->setContextProperty(QStringLiteral("webImporter"), m_webImporter.get());
    rootCtx->setContextProperty(QStringLiteral("opds"), m_opds.get());
    rootCtx->setContextProperty(QStringLiteral("desktop"), m_notifier.get());
    rootCtx->setContextProperty(QStringLiteral("trayIcon"), m_trayIcon.get());
    rootCtx->setContextProperty(QStringLiteral("instance"), &instance);
    rootCtx->setContextProperty(QStringLiteral("surfaceWatcher"), m_surfaceWatcher.get());
    rootCtx->setContextProperty(QStringLiteral("systemCheck"), m_systemCheck.get());
    rootCtx->setContextProperty(QStringLiteral("localSetup"), m_localSetup.get());
    rootCtx->setContextProperty(QStringLiteral("localSpeech"), m_localSpeech.get());
    rootCtx->setContextProperty(QStringLiteral("audioCache"), m_audioCache.get());
    rootCtx->setContextProperty(QStringLiteral("webProfileProvider"), m_webProfile.get());
    rootCtx->setContextProperty(QStringLiteral("debugMode"), debugMode);
    rootCtx->setContextProperty(
        QStringLiteral("settingsUrl"),
        QUrl::fromLocalFile(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) +
                            QStringLiteral("/settings.ini")));
    rootCtx->setContextProperty(QStringLiteral("executablePath"), QCoreApplication::applicationFilePath());
    rootCtx->setContextProperty(QStringLiteral("hasCoverProvider"), true);

    engine.addImageProvider(QStringLiteral("cover"), new CoverProvider);
    engine.addImageProvider(QStringLiteral("pdf"), new PdfPages);
    engine.addImageProvider(QStringLiteral("bookimg"), new ReaderImageProvider);
    engine.addImageProvider(QStringLiteral("opdscover"), new OpdsCoverProvider(m_opds.get()));

    // The desktop's media controls can ask for the window.
    QObject::connect(m_mpris.get(), &Mpris::raiseRequested, &instance, [&instance] { instance.bringBack(); });
    // New books in watched folders are picked up each time Clothbound starts.
    if (!m_library->folders().isEmpty())
        QTimer::singleShot(400, m_library.get(), &Library::rescan);
}

void AppContext::attachWindow(QQuickWindow *window, Instance &instance) {
    instance.setWindow(window);
    if (m_picker)
        m_picker->setParentWindow(window);
    if (m_surfaceWatcher && window)
        m_surfaceWatcher->attach(window);
}
