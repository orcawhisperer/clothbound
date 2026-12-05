#pragma once

#include "ai/aiservices.h"
#include "ai/booksearch.h"
#include "ai/companion.h"
#include "ai/illustrator.h"
#include "ai/localsetup.h"
#include "app/appcontext.h"
#include "app/filepicker.h"
#include "app/instance.h"
#include "app/notifier.h"
#include "app/pointerdriver.h"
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
#include "audio/narration.h"
#include "audio/voicecatalog.h"
#include "audio/voicepacks.h"
#include "formats/bookscheme.h"
#include "library/library.h"
#include "library/libraryfinder.h"
#include "library/libraryindex.h"
#include "library/librarymodel.h"
#include "library/marks.h"
#include "library/syncbridge.h"
#include "online/opdsclient.h"
#include "online/webimporter.h"
#include "reader/reader.h"

#include <QJSEngine>
#include <QQmlEngine>
#include <QtQml/qqmlregistration.h>

namespace ClothboundQml {

// Optional per-service overrides for isolated QML unit tests that construct a
// subset of C++ services on the stack without initializing a full AppContext.
struct Overrides {
    Theme *theme = nullptr;
    Translator *translator = nullptr;
    Library *library = nullptr;
    LibraryFinder *libraryFinder = nullptr;
    LibraryIndex *libraryIndex = nullptr;
    PortalFilePicker *picker = nullptr;
    Reader *reader = nullptr;
    AiServices *ai = nullptr;
    Narration *narration = nullptr;
    VoiceCatalog *voices = nullptr;
    Download *download = nullptr;
    BookSearch *bookSearch = nullptr;
    Marks *marks = nullptr;
    Companion *companion = nullptr;
    Cast *cast = nullptr;
    Audiobook *audiobook = nullptr;
    Illustrator *illustrator = nullptr;
    VoicePacks *voicePacks = nullptr;
    WebImporter *webImporter = nullptr;
    OpdsClient *opds = nullptr;
    Notifier *desktop = nullptr;
    TrayIcon *trayIcon = nullptr;
    Instance *instance = nullptr;
    SurfaceWatcher *surfaceWatcher = nullptr;
    SystemCheck *systemCheck = nullptr;
    LocalSetup *localSetup = nullptr;
    LocalSpeech *localSpeech = nullptr;
    AudioCache *audioCache = nullptr;
    LazyWebProfile *webProfile = nullptr;
    SyncBridge *sync = nullptr;
    AppRuntime *runtime = nullptr;
};

const Overrides *testOverrides();
void setTestOverrides(const Overrides *overrides);

// RAII scope binding temporary C++ service instances to `ClothboundCore`
// singletons for unit tests. Restores the previous override table on exit.
class ScopedOverrides {
public:
    Overrides services;
    AppRuntime runtime;

    ScopedOverrides();
    ~ScopedOverrides();

    ScopedOverrides(const ScopedOverrides &) = delete;
    ScopedOverrides &operator=(const ScopedOverrides &) = delete;

private:
    const Overrides *m_previous = nullptr;
};

}  // namespace ClothboundQml

// ---------------------------------------------------------------------------
// Anonymous foreign helper types so qmllint & qmlcachegen AOT resolve base
// classes and C++ object-typed properties (e.g. AppLibrary.works, AppPicker).
// ---------------------------------------------------------------------------

struct WorksModelForeign {
    Q_GADGET
    QML_FOREIGN(WorksModel)
    QML_ANONYMOUS
};

struct FilePickerForeign {
    Q_GADGET
    QML_FOREIGN(FilePicker)
    QML_ANONYMOUS
};

struct PointerDriverForeign {
    Q_GADGET
    QML_FOREIGN(PointerDriver)
    QML_ANONYMOUS
};

// ---------------------------------------------------------------------------
// Typed ClothboundCore QML singletons backed by AppContext::instance().
// Using QML_FOREIGN keeps clothbound_headless / clothbound-mcp 100% ZERO-QML.
// ---------------------------------------------------------------------------

struct AppThemeForeign {
    Q_GADGET
    QML_FOREIGN(Theme)
    QML_NAMED_ELEMENT(AppTheme)
    QML_SINGLETON
public:
    static Theme *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
};

struct AppTranslatorForeign {
    Q_GADGET
    QML_FOREIGN(Translator)
    QML_NAMED_ELEMENT(AppTranslator)
    QML_SINGLETON
public:
    static Translator *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
};

struct AppLibraryForeign {
    Q_GADGET
    QML_FOREIGN(Library)
    QML_NAMED_ELEMENT(AppLibrary)
    QML_SINGLETON
public:
    static Library *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
};

struct AppLibraryFinderForeign {
    Q_GADGET
    QML_FOREIGN(LibraryFinder)
    QML_NAMED_ELEMENT(AppLibraryFinder)
    QML_SINGLETON
public:
    static LibraryFinder *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
};

struct AppLibraryIndexForeign {
    Q_GADGET
    QML_FOREIGN(LibraryIndex)
    QML_NAMED_ELEMENT(AppLibraryIndex)
    QML_SINGLETON
public:
    static LibraryIndex *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
};

struct AppPickerForeign {
    Q_GADGET
    QML_FOREIGN(PortalFilePicker)
    QML_NAMED_ELEMENT(AppPicker)
    QML_SINGLETON
public:
    static PortalFilePicker *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
};

struct AppReaderForeign {
    Q_GADGET
    QML_FOREIGN(Reader)
    QML_NAMED_ELEMENT(AppReader)
    QML_SINGLETON
public:
    static Reader *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
};

struct AppAiForeign {
    Q_GADGET
    QML_FOREIGN(AiServices)
    QML_NAMED_ELEMENT(AppAi)
    QML_SINGLETON
public:
    static AiServices *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
};

struct AppNarrationForeign {
    Q_GADGET
    QML_FOREIGN(Narration)
    QML_NAMED_ELEMENT(AppNarration)
    QML_SINGLETON
public:
    static Narration *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
};

struct AppVoicesForeign {
    Q_GADGET
    QML_FOREIGN(VoiceCatalog)
    QML_NAMED_ELEMENT(AppVoices)
    QML_SINGLETON
public:
    static VoiceCatalog *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
};

struct AppDownloadForeign {
    Q_GADGET
    QML_FOREIGN(Download)
    QML_NAMED_ELEMENT(AppDownload)
    QML_SINGLETON
public:
    static Download *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
};

struct AppBookSearchForeign {
    Q_GADGET
    QML_FOREIGN(BookSearch)
    QML_NAMED_ELEMENT(AppBookSearch)
    QML_SINGLETON
public:
    static BookSearch *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
};

struct AppMarksForeign {
    Q_GADGET
    QML_FOREIGN(Marks)
    QML_NAMED_ELEMENT(AppMarks)
    QML_SINGLETON
public:
    static Marks *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
};

struct AppCompanionForeign {
    Q_GADGET
    QML_FOREIGN(Companion)
    QML_NAMED_ELEMENT(AppCompanion)
    QML_SINGLETON
public:
    static Companion *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
};

struct AppCastForeign {
    Q_GADGET
    QML_FOREIGN(Cast)
    QML_NAMED_ELEMENT(AppCast)
    QML_SINGLETON
public:
    static Cast *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
};

struct AppAudiobookForeign {
    Q_GADGET
    QML_FOREIGN(Audiobook)
    QML_NAMED_ELEMENT(AppAudiobook)
    QML_SINGLETON
public:
    static Audiobook *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
};

struct AppIllustratorForeign {
    Q_GADGET
    QML_FOREIGN(Illustrator)
    QML_NAMED_ELEMENT(AppIllustrator)
    QML_SINGLETON
public:
    static Illustrator *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
};

struct AppVoicePacksForeign {
    Q_GADGET
    QML_FOREIGN(VoicePacks)
    QML_NAMED_ELEMENT(AppVoicePacks)
    QML_SINGLETON
public:
    static VoicePacks *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
};

struct AppWebImporterForeign {
    Q_GADGET
    QML_FOREIGN(WebImporter)
    QML_NAMED_ELEMENT(AppWebImporter)
    QML_SINGLETON
public:
    static WebImporter *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
};

struct AppOpdsForeign {
    Q_GADGET
    QML_FOREIGN(OpdsClient)
    QML_NAMED_ELEMENT(AppOpds)
    QML_SINGLETON
public:
    static OpdsClient *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
};

struct AppDesktopForeign {
    Q_GADGET
    QML_FOREIGN(Notifier)
    QML_NAMED_ELEMENT(AppDesktop)
    QML_SINGLETON
public:
    static Notifier *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
};

struct AppTrayIconForeign {
    Q_GADGET
    QML_FOREIGN(TrayIcon)
    QML_NAMED_ELEMENT(AppTrayIcon)
    QML_SINGLETON
public:
    static TrayIcon *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
};

struct AppInstanceForeign {
    Q_GADGET
    QML_FOREIGN(Instance)
    QML_NAMED_ELEMENT(AppInstance)
    QML_SINGLETON
public:
    static Instance *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
};

struct AppSurfaceWatcherForeign {
    Q_GADGET
    QML_FOREIGN(SurfaceWatcher)
    QML_NAMED_ELEMENT(AppSurfaceWatcher)
    QML_SINGLETON
public:
    static SurfaceWatcher *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
};

struct AppSystemCheckForeign {
    Q_GADGET
    QML_FOREIGN(SystemCheck)
    QML_NAMED_ELEMENT(AppSystemCheck)
    QML_SINGLETON
public:
    static SystemCheck *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
};

struct AppLocalSetupForeign {
    Q_GADGET
    QML_FOREIGN(LocalSetup)
    QML_NAMED_ELEMENT(AppLocalSetup)
    QML_SINGLETON
public:
    static LocalSetup *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
};

struct AppLocalSpeechForeign {
    Q_GADGET
    QML_FOREIGN(LocalSpeech)
    QML_NAMED_ELEMENT(AppLocalSpeech)
    QML_SINGLETON
public:
    static LocalSpeech *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
};

struct AppAudioCacheForeign {
    Q_GADGET
    QML_FOREIGN(AudioCache)
    QML_NAMED_ELEMENT(AppAudioCache)
    QML_SINGLETON
public:
    static AudioCache *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
};

struct AppWebProfileForeign {
    Q_GADGET
    QML_FOREIGN(LazyWebProfile)
    QML_NAMED_ELEMENT(AppWebProfile)
    QML_SINGLETON
public:
    static LazyWebProfile *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
};

struct AppSyncForeign {
    Q_GADGET
    QML_FOREIGN(SyncBridge)
    QML_NAMED_ELEMENT(AppSync)
    QML_SINGLETON
public:
    static SyncBridge *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
};

struct AppRuntimeForeign {
    Q_GADGET
    QML_FOREIGN(AppRuntime)
    QML_NAMED_ELEMENT(AppRuntime)
    QML_SINGLETON
public:
    static AppRuntime *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
};
