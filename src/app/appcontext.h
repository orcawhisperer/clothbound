#pragma once

#include <QObject>
#include <QPointer>
#include <QString>
#include <QUrl>
#include <functional>
#include <memory>

class AiServices;
class AnthropicProvider;
class AudioCache;
class Audiobook;
class BookScheme;
class BookSearch;
class Cast;
class Companion;
class Download;
class ElevenLabsProvider;
class GeminiProvider;
class Illustrator;
class Instance;
class LazyWebProfile;
class Library;
class LibraryFinder;
class LibraryIndex;
class LocalModels;
class LocalSetup;
class LocalSpeech;
class Marks;
class Mpris;
class Narration;
class Notifier;
class OfflineInterceptor;
class OpenAiCompatProvider;
class OpdsClient;
class PortalFilePicker;
class QGuiApplication;
class QQmlApplicationEngine;
class QQuickWindow;
class QSettings;
class Reader;
class SecretKeyStore;
class SurfaceWatcher;
class SyncBridge;
class SystemCheck;
class Theme;
class Translator;
class TrayIcon;
class VoiceCatalog;
class VoicePacks;
class WebImporter;

// Returns true when `arg` is a clothbound:// deep-link URI.
bool isDeepLinkArg(const QString &arg);

// Normalizes a CLI book argument: preserves clothbound:// URIs verbatim,
// converts file:// URIs to local absolute paths, and resolves relative paths.
QString normalizeBookArg(const QString &arg);

// Strictly validates a 1-click clipper deep link of the form
// `clothbound://add?url=<encoded>` whose decoded `url` is `http://`,
// `https://`, or `arxiv:<id>`. Rejects `file://`, `javascript:`, `data:`,
// `ftp:`, unknown hosts/paths, NUL/control characters, and inputs > 4096 bytes.
bool parseDeepLinkAddUrl(const QString &raw, QString *decodedUrlOut = nullptr, QString *errorOut = nullptr);

// Process runtime metadata exposed to QML via the typed `AppRuntime` singleton
// in `ClothboundCore` (replaces untyped root-context properties).
class AppRuntime : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool debugMode READ debugMode WRITE setDebugMode NOTIFY changed)
    Q_PROPERTY(QUrl settingsUrl READ settingsUrl WRITE setSettingsUrl NOTIFY changed)
    Q_PROPERTY(QString executablePath READ executablePath WRITE setExecutablePath NOTIFY changed)
    Q_PROPERTY(bool hasCoverProvider READ hasCoverProvider WRITE setHasCoverProvider NOTIFY changed)
    Q_PROPERTY(QObject *pointer READ pointer WRITE setPointer NOTIFY pointerChanged)
    Q_PROPERTY(QString version READ version WRITE setVersion NOTIFY changed)

public:
    explicit AppRuntime(QObject *parent = nullptr);

    bool debugMode() const { return m_debugMode; }
    void setDebugMode(bool on);

    QUrl settingsUrl() const { return m_settingsUrl; }
    void setSettingsUrl(const QUrl &url);

    QString executablePath() const { return m_executablePath; }
    void setExecutablePath(const QString &path);

    bool hasCoverProvider() const { return m_hasCoverProvider; }
    void setHasCoverProvider(bool has);

    QObject *pointer() const { return m_pointer.data(); }
    void setPointer(QObject *pointer);

    QString version() const { return m_version; }
    void setVersion(const QString &version);

signals:
    void changed();
    void pointerChanged();

private:
    bool m_debugMode = false;
    QUrl m_settingsUrl;
    QString m_executablePath;
    bool m_hasCoverProvider = false;
    QPointer<QObject> m_pointer;
    QString m_version;
};

// RAII composition root owning Clothbound's desktop service graph in compiler-
// enforced reverse destruction order. Declared before QQmlApplicationEngine in
// main() so every service strictly outlives QML teardown and image providers.
class AppContext {
public:
    AppContext();
    ~AppContext();

    AppContext(const AppContext &) = delete;
    AppContext &operator=(const AppContext &) = delete;

    // Active process-wide AppContext (null when no GUI context is constructed).
    static AppContext *instance();
    // Optional test override so unit tests can bind a temporary AppContext cleanly.
    static void setTestInstance(AppContext *context);

    bool initialize(QGuiApplication &app, const QSettings &appearance,
                    std::function<void(const char *)> markPhase = {});
    void wireEngine(QQmlApplicationEngine &engine, Instance &instance, bool debugMode);
    void attachWindow(QQuickWindow *window, Instance &instance);

    QString errorString() const { return m_error; }

    AppRuntime *runtime() const { return m_runtime.get(); }
    Instance *appInstance() const { return m_instance; }
    void setAppInstance(Instance *instance) { m_instance = instance; }
    Translator *translator() const { return m_translator.get(); }
    Theme *theme() const { return m_theme.get(); }
    Library *library() const { return m_library.get(); }
    PortalFilePicker *picker() const { return m_picker.get(); }
    BookScheme *bookScheme() const { return m_bookScheme.get(); }
    LazyWebProfile *webProfile() const { return m_webProfile.get(); }
    Reader *reader() const { return m_reader.get(); }
    AiServices *ai() const { return m_ai.get(); }
    VoicePacks *voicePacks() const { return m_voicePacks.get(); }
    LocalSpeech *localSpeech() const { return m_localSpeech.get(); }
    AudioCache *audioCache() const { return m_audioCache.get(); }
    SystemCheck *systemCheck() const { return m_systemCheck.get(); }
    LocalSetup *localSetup() const { return m_localSetup.get(); }
    VoiceCatalog *voices() const { return m_voices.get(); }
    Cast *cast() const { return m_cast.get(); }
    Narration *narration() const { return m_narration.get(); }
    Mpris *mpris() const { return m_mpris.get(); }
    Download *download() const { return m_download.get(); }
    Audiobook *audiobook() const { return m_audiobook.get(); }
    BookSearch *bookSearch() const { return m_bookSearch.get(); }
    Marks *marks() const { return m_marks.get(); }
    Companion *companion() const { return m_companion.get(); }
    Illustrator *illustrator() const { return m_illustrator.get(); }
    WebImporter *webImporter() const { return m_webImporter.get(); }
    OpdsClient *opds() const { return m_opds.get(); }
    SyncBridge *syncBridge() const { return m_syncBridge.get(); }
    LibraryFinder *libraryFinder() const { return m_libraryFinder.get(); }
    LibraryIndex *libraryIndex() const { return m_libraryIndex.get(); }
    Notifier *notifier() const { return m_notifier.get(); }
    TrayIcon *trayIcon() const { return m_trayIcon.get(); }
    SurfaceWatcher *surfaceWatcher() const { return m_surfaceWatcher.get(); }

private:
    QString m_error;

    // -------------------------------------------------------------------------
    // Ownership & reverse destruction order (bottom members destroyed first):
    // -------------------------------------------------------------------------

    // Tier 0: Runtime metadata, shell i18n, theme, primary SQLite store, and portal picker.
    // Translator outlives everything calling tr(); Library outlives every
    // service sharing its SQLite connection name or BookRecord store.
    std::unique_ptr<AppRuntime> m_runtime;
    Instance *m_instance = nullptr;
    std::unique_ptr<Translator> m_translator;
    std::unique_ptr<Theme> m_theme;
    std::unique_ptr<Library> m_library;
    std::unique_ptr<PortalFilePicker> m_picker;

    // Tier 1: WebEngine custom book scheme, offline interceptor, and Reader.
    std::unique_ptr<BookScheme> m_bookScheme;
    std::unique_ptr<OfflineInterceptor> m_offline;
    std::unique_ptr<LazyWebProfile> m_webProfile;
    std::unique_ptr<Reader> m_reader;

    // Tier 2: Keyring, AI providers, local models, offline TTS, and AiServices.
    // SecretKeyStore outlives AiServices and OpdsClient; all cloud/local
    // providers outlive AiServices (which holds non-owning pointers to them).
    std::unique_ptr<SecretKeyStore> m_keys;
    std::unique_ptr<GeminiProvider> m_gemini;
    std::unique_ptr<OpenAiCompatProvider> m_openai;
    std::unique_ptr<OpenAiCompatProvider> m_openrouter;
    std::unique_ptr<AnthropicProvider> m_anthropic;
    std::unique_ptr<ElevenLabsProvider> m_elevenlabs;
    std::unique_ptr<LocalModels> m_localModels;
    std::unique_ptr<VoicePacks> m_voicePacks;
    std::unique_ptr<LocalSpeech> m_localSpeech;
    std::unique_ptr<AiServices> m_ai;

    // Tier 3: Audio cache, hardware checks, voice catalog, and narration stack.
    // Cast outlives Narration and Download; Narration outlives Mpris and
    // Download; Download outlives Audiobook.
    std::unique_ptr<AudioCache> m_audioCache;
    std::unique_ptr<SystemCheck> m_systemCheck;
    std::unique_ptr<LocalSetup> m_localSetup;
    std::unique_ptr<VoiceCatalog> m_voices;
    std::unique_ptr<Cast> m_cast;
    std::unique_ptr<Narration> m_narration;
    std::unique_ptr<Mpris> m_mpris;
    std::unique_ptr<Download> m_download;
    std::unique_ptr<Audiobook> m_audiobook;

    // Tier 4: Reader companions, search, marks, online importers, and sync.
    // OpdsClient outlives QQmlApplicationEngine's OpdsCoverProvider.
    std::unique_ptr<BookSearch> m_bookSearch;
    std::unique_ptr<Marks> m_marks;
    std::unique_ptr<Companion> m_companion;
    std::unique_ptr<Illustrator> m_illustrator;
    std::unique_ptr<WebImporter> m_webImporter;
    std::unique_ptr<OpdsClient> m_opds;
    std::unique_ptr<SyncBridge> m_syncBridge;
    std::unique_ptr<LibraryFinder> m_libraryFinder;
    std::unique_ptr<LibraryIndex> m_libraryIndex;

    // Tier 5: Desktop shell helpers (destroyed before Translator).
    std::unique_ptr<Notifier> m_notifier;
    std::unique_ptr<TrayIcon> m_trayIcon;
    std::unique_ptr<SurfaceWatcher> m_surfaceWatcher;
};
