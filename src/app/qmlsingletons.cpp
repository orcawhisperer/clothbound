#include "app/qmlsingletons.h"

namespace {

const ClothboundQml::Overrides *g_testOverrides = nullptr;

template <typename T, typename Getter>
T *resolveService(T *ClothboundQml::Overrides::*overrideField, Getter ctxGetter, QQmlEngine *qmlEngine,
                  QJSEngine *jsEngine) {
    Q_UNUSED(qmlEngine);
    Q_UNUSED(jsEngine);
    T *ptr = nullptr;
    if (g_testOverrides)
        ptr = g_testOverrides->*overrideField;
    if (!ptr) {
        if (AppContext *ctx = AppContext::instance())
            ptr = (ctx->*ctxGetter)();
    }
    if (ptr)
        QJSEngine::setObjectOwnership(ptr, QJSEngine::CppOwnership);
    return ptr;
}

}  // namespace

namespace ClothboundQml {

const Overrides *testOverrides() { return g_testOverrides; }

void setTestOverrides(const Overrides *overrides) { g_testOverrides = overrides; }

ScopedOverrides::ScopedOverrides() : m_previous(g_testOverrides) {
    services.runtime = &runtime;
    g_testOverrides = &services;
}

ScopedOverrides::~ScopedOverrides() {
    if (g_testOverrides == &services)
        g_testOverrides = m_previous;
}

}  // namespace ClothboundQml

Theme *AppThemeForeign::create(QQmlEngine *q, QJSEngine *j) {
    return resolveService(&ClothboundQml::Overrides::theme, &AppContext::theme, q, j);
}

Translator *AppTranslatorForeign::create(QQmlEngine *q, QJSEngine *j) {
    return resolveService(&ClothboundQml::Overrides::translator, &AppContext::translator, q, j);
}

Library *AppLibraryForeign::create(QQmlEngine *q, QJSEngine *j) {
    return resolveService(&ClothboundQml::Overrides::library, &AppContext::library, q, j);
}

LibraryFinder *AppLibraryFinderForeign::create(QQmlEngine *q, QJSEngine *j) {
    return resolveService(&ClothboundQml::Overrides::libraryFinder, &AppContext::libraryFinder, q, j);
}

LibraryIndex *AppLibraryIndexForeign::create(QQmlEngine *q, QJSEngine *j) {
    return resolveService(&ClothboundQml::Overrides::libraryIndex, &AppContext::libraryIndex, q, j);
}

PortalFilePicker *AppPickerForeign::create(QQmlEngine *q, QJSEngine *j) {
    return resolveService(&ClothboundQml::Overrides::picker, &AppContext::picker, q, j);
}

Reader *AppReaderForeign::create(QQmlEngine *q, QJSEngine *j) {
    return resolveService(&ClothboundQml::Overrides::reader, &AppContext::reader, q, j);
}

AiServices *AppAiForeign::create(QQmlEngine *q, QJSEngine *j) {
    return resolveService(&ClothboundQml::Overrides::ai, &AppContext::ai, q, j);
}

Narration *AppNarrationForeign::create(QQmlEngine *q, QJSEngine *j) {
    return resolveService(&ClothboundQml::Overrides::narration, &AppContext::narration, q, j);
}

VoiceCatalog *AppVoicesForeign::create(QQmlEngine *q, QJSEngine *j) {
    return resolveService(&ClothboundQml::Overrides::voices, &AppContext::voices, q, j);
}

Download *AppDownloadForeign::create(QQmlEngine *q, QJSEngine *j) {
    return resolveService(&ClothboundQml::Overrides::download, &AppContext::download, q, j);
}

BookSearch *AppBookSearchForeign::create(QQmlEngine *q, QJSEngine *j) {
    return resolveService(&ClothboundQml::Overrides::bookSearch, &AppContext::bookSearch, q, j);
}

Marks *AppMarksForeign::create(QQmlEngine *q, QJSEngine *j) {
    return resolveService(&ClothboundQml::Overrides::marks, &AppContext::marks, q, j);
}

Companion *AppCompanionForeign::create(QQmlEngine *q, QJSEngine *j) {
    return resolveService(&ClothboundQml::Overrides::companion, &AppContext::companion, q, j);
}

Cast *AppCastForeign::create(QQmlEngine *q, QJSEngine *j) {
    return resolveService(&ClothboundQml::Overrides::cast, &AppContext::cast, q, j);
}

Audiobook *AppAudiobookForeign::create(QQmlEngine *q, QJSEngine *j) {
    return resolveService(&ClothboundQml::Overrides::audiobook, &AppContext::audiobook, q, j);
}

Illustrator *AppIllustratorForeign::create(QQmlEngine *q, QJSEngine *j) {
    return resolveService(&ClothboundQml::Overrides::illustrator, &AppContext::illustrator, q, j);
}

VoicePacks *AppVoicePacksForeign::create(QQmlEngine *q, QJSEngine *j) {
    return resolveService(&ClothboundQml::Overrides::voicePacks, &AppContext::voicePacks, q, j);
}

WebImporter *AppWebImporterForeign::create(QQmlEngine *q, QJSEngine *j) {
    return resolveService(&ClothboundQml::Overrides::webImporter, &AppContext::webImporter, q, j);
}

OpdsClient *AppOpdsForeign::create(QQmlEngine *q, QJSEngine *j) {
    return resolveService(&ClothboundQml::Overrides::opds, &AppContext::opds, q, j);
}

Notifier *AppDesktopForeign::create(QQmlEngine *q, QJSEngine *j) {
    return resolveService(&ClothboundQml::Overrides::desktop, &AppContext::notifier, q, j);
}

TrayIcon *AppTrayIconForeign::create(QQmlEngine *q, QJSEngine *j) {
    return resolveService(&ClothboundQml::Overrides::trayIcon, &AppContext::trayIcon, q, j);
}

Instance *AppInstanceForeign::create(QQmlEngine *q, QJSEngine *j) {
    return resolveService(&ClothboundQml::Overrides::instance, &AppContext::appInstance, q, j);
}

SurfaceWatcher *AppSurfaceWatcherForeign::create(QQmlEngine *q, QJSEngine *j) {
    return resolveService(&ClothboundQml::Overrides::surfaceWatcher, &AppContext::surfaceWatcher, q, j);
}

SystemCheck *AppSystemCheckForeign::create(QQmlEngine *q, QJSEngine *j) {
    return resolveService(&ClothboundQml::Overrides::systemCheck, &AppContext::systemCheck, q, j);
}

LocalSetup *AppLocalSetupForeign::create(QQmlEngine *q, QJSEngine *j) {
    return resolveService(&ClothboundQml::Overrides::localSetup, &AppContext::localSetup, q, j);
}

LocalSpeech *AppLocalSpeechForeign::create(QQmlEngine *q, QJSEngine *j) {
    return resolveService(&ClothboundQml::Overrides::localSpeech, &AppContext::localSpeech, q, j);
}

AudioCache *AppAudioCacheForeign::create(QQmlEngine *q, QJSEngine *j) {
    return resolveService(&ClothboundQml::Overrides::audioCache, &AppContext::audioCache, q, j);
}

LazyWebProfile *AppWebProfileForeign::create(QQmlEngine *q, QJSEngine *j) {
    return resolveService(&ClothboundQml::Overrides::webProfile, &AppContext::webProfile, q, j);
}

SyncBridge *AppSyncForeign::create(QQmlEngine *q, QJSEngine *j) {
    return resolveService(&ClothboundQml::Overrides::sync, &AppContext::syncBridge, q, j);
}

AppRuntime *AppRuntimeForeign::create(QQmlEngine *q, QJSEngine *j) {
    if (AppRuntime *ptr = resolveService(&ClothboundQml::Overrides::runtime, &AppContext::runtime, q, j))
        return ptr;
    return new AppRuntime(q);
}
