#include "ai/localsetup.h"

#include "ai/aiservices.h"
#include "ai/localmodels.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QNetworkReply>
#include <QProcess>
#include <QStandardPaths>
#include <QThreadPool>
#include <QUrl>

#include <memory>

namespace {
const QString ollama = QStringLiteral("http://127.0.0.1:11434");
constexpr qsizetype kMaxSetupJsonBytes = 1024 * 1024;
constexpr qsizetype kMaxPullLineBytes = 256 * 1024;
constexpr int kMaxPullLayers = 256;

bool detectFlatpak() {
    return QFileInfo::exists(QStringLiteral("/.flatpak-info")) || !qEnvironmentVariableIsEmpty("FLATPAK_ID");
}

QMutex &defaultProbeMutex() {
    static QMutex mutex;
    return mutex;
}

std::function<LocalHardwareInfo()> &defaultProbeStorage() {
    static std::function<LocalHardwareInfo()> fn;
    return fn;
}

std::function<LocalHardwareInfo()> currentDefaultProbe() {
    QMutexLocker lock(&defaultProbeMutex());
    return defaultProbeStorage();
}

QString titleOf(const QString &model) {
    static const QHash<QString, QString> titles{{QStringLiteral("qwen3.5:2b"), QStringLiteral("Qwen3.5 2B")},
                                                {QStringLiteral("qwen3.5:4b"), QStringLiteral("Qwen3.5 4B")},
                                                {QStringLiteral("qwen3.5:9b"), QStringLiteral("Qwen3.5 9B")},
                                                {QStringLiteral("qwen3-embedding:0.6b"), QStringLiteral("Qwen3-Embedding 0.6B")}};
    return titles.value(model, model);
}
}  // namespace

LocalSetup::LocalSetup(AiServices *ai, QObject *parent) : LocalSetup(ai, nullptr, parent) {}

LocalSetup::LocalSetup(AiServices *ai, LocalHardwareProbe *probe, QObject *parent)
    : QObject(parent), m_ai(ai), m_probe(probe), m_inFlatpak(detectFlatpak()) {
    // After the terminal opens: look for Ollama every few seconds, for a while.
    m_poll.setInterval(3000);
    connect(&m_poll, &QTimer::timeout, this, [this] {
        if (++m_polls > 200) {
            m_poll.stop();
            m_waiting = false;
            emit changed();
            return;
        }
        this->probe();
    });
}

LocalSetup::~LocalSetup() {
    ++m_pullGen;
    m_poll.stop();
    m_waiting = false;
    m_pulling = false;
    if (m_reply) {
        m_reply->disconnect(this);
        m_reply->abort();
    }
}

void LocalSetup::setHardwareProbe(LocalHardwareProbe *probe) {
    m_probe = probe;
    m_inspected = false;
}

void LocalSetup::setDefaultHardwareProbe(std::function<LocalHardwareInfo()> probeFn) {
    QMutexLocker lock(&defaultProbeMutex());
    defaultProbeStorage() = std::move(probeFn);
}

QPair<QString, QString> LocalSetup::modelsFor(double memoryGb, double graphicsGb) {
    const QString search = QStringLiteral("qwen3-embedding:0.6b");
    if (memoryGb >= 30 || graphicsGb >= 10 || (memoryGb >= 15 && graphicsGb >= 8))
        return {QStringLiteral("qwen3.5:9b"), search};
    if (memoryGb >= 15 || graphicsGb >= 6)
        return {QStringLiteral("qwen3.5:4b"), search};
    if (memoryGb >= 7.5)
        return {QStringLiteral("qwen3.5:2b"), search};
    return {};
}

QPair<QString, QString> LocalSetup::modelsFor(const LocalHardwareInfo &machine) {
    if (machine.graphics == QLatin1String("Apple") && machine.memoryGb >= 23)
        return {QStringLiteral("qwen3.5:9b"), QStringLiteral("qwen3-embedding:0.6b")};
    return modelsFor(machine.memoryGb, machine.graphicsMemoryGb);
}

void LocalSetup::applyMachine(const LocalHardwareInfo &machine) {
    m_machine = machine;
    m_inspected = true;
    const auto [text, search] = modelsFor(machine);
    m_text = text.isEmpty() ? QVariantMap() : QVariantMap{{"model", text}, {"title", titleOf(text)}, {"bytes", m_sizes.value(text, 0)}};
    m_search = text.isEmpty() ? QVariantMap() : QVariantMap{{"model", search}, {"title", titleOf(search)}, {"bytes", m_sizes.value(search, 0)}};
    emit changed();
    // Only query Ollama's registry when setup is actually relevant, not already
    // cached, and not in strict local-only mode.
    if (!text.isEmpty() && !m_ai->hasLocal() && m_ai->preset() != QLatin1String("local")) {
        if (!m_sizes.contains(text))
            size(text, true);
        if (!m_sizes.contains(search))
            size(search, false);
    }
}

void LocalSetup::refresh() {
    // Inside Flatpak, host /usr/bin/ollama is outside the sandbox; rely on the
    // live http://127.0.0.1:11434/api/tags probe instead of findExecutable().
    m_installed = m_inFlatpak ? m_running : !QStandardPaths::findExecutable(QStringLiteral("ollama")).isEmpty();
    if (m_inspected) {
        applyMachine(m_machine);
    } else if (!m_inspecting) {
        std::function<LocalHardwareInfo()> asyncProbe;
        if (m_probe) {
            asyncProbe = m_probe->makeAsyncProbe();
            if (!asyncProbe) {
                applyMachine(m_probe->probeHardware());
                probe();
                return;
            }
        } else {
            asyncProbe = currentDefaultProbe();
        }
        if (asyncProbe) {
            m_inspecting = true;
            QPointer<LocalSetup> self(this);
            QThreadPool::globalInstance()->start([self, asyncProbe = std::move(asyncProbe)] {
                const LocalHardwareInfo machine = asyncProbe();
                if (QCoreApplication *app = QCoreApplication::instance()) {
                    QMetaObject::invokeMethod(
                        app,
                        [self, machine] {
                            if (!self)
                                return;
                            self->m_inspecting = false;
                            self->applyMachine(machine);
                        },
                        Qt::QueuedConnection);
                }
            });
        } else {
            applyMachine(LocalHardwareInfo{});
        }
    }
    probe();
}

// A model's download size, from the layers its manifest lists.
void LocalSetup::size(const QString &model, bool text) {
    const QString repo = model.section(QLatin1Char(':'), 0, 0);
    const QString tag = model.contains(QLatin1Char(':')) ? model.section(QLatin1Char(':'), 1) : QStringLiteral("latest");
    QNetworkRequest request(QUrl(QStringLiteral("https://registry.ollama.ai/v2/library/%1/manifests/%2")
                                     .arg(QString::fromLatin1(QUrl::toPercentEncoding(repo)),
                                          QString::fromLatin1(QUrl::toPercentEncoding(tag)))));
    request.setRawHeader("Accept", "application/vnd.docker.distribution.manifest.v2+json");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(8000);
    QNetworkReply *reply = m_network.get(request);
    auto body = std::make_shared<QByteArray>();
    auto overflowed = std::make_shared<bool>(false);
    connect(reply, &QNetworkReply::readyRead, this, [reply, body, overflowed] {
        if (*overflowed)
            return;
        const QByteArray chunk = reply->readAll();
        if (chunk.size() > kMaxSetupJsonBytes || body->size() > kMaxSetupJsonBytes - chunk.size()) {
            *overflowed = true;
            body->clear();
            reply->abort();
            return;
        }
        body->append(chunk);
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, text, model, body, overflowed] {
        reply->deleteLater();
        if (*overflowed || reply->error() != QNetworkReply::NoError)
            return;
        const QByteArray tail = reply->readAll();
        if (tail.size() > kMaxSetupJsonBytes || body->size() > kMaxSetupJsonBytes - tail.size())
            return;
        body->append(tail);
        qint64 bytes = 0;
        for (const QJsonValue &layer : QJsonDocument::fromJson(*body).object().value("layers").toArray())
            bytes += layer.toObject().value("size").toInteger();
        if (bytes > 0) {
            m_sizes.insert(model, bytes);
            QVariantMap &which = text ? m_text : m_search;
            if (which.value("model") == model) {
                which.insert("bytes", bytes);
                emit changed();
            }
        }
    });
}

void LocalSetup::probe() {
    QNetworkRequest request(QUrl(ollama + QStringLiteral("/api/tags")));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(1500);
    QNetworkReply *reply = m_network.get(request);
    auto body = std::make_shared<QByteArray>();
    auto overflowed = std::make_shared<bool>(false);
    connect(reply, &QNetworkReply::readyRead, this, [reply, body, overflowed] {
        if (*overflowed)
            return;
        const QByteArray chunk = reply->readAll();
        if (chunk.size() > kMaxSetupJsonBytes || body->size() > kMaxSetupJsonBytes - chunk.size()) {
            *overflowed = true;
            body->clear();
            reply->abort();
            return;
        }
        body->append(chunk);
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, body, overflowed] {
        reply->deleteLater();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        bool running = false;
        if (!*overflowed && reply->error() == QNetworkReply::NoError && status == 200) {
            const QByteArray tail = reply->readAll();
            if (tail.size() <= kMaxSetupJsonBytes && body->size() <= kMaxSetupJsonBytes - tail.size()) {
                body->append(tail);
                const QJsonObject json = QJsonDocument::fromJson(*body).object();
                running = json.contains(QStringLiteral("models"));
            }
        }
        m_installed = m_inFlatpak
                          ? running
                          : (m_installed || running || !QStandardPaths::findExecutable(QStringLiteral("ollama")).isEmpty());
        const bool shouldFind = (running && m_waiting) || (running != m_running);
        if (running && m_waiting) {
            m_waiting = false;
            m_poll.stop();
        }
        m_running = running;
        if (shouldFind)
            m_ai->findLocal();
        emit changed();
    });
}

QString LocalSetup::ollamaPackage() const {
    if (m_machine.graphics.contains(QLatin1String("NVIDIA"), Qt::CaseInsensitive))
        return QStringLiteral("ollama-cuda");
    if (m_machine.graphics.contains(QLatin1String("AMD"), Qt::CaseInsensitive) ||
        m_machine.graphics.contains(QLatin1String("Radeon"), Qt::CaseInsensitive) ||
        (m_machine.graphics.contains(QLatin1String("Intel"), Qt::CaseInsensitive) && m_machine.discreteGraphics))
        return QStringLiteral("ollama-vulkan");
    return QStringLiteral("ollama");
}

QString LocalSetup::installCommandFor(bool installed, bool inFlatpak, bool hasOmarchyPkg, bool hasPacman,
                                      const QString &pkg) {
    if (inFlatpak)
        return QStringLiteral("curl -fsSL https://ollama.com/install.sh | sh");
    if (installed)
        return QStringLiteral("sudo systemctl enable --now ollama");
    if (hasOmarchyPkg)
        return QStringLiteral("omarchy-pkg-add %1 && sudo systemctl enable --now ollama").arg(pkg);
    if (hasPacman)
        return QStringLiteral("sudo pacman -S --needed %1 && sudo systemctl enable --now ollama").arg(pkg);
    return QStringLiteral("curl -fsSL https://ollama.com/install.sh | sh");
}

bool LocalSetup::canAutoInstall() const {
    if (m_inFlatpak)
        return false;
    const bool hasOmarchyPkg = !QStandardPaths::findExecutable(QStringLiteral("omarchy-pkg-add")).isEmpty();
    const bool hasTerm =
        !QStandardPaths::findExecutable(QStringLiteral("omarchy-launch-floating-terminal-with-presentation")).isEmpty() ||
        !QStandardPaths::findExecutable(QStringLiteral("xdg-terminal-exec")).isEmpty();
    return hasTerm && (hasOmarchyPkg || m_installed);
}

QString LocalSetup::installCommand() const {
    const bool hasOmarchyPkg = !m_inFlatpak && !QStandardPaths::findExecutable(QStringLiteral("omarchy-pkg-add")).isEmpty();
    const bool hasPacman = !m_inFlatpak && !QStandardPaths::findExecutable(QStringLiteral("pacman")).isEmpty();
    return installCommandFor(m_installed, m_inFlatpak, hasOmarchyPkg, hasPacman, ollamaPackage());
}

void LocalSetup::install() {
    m_problem.clear();
    const QString command = installCommand();
    if (!canAutoInstall()) {
        m_problem = tr("Run `%1` in a terminal, start Ollama, then click Check again.").arg(command);
        emit changed();
        return;
    }
    const QString omarchy = QStandardPaths::findExecutable(QStringLiteral("omarchy-launch-floating-terminal-with-presentation"));
    const bool started = !omarchy.isEmpty()
                             ? QProcess::startDetached(omarchy, {command})
                             : QProcess::startDetached(QStringLiteral("xdg-terminal-exec"),
                                                       {QStringLiteral("bash"), QStringLiteral("-c"),
                                                        command + QStringLiteral("; read -p 'Press Enter to close'")});
    if (!started) {
        m_problem = tr("No terminal opened. Run `%1`, then click Check again.").arg(command);
        emit changed();
        return;
    }
    m_waiting = true;
    m_polls = 0;
    m_poll.start();
    emit changed();
}

void LocalSetup::download() {
    if (m_text.isEmpty() || m_pulling)
        return;
    m_pullCustom = false;
    m_customPulledModel.clear();
    pull({m_text.value("model").toString(), m_search.value("model").toString()});
}

void LocalSetup::pullModel(const QString &model) {
    const QString tag = model.trimmed();
    if (tag.isEmpty() || m_pulling)
        return;
    m_pullCustom = true;
    m_customPulledModel = tag;
    pull({tag});
}

void LocalSetup::useExisting() {
    if (m_text.isEmpty() || m_pulling)
        return;
    const QString textTag = m_text.value("model").toString();
    const QString searchTag = m_search.value("model").toString();
    QString targetUrl = ollama;
    QString embedTag;
    for (const QVariant &entry : m_ai->localServers()) {
        const QVariantMap server = entry.toMap();
        if (server.value("kind").toString() != QLatin1String("ollama"))
            continue;
        const QStringList texts = server.value("textModels").toStringList();
        const QStringList embeds = server.value("embeddingModels").toStringList();
        if (texts.contains(textTag) || server.value("url").toString() == ollama) {
            targetUrl = server.value("url").toString();
            if (embeds.contains(searchTag))
                embedTag = searchTag;
            else if (!embeds.isEmpty())
                embedTag = embeds.first();
            if (texts.contains(textTag))
                break;
        }
    }
    m_ai->useLocal(QStringLiteral("ollama"), targetUrl, textTag, embedTag);
    if (m_ai->preset() == QLatin1String("cloud"))
        m_ai->setPreset(m_ai->hasKey() ? QStringLiteral("hybrid") : QStringLiteral("local"));
    emit changed();
}

void LocalSetup::cancel() {
    ++m_pullGen;
    m_poll.stop();
    const bool wasActive = m_waiting || m_pulling;
    m_waiting = false;
    m_pulling = false;
    m_pullCustom = false;
    m_customPulledModel.clear();
    m_progress = 0;
    m_status.clear();
    if (m_reply)
        m_reply->abort();
    if (wasActive)
        emit changed();
}

void LocalSetup::pull(const QStringList &models) {
    QStringList remaining = models;
    while (!remaining.isEmpty() && remaining.first().trimmed().isEmpty())
        remaining.removeFirst();
    if (remaining.isEmpty()) {
        // Everything's here: use it, and let the work run here.
        const bool wasCustom = m_pullCustom;
        const QString pulledTag = m_customPulledModel;
        m_pulling = false;
        m_pullCustom = false;
        m_customPulledModel.clear();
        m_status.clear();
        if (wasCustom && !pulledTag.isEmpty()) {
            const bool isOllamaConfigured = m_ai->localModels() && m_ai->localModels()->isConfigured() &&
                                            m_ai->localModels()->server().kind == LocalModels::Ollama;
            const QString targetUrl = isOllamaConfigured ? m_ai->localUrl() : ollama;
            LocalModels::Server classifier;
            ServerFinder::sortModels(classifier, {pulledTag});
            QString text = isOllamaConfigured ? m_ai->localTextModel() : QString();
            QString embed = isOllamaConfigured ? m_ai->localEmbeddingModel() : QString();
            QString speech = isOllamaConfigured ? m_ai->localSpeechModel() : QString();
            if (!classifier.embeddingModels.isEmpty())
                embed = pulledTag;
            else if (!classifier.speechModels.isEmpty())
                speech = pulledTag;
            else
                text = pulledTag;
            m_ai->useLocal(QStringLiteral("ollama"), targetUrl, text, embed, speech);
        } else {
            m_ai->useLocal(QStringLiteral("ollama"), ollama, m_text.value("model").toString(), m_search.value("model").toString());
        }
        if (m_ai->preset() == QLatin1String("cloud"))
            m_ai->setPreset(m_ai->hasKey() ? QStringLiteral("hybrid") : QStringLiteral("local"));
        m_ai->findLocal();
        emit changed();
        return;
    }
    const QString model = remaining.first();
    const int gen = ++m_pullGen;
    m_pulling = true;
    m_progress = 0;
    m_problem.clear();
    m_status = tr("Downloading %1…").arg(titleOf(model));
    emit changed();
    const QString base = (m_ai->localModels() && m_ai->localModels()->isConfigured() &&
                          m_ai->localModels()->server().kind == LocalModels::Ollama)
                             ? m_ai->localUrl()
                             : ollama;
    QNetworkRequest request(QUrl(base + QStringLiteral("/api/pull")));
    request.setHeader(QNetworkRequest::ContentTypeHeader, QByteArrayLiteral("application/json"));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(120000);
    QNetworkReply *reply = m_network.post(request, QJsonDocument(QJsonObject{{"model", model}, {"stream", true}}).toJson());
    m_reply = reply;
    auto buffer = std::make_shared<QByteArray>();
    auto cursor = std::make_shared<qsizetype>(0);
    auto overflowed = std::make_shared<bool>(false);
    auto failed = std::make_shared<QString>();
    // Track per-digest layer bytes so progress advances cumulatively across layers
    // instead of resetting to 0% on every small manifest/config layer.
    auto layers = std::make_shared<QHash<QString, QPair<qint64, qint64>>>();
    const qint64 manifestBytes = m_sizes.value(model, 0);
    const auto handleLine = [this, gen, failed, layers, manifestBytes, model](const QByteArray &raw) {
        if (gen != m_pullGen || raw.isEmpty())
            return;
        const QJsonObject line = QJsonDocument::fromJson(raw).object();
        if (line.isEmpty())
            return;
        if (line.contains(QStringLiteral("error"))) {
            *failed = line.value(QStringLiteral("error")).toString();
            return;
        }
        const qint64 total = line.value(QStringLiteral("total")).toInteger();
        const qint64 done = line.value(QStringLiteral("completed")).toInteger();
        if (total > 0) {
            QString digest = line.value(QStringLiteral("digest")).toString(QStringLiteral("_layer"));
            if (!layers->contains(digest) && layers->size() >= kMaxPullLayers)
                digest = QStringLiteral("_overflow");
            auto &entry = (*layers)[digest];
            entry.first = qMax(entry.first, done);
            entry.second = qMax(entry.second, total);
            qint64 sumDone = 0, sumTotal = 0;
            for (auto it = layers->cbegin(); it != layers->cend(); ++it) {
                sumDone += it->first;
                sumTotal += it->second;
            }
            const qint64 denom = qMax(sumTotal, manifestBytes);
            if (denom > 0) {
                m_progress = qMax(m_progress, qBound(0.0, double(sumDone) / double(denom), 1.0));
                m_status = tr("Downloading %1… %2%").arg(titleOf(model)).arg(qRound(m_progress * 100));
                emit changed();
            }
        } else if (line.value(QStringLiteral("status")).toString() == QLatin1String("success")) {
            m_progress = 1.0;
            m_status = tr("Downloading %1… 100%").arg(titleOf(model));
            emit changed();
        }
    };
    const auto parseLines = [buffer, cursor, handleLine](bool flushAll) {
        while (*cursor < buffer->size()) {
            const qsizetype end = buffer->indexOf('\n', *cursor);
            if (end < 0)
                break;
            const QByteArray raw = buffer->mid(*cursor, end - *cursor).trimmed();
            *cursor = end + 1;
            handleLine(raw);
        }
        if (flushAll && *cursor < buffer->size()) {
            const QByteArray tail = buffer->mid(*cursor).trimmed();
            *cursor = buffer->size();
            if (!tail.isEmpty())
                handleLine(tail);
        }
        if (*cursor >= buffer->size()) {
            buffer->clear();
            *cursor = 0;
        } else if (*cursor >= 65536) {
            buffer->remove(0, *cursor);
            *cursor = 0;
        }
    };
    connect(reply, &QNetworkReply::readyRead, this, [this, gen, reply, buffer, cursor, overflowed, failed, parseLines] {
        if (gen != m_pullGen || *overflowed)
            return;
        const QByteArray chunk = reply->readAll();
        const qsizetype unread = buffer->size() - *cursor;
        if (chunk.size() > kMaxPullLineBytes || unread > kMaxPullLineBytes - chunk.size()) {
            *overflowed = true;
            *failed = tr("Server response exceeded line size limit.");
            buffer->clear();
            *cursor = 0;
            reply->abort();
            return;
        }
        buffer->append(chunk);
        parseLines(false);
    });
    connect(reply, &QNetworkReply::finished, this,
            [this, gen, reply, buffer, cursor, overflowed, failed, remaining, parseLines] {
        reply->deleteLater();
        if (gen != m_pullGen)
            return;
        if (!*overflowed) {
            const QByteArray tail = reply->readAll();
            const qsizetype unread = buffer->size() - *cursor;
            if (tail.size() > kMaxPullLineBytes || unread > kMaxPullLineBytes - tail.size()) {
                *overflowed = true;
                *failed = tr("Server response exceeded line size limit.");
            } else {
                buffer->append(tail);
                parseLines(true);
            }
        }
        if (*overflowed || reply->error() != QNetworkReply::NoError || !failed->isEmpty()) {
            m_pulling = false;
            m_pullCustom = false;
            m_customPulledModel.clear();
            m_status.clear();
            m_problem = (reply->error() == QNetworkReply::OperationCanceledError && failed->isEmpty())
                            ? QString()
                            : tr("The download stopped: %1").arg(failed->isEmpty() ? reply->errorString() : *failed);
            emit changed();
            return;
        }
        pull(remaining.mid(1));
    });
}
