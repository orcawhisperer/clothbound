// Clothbound — a calm, local-first EPUB and PDF reader for Linux:
// your books in one library, and a clean page to read them on.

#include "app/appcontext.h"
#include "app/cli.h"
#include "app/instance.h"
#include "app/migration.h"
#include "app/notifier.h"
#include "app/pointerdriver.h"
#include "app/surfacewatcher.h"
#include "library/library.h"
#include "mcp/mcpserver.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QIcon>
#include <QLoggingCategory>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlExpression>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QSettings>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QVariant>
#include <QWebEngineUrlScheme>
#include <QtWebEngineQuick/qtwebenginequickglobal.h>
#include <cstdio>
#include <memory>

// Qt's own words in text fields' right-click menus, which reach the
// Translator because it ignores the context.
[[maybe_unused]] static const char *const qtStrings[] = {QT_TR_NOOP("Cut"), QT_TR_NOOP("Copy"), QT_TR_NOOP("Paste"),
                                                         QT_TR_NOOP("Select All")};

static bool debugEnabled() {
    return qEnvironmentVariableIsSet("CLOTHBOUND_DEBUG") || qEnvironmentVariableIsSet("DOGEAR_DEBUG");
}

static bool profileEnabled() {
    return qEnvironmentVariableIntValue("CLOTHBOUND_PROFILE") > 0;
}

struct StartupProfiler {
    bool enabled = false;
    QElapsedTimer timer;
    qint64 lastNs = 0;

    explicit StartupProfiler(bool on) : enabled(on) {
        if (enabled)
            timer.start();
    }

    void mark(const char *phase) {
        if (!enabled)
            return;
        const qint64 nowNs = timer.nsecsElapsed();
        const double elapsedMs = double(nowNs) / 1e6;
        const double deltaMs = double(nowNs - lastNs) / 1e6;
        lastNs = nowNs;
        fprintf(stderr, "PROFILE phase=%s elapsed_ms=%.2f delta_ms=%.2f\n", phase, elapsedMs, deltaMs);
        fflush(stderr);
    }

    static double readProcStatusMiB(const char *field) {
        QFile f(QStringLiteral("/proc/self/status"));
        if (!f.open(QIODevice::ReadOnly))
            return -1.0;
        const QByteArray prefix(field);
        const QList<QByteArray> lines = f.readAll().split('\n');
        for (const QByteArray &line : lines) {
            if (line.startsWith(prefix)) {
                const QList<QByteArray> parts = line.simplified().split(' ');
                if (parts.size() >= 2)
                    return parts[1].toDouble() / 1024.0;
            }
        }
        return -1.0;
    }
};

// Book pages and the reading surface are served from one origin, so the
// surface can lay out and annotate the chapter documents it shows.
static void registerBookScheme() {
    QWebEngineUrlScheme scheme("clothbound");
    scheme.setSyntax(QWebEngineUrlScheme::Syntax::Host);
    scheme.setFlags(QWebEngineUrlScheme::SecureScheme | QWebEngineUrlScheme::CorsEnabled |
                    QWebEngineUrlScheme::FetchApiAllowed);
    QWebEngineUrlScheme::registerScheme(scheme);
}

static void configureParser(QCommandLineParser &args, QCommandLineOption &runOption, QCommandLineOption &delayOption,
                            QCommandLineOption &stepOption) {
    args.setApplicationDescription(QStringLiteral("A calm, local-first EPUB and PDF reader for Linux.\n\n") +
                                   cliSummary());
    args.addHelpOption();
    args.addVersionOption();
    args.addPositionalArgument(QStringLiteral("book"), QStringLiteral("One or more EPUB or PDF books to open"),
                               QStringLiteral("[book...]"));
    args.addOption({QStringLiteral("screenshot"), QStringLiteral("Save a screenshot of the window and exit"),
                    QStringLiteral("file")});
    // For tests and the README: QML run in the window, step by step, before
    // the screenshot is taken.
    for (auto *option : {&runOption, &delayOption, &stepOption}) {
        option->setFlags(QCommandLineOption::HiddenFromHelp);
        args.addOption(*option);
    }
}

int main(int argc, char *argv[]) {
    // Clothbound themes itself; Qt's gtk3 platform theme only adds a GTK
    // use-after-free when the desktop theme changes under a running app.
    qputenv("QT_QPA_PLATFORMTHEME", "generic");

    const bool command = argc > 1 && isCliCommand(QString::fromLocal8Bit(argv[1]));
    if (argc > 1 && QString::fromLocal8Bit(argv[1]) == QLatin1String("mcp"))
        McpServer::installStderrMessageHandler();
    bool infoFlag = false;
    bool scriptedFlag = false;
    QStringList rawArgs;
    rawArgs.reserve(argc);
    for (int i = 0; i < argc; ++i) {
        const QByteArray argument(argv[i]);
        rawArgs.append(QString::fromLocal8Bit(argument));
        if (i == 0)
            continue;
        if (argument == "--help" || argument == "-h" || argument == "--version" || argument == "-v" ||
            argument == "--help-all") {
            infoFlag = true;
        } else if (argument == "--screenshot" || argument.startsWith("--screenshot=") || argument == "--run" ||
                   argument.startsWith("--run=")) {
            scriptedFlag = true;
        }
    }

    // Fast path 1: pure non-GUI CLI subcommands and --help/--version run on a
    // lightweight QCoreApplication and exit without touching QPA or Chromium.
    if (command || infoFlag) {
        QCoreApplication core(argc, argv);
        core.setApplicationName(QStringLiteral("clothbound"));
        core.setOrganizationDomain(QStringLiteral("clothbound.app"));
        core.setApplicationVersion(CLOTHBOUND_VERSION);
        if (command) {
            Migration::runIfNeeded();
            registerMcpRunner(&McpServer::runStdio);
            return runCli(core.arguments());
        }

        QCommandLineParser infoArgs;
        QCommandLineOption infoRun(QStringLiteral("run"),
                                   QStringLiteral("Evaluate a QML expression in the window (repeatable)"),
                                   QStringLiteral("expression"));
        QCommandLineOption infoDelay(QStringLiteral("delay"), QStringLiteral("Milliseconds before the first --run step"),
                                     QStringLiteral("ms"), QStringLiteral("1500"));
        QCommandLineOption infoStep(QStringLiteral("step"), QStringLiteral("Milliseconds between --run steps"),
                                    QStringLiteral("ms"), QStringLiteral("700"));
        configureParser(infoArgs, infoRun, infoDelay, infoStep);
        QStringList argsList = core.arguments();
        if (argsList.value(1) == QLatin1String("open"))
            argsList.removeAt(1);
        infoArgs.process(argsList);
        return 0;
    }

    // Fast path 2: warm single-instance D-Bus handoff BEFORE initializing
    // QtWebEngineQuick or QGuiApplication. Note: we intentionally do NOT create
    // and destroy a temporary QCoreApplication here, because ~QCoreApplication
    // shuts down Qt's QDBusConnectionManager post-routine and would stop a
    // subsequent QGuiApplication from receiving D-Bus calls.
    if (!scriptedFlag) {
        QCoreApplication::setApplicationName(QStringLiteral("clothbound"));
        QCoreApplication::setOrganizationDomain(QStringLiteral("clothbound.app"));
        QCoreApplication::setApplicationVersion(CLOTHBOUND_VERSION);
        QCommandLineParser preArgs;
        QCommandLineOption preRun(QStringLiteral("run"),
                                  QStringLiteral("Evaluate a QML expression in the window (repeatable)"),
                                  QStringLiteral("expression"));
        QCommandLineOption preDelay(QStringLiteral("delay"), QStringLiteral("Milliseconds before the first --run step"),
                                    QStringLiteral("ms"), QStringLiteral("1500"));
        QCommandLineOption preStep(QStringLiteral("step"), QStringLiteral("Milliseconds between --run steps"),
                                   QStringLiteral("ms"), QStringLiteral("700"));
        configureParser(preArgs, preRun, preDelay, preStep);

        QStringList preArguments = rawArgs;
        if (preArguments.value(1) == QLatin1String("open"))
            preArguments.removeAt(1);
        if (preArgs.parse(preArguments) && !preArgs.isSet(preRun) && !preArgs.isSet(QStringLiteral("screenshot"))) {
            QStringList handoffBooks;
            for (const QString &arg : preArgs.positionalArguments())
                handoffBooks.append(normalizeBookArg(arg));
            if (Instance::passBatchToRunning(handoffBooks))
                return 0;
        } else if (!preArgs.errorText().isEmpty()) {
            // Invalid CLI option: fail fast without launching QtWebEngine.
            QCoreApplication core(argc, argv);
            core.setApplicationName(QStringLiteral("clothbound"));
            core.setOrganizationDomain(QStringLiteral("clothbound.app"));
            core.setApplicationVersion(CLOTHBOUND_VERSION);
            preArgs.process(preArguments);
        }
    }

    if (!qEnvironmentVariableIsSet("QT_LOGGING_RULES"))
        QLoggingCategory::setFilterRules(QStringLiteral("qt.pdf.bookmarks.warning=false"));

    StartupProfiler prof(profileEnabled());

    // GUI launch (or --screenshot / --run): Qt requires QtWebEngineQuick to be
    // initialized before QGuiApplication is constructed. Keep occluded-workspace
    // surfaces alive in Chromium so returning from another Hyprland workspace
    // doesn't find an evicted Viz surface; explicit tray hides still freeze via
    // WebEngineView.lifecycleState.
    registerBookScheme();
    SurfaceWatcher::applyChromiumFlags();
    QtWebEngineQuick::initialize();
    prof.mark("webengine_init");

    QGuiApplication app(argc, argv);
    // The window can hide while a book is read aloud; Clothbound quits itself
    // when it's closed otherwise, or the reading ends.
    app.setQuitOnLastWindowClosed(false);
    app.setApplicationName(QStringLiteral("clothbound"));
    app.setOrganizationDomain(QStringLiteral("clothbound.app"));
    app.setApplicationVersion(CLOTHBOUND_VERSION);
    Migration::runIfNeeded();
    // Inside Flatpak, match the reverse-DNS Flatpak ID (app.clothbound.Reader)
    // so Wayland app_id, portals, and desktop icons resolve cleanly; on native
    // installs, keep clothbound.desktop for existing launchers and window rules.
    const QString flatpakId = qEnvironmentVariable("FLATPAK_ID").trimmed();
    const QString desktopId = flatpakId.isEmpty() ? QStringLiteral("clothbound") : flatpakId;
    app.setDesktopFileName(desktopId);
    // The name people see, in the bar's tray among others.
    app.setApplicationDisplayName(QStringLiteral("Clothbound"));
    app.setWindowIcon(flatpakId.isEmpty()
                          ? QIcon::fromTheme(QStringLiteral("clothbound"))
                          : QIcon::fromTheme(flatpakId, QIcon::fromTheme(QStringLiteral("clothbound"))));
    prof.mark("qguiapp");

    QCommandLineParser args;
    QCommandLineOption runOption("run", "Evaluate a QML expression in the window (repeatable)", "expression");
    QCommandLineOption delayOption("delay", "Milliseconds before the first --run step", "ms", "1500");
    QCommandLineOption stepOption("step", "Milliseconds between --run steps", "ms", "700");
    configureParser(args, runOption, delayOption, stepOption);
    QStringList arguments = app.arguments();
    if (arguments.value(1) == "open")
        arguments.removeAt(1);
    args.process(arguments);

    // One Clothbound per library: of two opened at once, the one that doesn't get
    // the name hands over. Scripted runs (--run, --screenshot) never claim the
    // name or hand over.
    const bool scripted = args.isSet(runOption) || args.isSet("screenshot");
    QStringList bookFiles;
    for (const QString &arg : args.positionalArguments())
        bookFiles.append(normalizeBookArg(arg));
    Instance instance;
    if (!scripted && !instance.claim()) {
        if (Instance::passBatchToRunning(bookFiles))
            return 0;
        // Another instance holds the lock (possibly still starting up before
        // registering on D-Bus). Retry handoff briefly, then exit rather than
        // starting a second GUI against the same SQLite/audio stores.
        for (int attempt = 0; attempt < 10; ++attempt) {
            QThread::msleep(100);
            if (Instance::passBatchToRunning(bookFiles))
                return 0;
        }
        fprintf(stderr, "Another Clothbound instance is already running for this library.\n");
        return 1;
    }

    const QSettings appearance(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) +
                                   QStringLiteral("/settings.ini"),
                               QSettings::IniFormat);

    // Declared BEFORE QQmlApplicationEngine so every service in AppContext
    // (including OpdsClient backing OpdsCoverProvider) strictly outlives QML
    // engine teardown in reverse stack destruction order.
    AppContext ctx;
    if (!ctx.initialize(app, appearance, [&prof](const char *phase) { prof.mark(phase); })) {
        fprintf(stderr, "The library can't be opened: %s\n", qPrintable(ctx.errorString()));
        return 1;
    }

    QQmlApplicationEngine engine;
    ctx.wireEngine(engine, instance, debugEnabled());
    engine.load(QUrl("qrc:/ui/Main.qml"));
    prof.mark("qml_engine_load");
    if (engine.rootObjects().isEmpty())
        return 1;

    QObject *root = engine.rootObjects().first();

    // Shared incoming-argument handler for both cold start and warm D-Bus
    // single-instance handoff. Validated clothbound://add?url=... links are
    // routed to confirmDeepLinkAdd in QML (never silently imported).
    auto handleIncomingItems = [&ctx, root](const QStringList &items) {
        Library *library = ctx.library();
        Notifier *notifier = ctx.notifier();
        int bookToOpen = 0;
        QStringList errors;
        QStringList deepLinks;
        for (const QString &raw : items) {
            const QString item = normalizeBookArg(raw);
            if (item.isEmpty())
                continue;
            if (isDeepLinkArg(item)) {
                QString decodedUrl;
                QString linkErr;
                if (parseDeepLinkAddUrl(item, &decodedUrl, &linkErr)) {
                    deepLinks.append(decodedUrl);
                } else {
                    fprintf(stderr, "Rejected deep link: %s\n", qPrintable(linkErr));
                    errors.append(linkErr);
                }
                continue;
            }
            const int id = library->addBookFile(item);
            if (id) {
                if (!bookToOpen)
                    bookToOpen = id;
            } else {
                fprintf(stderr, "%s\n", qPrintable(library->errorString()));
                errors.append(library->errorString());
            }
        }
        if (bookToOpen)
            QMetaObject::invokeMethod(root, "openBook", Q_ARG(QVariant, bookToOpen));
        for (const QString &decodedUrl : std::as_const(deepLinks))
            QMetaObject::invokeMethod(root, "confirmDeepLinkAdd", Q_ARG(QVariant, decodedUrl));
        if (!errors.isEmpty())
            notifier->notify(QObject::tr("Clothbound can't open this book"), errors.first());
    };

    // Defer CLI book imports / deep links until the event loop is running so
    // incoming D-Bus single-instance handoffs are serviced immediately.
    if (!bookFiles.isEmpty())
        QTimer::singleShot(0, root, [handleIncomingItems, bookFiles] { handleIncomingItems(bookFiles); });

    // Opened again: the window comes back (Instance), and any books or
    // validated deep links passed to the second launch are handled identically.
    QObject::connect(&instance, &Instance::activated, root, [handleIncomingItems](const QString &book) {
        if (!book.isEmpty())
            handleIncomingItems({book});
    });
    QObject::connect(&instance, &Instance::activatedBatch, root, [handleIncomingItems](const QStringList &books) {
        if (!books.isEmpty())
            handleIncomingItems(books);
    });

    // Attach window to Instance, PortalFilePicker (parent_window), and
    // SurfaceWatcher (exposure, scene-graph rebuilds, Hyprland workspace return).
    if (auto *window = qobject_cast<QQuickWindow *>(root)) {
        ctx.attachWindow(window, instance);
        if (prof.enabled) {
            auto firstFrameConn = std::make_shared<QMetaObject::Connection>();
            *firstFrameConn = QObject::connect(
                window, &QQuickWindow::frameSwapped, window,
                [window, &prof, &app, firstFrameConn]() {
                    QObject::disconnect(*firstFrameConn);
                    const auto api = window->rendererInterface()
                                         ? window->rendererInterface()->graphicsApi()
                                         : QSGRendererInterface::Unknown;
                    const char *apiName =
                        api == QSGRendererInterface::OpenGL     ? "OpenGL"
                        : api == QSGRendererInterface::Vulkan   ? "Vulkan"
                        : api == QSGRendererInterface::Software ? "Software"
                                                                : "Other";
                    // Emit metrics on the GUI thread right after the first frame swap.
                    QMetaObject::invokeMethod(
                        window,
                        [window, &prof, &app, apiName]() {
                            prof.mark("first_frame");
                            const qsizetype qmlObjects = window->findChildren<QObject *>().size();
                            const qsizetype qmlItems = window->findChildren<QQuickItem *>().size();
                            const double rssMiB = StartupProfiler::readProcStatusMiB("VmRSS:");
                            const double hwmMiB = StartupProfiler::readProcStatusMiB("VmHWM:");
                            fprintf(stderr,
                                    "PROFILE metrics qml_objects=%lld qml_items=%lld rss_mib=%.2f hwm_mib=%.2f "
                                    "gfx_api=%s platform=%s a11y_always=%s\n",
                                    static_cast<long long>(qmlObjects), static_cast<long long>(qmlItems), rssMiB, hwmMiB,
                                    apiName, qPrintable(QGuiApplication::platformName()),
                                    qEnvironmentVariable("QT_LINUX_ACCESSIBILITY_ALWAYS_ON").toUtf8().constData());
                            fflush(stderr);
                            if (qEnvironmentVariableIntValue("CLOTHBOUND_PROFILE_EXIT_AFTER_FRAME") > 0) {
                                const int settleMs = qMax(0, qEnvironmentVariableIntValue("CLOTHBOUND_PROFILE_SETTLE_MS"));
                                if (settleMs > 0) {
                                    QTimer::singleShot(settleMs, &app, [window, &app]() {
                                        const qsizetype settledObjects = window->findChildren<QObject *>().size();
                                        const qsizetype settledItems = window->findChildren<QQuickItem *>().size();
                                        const double settledRss = StartupProfiler::readProcStatusMiB("VmRSS:");
                                        const double settledHwm = StartupProfiler::readProcStatusMiB("VmHWM:");
                                        fprintf(stderr,
                                                "PROFILE settled qml_objects=%lld qml_items=%lld rss_mib=%.2f hwm_mib=%.2f\n",
                                                static_cast<long long>(settledObjects),
                                                static_cast<long long>(settledItems), settledRss, settledHwm);
                                        fflush(stderr);
                                        app.exit(0);
                                    });
                                } else {
                                    app.exit(0);
                                }
                            } else {
                                // Interactive profile mode: log animation frame gaps and GUI-thread stalls.
                                struct FrameProbe {
                                    QElapsedTimer swapTimer;
                                    QElapsedTimer logThrottle;
                                    bool haveSwap = false;
                                };
                                auto probe = std::make_shared<FrameProbe>();
                                probe->logThrottle.start();
                                QObject::connect(
                                    window, &QQuickWindow::frameSwapped, window,
                                    [probe]() {
                                        if (probe->haveSwap) {
                                            const double dtMs = double(probe->swapTimer.nsecsElapsed()) / 1e6;
                                            if (dtMs > 30.0 && dtMs < 1500.0 && probe->logThrottle.elapsed() >= 150) {
                                                probe->logThrottle.restart();
                                                fprintf(stderr, "PROFILE frame_jank dt_ms=%.1f\n", dtMs);
                                                fflush(stderr);
                                            }
                                        }
                                        probe->swapTimer.restart();
                                        probe->haveSwap = true;
                                    },
                                    Qt::DirectConnection);
                                auto guiClock = std::make_shared<QElapsedTimer>();
                                guiClock->start();
                                auto *guiProbe = new QTimer(window);
                                guiProbe->setInterval(20);
                                QObject::connect(guiProbe, &QTimer::timeout, window, [guiClock]() {
                                    const double dtMs = double(guiClock->nsecsElapsed()) / 1e6;
                                    guiClock->restart();
                                    if (dtMs > 45.0) {
                                        fprintf(stderr, "PROFILE gui_stall dt_ms=%.1f\n", dtMs);
                                        fflush(stderr);
                                    }
                                });
                                guiProbe->start();
                            }
                        },
                        Qt::QueuedConnection);
                },
                Qt::DirectConnection);
        }
        // While debugging, expose a pointer driver via AppRuntime.pointer for --run.
        if (debugEnabled() && ctx.runtime())
            ctx.runtime()->setPointer(new PointerDriver(window, &app));
    }

    const QStringList steps = args.values(runOption);
    if (!steps.isEmpty() || args.isSet("screenshot")) {
        const int delay = args.value(delayOption).toInt(), step = args.value(stepOption).toInt();
        for (int i = 0; i < steps.size(); ++i)
            QTimer::singleShot(delay + i * step, root, [root, code = steps[i]] {
                QQmlExpression expression(qmlContext(root), root, code);
                expression.evaluate();
                if (expression.hasError())
                    fprintf(stderr, "--run %s: %s\n", qPrintable(code), qPrintable(expression.error().toString()));
            });
        if (args.isSet("screenshot"))
            QTimer::singleShot(delay + int(steps.size()) * step + 400, &app, [&] {
                auto window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
                const bool ok = window && window->grabWindow().save(args.value("screenshot"));
                app.exit(ok ? 0 : 1);
            });
    }
    return app.exec();
}
