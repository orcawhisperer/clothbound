#include "clothbound_tests.h"

#include "ai/aiservices.h"
#include "ai/aiusage.h"
#include "ai/anthropicprovider.h"
#include "ai/bookcontextreader.h"
#include "ai/booksearch.h"
#include "ai/companion.h"
#include "ai/companionstore.h"
#include "ai/elevenlabsprovider.h"
#include "ai/gemini.h"
#include "ai/illustrator.h"
#include "ai/keystore.h"
#include "ai/localdictionary.h"
#include "ai/localmodels.h"
#include "ai/localsetup.h"
#include "ai/mathformatter.h"
#include "ai/openaicompatprovider.h"
#include "ai/openaiwire.h"
#include "ai/passageindex.h"
#include "ai/sseparser.h"
#include "app/theme.h"
#include "audio/audiocache.h"
#include "audio/localspeech.h"
#include "audio/narration.h"
#include "audio/speechplayer.h"
#include "audio/voicecatalog.h"
#include "audio/voicepacks.h"
#include "controlledprovider.h"
#include "fakeserver.h"
#include "formats/audiopcm.h"
#include "formats/bookscheme.h"
#include "formats/epubbook.h"
#include "formats/pdfbook.h"
#include "library/library.h"
#include "library/marks.h"
#include "reader/reader.h"
#include "testbooks.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QPainter>
#include <QPdfWriter>
#include <QProcess>
#include <QPromise>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QtConcurrent>
#include <QtTest>
#include <cmath>
#include <limits>
#include <random>

namespace {

// A keyring that answers when told to, like one starting up or waiting to be
// unlocked.
class SlowKeyStore : public MemoryKeyStore {
public:
    QPromise<QString> answer;
    QFuture<QString> loadLater(const QString &) override {
        answer.start();
        return answer.future();
    }
};

}  // namespace

void ClothboundTests::localChatBodies() {
    Ai::TextRequest request;
    request.system = "Direct the narration.";
    request.messages = {{true, "Chapter one."}};
    request.schema = QJsonObject{{"type", "object"}};
    request.fast = true;
    const QJsonObject ollama = LocalModels::chatBody(LocalModels::Ollama, request, "qwen3.5:4b");
    QCOMPARE(ollama["model"].toString(), QString("qwen3.5:4b"));
    QCOMPARE(ollama["think"].toBool(true), false);
    QCOMPARE(ollama["format"].toObject()["type"].toString(), QString("object"));
    QCOMPARE(ollama["options"].toObject()["num_ctx"].toInt(), 8192);
    QCOMPARE(ollama["messages"].toArray().first().toObject()["role"].toString(), QString("system"));
    const QJsonObject llama = LocalModels::chatBody(LocalModels::LlamaCpp, request, "m");
    QCOMPARE(llama["response_format"].toObject()["type"].toString(), QString("json_schema"));
    QVERIFY(llama["response_format"].toObject()["json_schema"].toObject()["strict"].toBool());
    QCOMPARE(llama["chat_template_kwargs"].toObject()["enable_thinking"].toBool(true), false);
    // Legacy/removed macOS "mlx" server kind maps safely to Generic on Linux.
    QCOMPARE(LocalModels::kindFromId(QStringLiteral("mlx")), LocalModels::Generic);
    const QJsonObject generic = LocalModels::chatBody(LocalModels::Generic, request, "m");
    QVERIFY(generic.contains(QStringLiteral("messages")));
    // Document embedding prefixes match model training conventions.
    QCOMPARE(LocalModels::documentText(QStringLiteral("nomic-embed-text"), QStringLiteral("Hello")),
             QStringLiteral("search_document: Hello"));
    QCOMPARE(LocalModels::documentText(QStringLiteral("embeddinggemma"), QStringLiteral("Hello")),
             QStringLiteral("title: none | text: Hello"));
    QCOMPARE(LocalModels::documentText(QStringLiteral("e5-large"), QStringLiteral("Hello")),
             QStringLiteral("passage: Hello"));
    QCOMPARE(LocalModels::documentText(QStringLiteral("qwen3-embedding:0.6b"), QStringLiteral("Hello")),
             QStringLiteral("Hello"));
}

void ClothboundTests::localAnswersAreCleaned() {
    QCOMPARE(LocalModels::cleanText("<think>hmm, moods</think>\n\nCalm.", false), QString("Calm."));
    QCOMPARE(LocalModels::cleanText("Here:\n```json\n{\"a\": 1}\n```", true), QString("{\"a\": 1}"));
    QCOMPARE(LocalModels::cleanText("<think>still thinking", false), QString());
    QVERIFY(LocalModels::queryText("qwen3-embedding:0.6b", "who is Weena").endsWith("Query: who is Weena"));
    QCOMPARE(LocalModels::queryText("bge-m3", "who"), QString("who"));
}

void ClothboundTests::localModelsStream() {
    FakeServer server;
    LocalModels local;
    LocalModels::Server where;
    where.kind = LocalModels::LlamaCpp;
    where.url = QUrl(server.origin());
    local.configure(where, "qwen", "embed");
    server.responses.append({200, "text/event-stream",
                             "data: {\"choices\":[{\"delta\":{\"content\":\"{\\\"mood\\\": \"}}]}\n\n"
                             "data: {\"choices\":[{\"delta\":{\"content\":\"\\\"calm\\\"}\"}}]}\n\n"
                             "data: {\"choices\":[],\"usage\":{\"prompt_tokens\":120,\"completion_tokens\":9}}\n\n"
                             "data: [DONE]\n\n"});
    Ai::TextRequest request;
    request.stream = true;
    request.schema = QJsonObject{{"type", "object"}};
    request.messages = {{true, "?"}};
    Ai::Reply *reply = local.generate(request);
    QSignalSpy finished(reply, &Ai::Reply::finished);
    QVERIFY(finished.wait(3000));
    QVERIFY2(!reply->error(), qPrintable(reply->error().message));
    QCOMPARE(reply->result()["mood"].toString(), QString("calm"));
    QCOMPARE(reply->usage().inputTokens, 120);
    QCOMPARE(server.requests.first().path, QByteArray("/v1/chat/completions"));

    where.kind = LocalModels::Ollama;
    local.configure(where, "qwen3.5:4b", "qwen3-embedding:0.6b");
    server.responses.append({200, "application/x-ndjson",
                             "{\"message\":{\"content\":\"<think>x</think>The \"},\"done\":false}\n"
                             "{\"message\":{\"content\":\"Morlocks.\"},\"done\":false}\n"
                             "{\"message\":{\"content\":\"\"},\"done\":true,\"prompt_eval_count\":50,\"eval_count\":4}\n"});
    Ai::TextRequest plain;
    plain.stream = true;
    plain.messages = {{true, "Who?"}};
    reply = local.generate(plain);
    QSignalSpy text(reply, &Ai::Reply::textReceived);
    QSignalSpy done(reply, &Ai::Reply::finished);
    QVERIFY(done.wait(3000));
    QCOMPARE(reply->text(), QString("The Morlocks."));
    QVERIFY(!text.isEmpty());
    for (const auto &delta : text)
        QVERIFY(!delta.first().toString().contains("think"));
    QCOMPARE(reply->usage().outputTokens, 4);
    QCOMPARE(server.requests.last().path, QByteArray("/api/chat"));

    // Embeddings, in the order asked, with the query marked.
    server.responses.append({200, "application/json", "{\"embeddings\":[[0.1,0.2],[0.3,0.4]]}"});
    reply = local.embed({"a", "b"}, true);
    QSignalSpy embedded(reply, &Ai::Reply::finished);
    QVERIFY(embedded.wait(3000));
    QCOMPARE(reply->vectors().size(), 2);
    QCOMPARE(reply->vectors()[1][0], 0.3f);
    QVERIFY(QJsonDocument::fromJson(server.requests.last().body).object()["input"].toArray()[0].toString().contains("Query: a"));
    where.kind = LocalModels::LmStudio;
    local.configure(where, "m", "e");
    server.responses.append({200, "application/json",
                             "{\"data\":[{\"index\":1,\"embedding\":[2]},{\"index\":0,\"embedding\":[1]}]}"});
    reply = local.embed({"a", "b"}, false);
    QSignalSpy ordered(reply, &Ai::Reply::finished);
    QVERIFY(ordered.wait(3000));
    QCOMPARE(reply->vectors()[0][0], 1.0f);

    // A server that has stopped says so.
    where.url = QUrl("http://127.0.0.1:9");
    local.configure(where, "m");
    reply = local.generate(plain);
    QSignalSpy refused(reply, &Ai::Reply::finished);
    QVERIFY(refused.wait(5000));
    QCOMPARE(reply->error().kind, Ai::Error::Offline);
}

void ClothboundTests::serversAreFound() {
    FakeServer ollama;
    ollama.routes.insert("/api/tags", {200, "application/json",
                                       "{\"models\":[{\"name\":\"qwen3.5:4b\"},{\"name\":\"qwen3-embedding:0.6b\"}]}"});
    FakeServer llama;
    llama.routes.insert("/props", {200, "application/json", "{\"default_generation_settings\":{},\"model_path\":\"x.gguf\"}"});
    llama.routes.insert("/v1/models", {200, "application/json", "{\"data\":[{\"id\":\"gemma-4-e4b\",\"owned_by\":\"llamacpp\"}]}"});
    FakeServer studio;
    studio.routes.insert("/api/v0/models", {200, "application/json",
                                            "{\"data\":[{\"id\":\"qwen3.5-9b\",\"type\":\"llm\"},{\"id\":\"nomic-embed\",\"type\":\"embeddings\"}]}"});
    ServerFinder finder;
    QSignalSpy finished(&finder, &ServerFinder::finished);
    finder.find({QUrl(ollama.origin()), QUrl(llama.origin()), QUrl(studio.origin() + "/v1")});
    QVERIFY(finished.wait(8000));
    QMap<LocalModels::Kind, LocalModels::Server> found;
    for (const auto &server : finder.servers())
        if (server.url.port() == QUrl(ollama.origin()).port() || server.url.port() == QUrl(llama.origin()).port() ||
            server.url.port() == QUrl(studio.origin()).port())
            found.insert(server.kind, server);
    QCOMPARE(found.size(), 3);
    QCOMPARE(found[LocalModels::Ollama].textModels, QStringList{"qwen3.5:4b"});
    QCOMPARE(found[LocalModels::Ollama].embeddingModels, QStringList{"qwen3-embedding:0.6b"});
    QCOMPARE(found[LocalModels::LlamaCpp].textModels, QStringList{"gemma-4-e4b"});
    QCOMPARE(found[LocalModels::LmStudio].embeddingModels, QStringList{"nomic-embed"});
}

void ClothboundTests::featuresAreRouted() {
    QTemporaryDir dir;
    Library library(dir.filePath("data"), dir.filePath("cache"));
    QVERIFY(library.open());
    qunsetenv("GEMINI_API_KEY");
    GeminiProvider gemini;
    MemoryKeyStore keys;
    AiServices services(&gemini, &keys, library.database().connectionName());
    LocalModels local;
    services.setLocalModels(&local);
    const QString before = services.preset();
    QVERIFY(!services.textFor("director"));
    LocalModels::Server where;
    where.kind = LocalModels::Ollama;
    where.url = QUrl("http://127.0.0.1:11434");
    local.configure(where, "qwen3.5:4b");
    services.setPreset("cloud");
    QCOMPARE(services.routeFor("explain"), QString("local"));  // no key: local stands in
    gemini.setKey("k");
    QCOMPARE(services.routeFor("explain"), QString("cloud"));
    services.setPreset("hybrid");
    QCOMPARE(services.routeFor("director"), QString("local"));
    QCOMPARE(services.routeFor("ask"), QString("cloud"));
    QVERIFY(services.whereFor("director").contains("Ollama"));
    services.setOverride("ask", "local");
    QCOMPARE(services.routeFor("ask"), QString("local"));
    services.setOverride("ask", "");
    services.setPreset("local");
    QCOMPARE(services.routeFor("ask"), QString("local"));
    local.configure({}, {});
    QCOMPARE(services.routeFor("ask"), QString());  // never away
    QVERIFY(!services.textFor("director"));
    services.setPreset(before);
    QSettings(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + "/settings.ini", QSettings::IniFormat).remove("ai/preset");
}

void ClothboundTests::companionReadsOnlySoFar() {
    QTemporaryDir dir;
    const QString path = dir.filePath("book.epub");
    QVERIFY(TestBooks::write(path, TestBooks::epub2(png(20, 30))));
    const QList<Companion::Chapter> all = Companion::textUpTo(path, "epub", 1, -1);
    QCOMPARE(all.size(), 2);
    const QList<Companion::Chapter> partway = Companion::textUpTo(path, "epub", 0, 5);
    QCOMPARE(partway.size(), 1);
    QCOMPARE(partway.first().text, all.first().text.left(5));
    // The latest is kept when there's too much.
    const QString joined = Companion::joined({{0, "One", QString(100, 'a')}, {1, "Two", QString(100, 'b')}}, 120);
    QVERIFY(joined.contains("## Two"));
    QVERIFY(joined.endsWith(QString(100, 'b')));
    QVERIFY(!joined.contains(QString(30, 'a')));
}

void ClothboundTests::passagesAreFound() {
    const QString text = "The Eloi were small and gentle.\n\nThey ate fruit.\n\n" + QString(1200, 'x') +
                         "\nThe Morlocks lived underground, in the dark, and came up at night.\n";
    const QList<PassageIndex::Passage> passages = PassageIndex::split(3, text, 200);
    QVERIFY(passages.size() >= 3);
    QCOMPARE(passages.first().chapter, 3);
    QCOMPARE(passages.first().start, 0);
    for (const auto &passage : passages)
        QVERIFY(text.mid(passage.start).startsWith(passage.text.section('\n', 0, 0)));
    const auto hits = PassageIndex::byWords(passages, "Where did the Morlocks live?", 2);
    QVERIFY(!hits.isEmpty());
    QVERIFY(hits.first().passage.text.contains("Morlocks"));
    QCOMPARE(PassageIndex::cosine({1, 0}, {1, 0}), 1.0);
    QCOMPARE(PassageIndex::cosine({1, 0}, {0, 1}), 0.0);
}

void ClothboundTests::passagesAreFoundByMeaning() {
    QTemporaryDir dir;
    Library library(dir.filePath("data"), dir.filePath("cache"));
    QVERIFY(library.open());
    GeminiProvider gemini;
    MemoryKeyStore keys;
    AiServices services(&gemini, &keys, library.database().connectionName());
    LocalModels local;
    services.setLocalModels(&local);
    FakeServer server;
    LocalModels::Server where;
    where.kind = LocalModels::Ollama;
    where.url = QUrl(server.origin());
    local.configure(where, "qwen3.5:4b", "qwen3-embedding:0.6b");
    services.setPreset("local");
    PassageIndex index(&services, library.database().connectionName());
    const QList<PassageIndex::Passage> passages{{0, 0, 10, "About the Eloi."}, {0, 11, 20, "About the Morlocks."}};
    server.responses.append({200, "application/json", "{\"embeddings\":[[1,0],[0,1]]}"});
    QString problem = "unset";
    index.build(7, passages, nullptr, [&](const QString &error) { problem = error; });
    QTRY_COMPARE(problem, QString());
    QCOMPARE(index.indexed(7), 2);
    // Built again, nothing is asked: it's all kept.
    problem = "unset";
    index.build(7, passages, nullptr, [&](const QString &error) { problem = error; });
    QTRY_COMPARE(problem, QString());
    QCOMPARE(server.requests.size(), 1);
    server.responses.append({200, "application/json", "{\"embeddings\":[[0.1,0.9]]}"});
    QList<PassageIndex::Hit> found;
    bool byMeaning = false;
    index.search(7, passages, "underground people", 1, [&](const QList<PassageIndex::Hit> &hits, bool meaning) {
        found = hits;
        byMeaning = meaning;
    });
    QTRY_COMPARE(found.size(), 1);
    QVERIFY(byMeaning);
    QCOMPARE(found.first().passage.text, QString("About the Morlocks."));
    services.setPreset("cloud");
    QSettings(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + "/settings.ini", QSettings::IniFormat).remove("ai/preset");
}

void ClothboundTests::geminiEmbeddingRequests() {
    const QJsonObject body = GeminiProvider::embedBody({"a", "b"}, true, "gemini-embedding-2");
    const QJsonArray requests = body["requests"].toArray();
    QCOMPARE(requests.size(), 2);
    QCOMPARE(requests[0].toObject()["model"].toString(), QString("models/gemini-embedding-2"));
    QCOMPARE(requests[0].toObject()["taskType"].toString(), QString("RETRIEVAL_QUERY"));
    QCOMPARE(requests[1].toObject()["content"].toObject()["parts"].toArray()[0].toObject()["text"].toString(), QString("b"));
}

void ClothboundTests::keyArrivesWhenTheKeyringAnswers() {
    QTemporaryDir dir;
    Library library(dir.filePath("data"), dir.filePath("cache"));
    QVERIFY(library.open());
    qunsetenv("GEMINI_API_KEY");
    GeminiProvider gemini;
    SlowKeyStore keys;
    AiServices services(&gemini, nullptr, library.database().connectionName());
    services.lookUpKeyIn(&keys);
    QVERIFY(!services.hasKey());
    QCOMPARE(services.status(), QString("Looking in your keyring…"));
    QSignalSpy changed(&services, &AiServices::changed);
    keys.answer.addResult(QString("from-keyring"));
    keys.answer.finish();
    QVERIFY(changed.wait(2000));
    QVERIFY(services.hasKey());
    QCOMPARE(services.status(), QString("Ready"));

    GeminiProvider other;
    SlowKeyStore late;
    AiServices typed(&other, nullptr, library.database().connectionName());
    typed.lookUpKeyIn(&late);
    typed.forgetKey();
    late.answer.addResult(QString("stale"));
    late.answer.finish();
    QTest::qWait(50);
    QVERIFY(!typed.hasKey());
}

void ClothboundTests::sseParserHandlesChunkedStreams() {
    const QByteArray stream = fixture("text-stream.sse");
    SseParser whole;
    QList<SseParser::Event> all = whole.feed(stream);
    all += whole.finish();
    QCOMPARE(all.first().name, QByteArray("interaction.created"));
    QCOMPARE(all.last().data, QByteArray("[DONE]"));
    for (int size : {1, 7, 64}) {
        SseParser pieces;
        QList<SseParser::Event> got;
        for (qsizetype i = 0; i < stream.size(); i += size)
            got += pieces.feed(stream.mid(i, size));
        got += pieces.finish();
        QCOMPARE(got.size(), all.size());
        for (int i = 0; i < all.size(); ++i) {
            QCOMPARE(got[i].name, all[i].name);
            QCOMPARE(got[i].data, all[i].data);
        }
    }
    SseParser crlf;
    const auto events = crlf.feed("event: a\r\ndata: one\r\ndata: two\r\n\r\n: comment\n\n");
    QCOMPARE(events.size(), 1);
    QCOMPARE(events[0].data, QByteArray("one\ntwo"));
}

void ClothboundTests::geminiBuildsTheDocumentedRequests() {
    Ai::SpeechRequest speech;
    speech.text = "Hello.";
    speech.style = "warm";
    speech.voice = "sulafat";
    speech.background = true;
    const QJsonObject body = GeminiProvider::speechBody(speech, "gemini-3.8-flash-tts");
    QCOMPARE(body["model"].toString(), QString("gemini-3.8-flash-tts"));
    QCOMPARE(body["store"].toBool(true), false);
    QCOMPARE(body["stream"].toBool(), true);
    QCOMPARE(body["service_tier"].toString(), QString("flex"));
    QCOMPARE(body["response_format"].toObject()["type"].toString(), QString("audio"));
    const QJsonObject step = body["input"].toArray()[0].toObject();
    QCOMPARE(step["type"].toString(), QString("user_input"));
    const QJsonObject text = step["content"].toArray()[0].toObject();
    QCOMPARE(text["text"].toString(), QString("Hello."));
    QCOMPARE(text["annotations"].toArray()[0].toObject()["type"].toString(), QString("speech_metadata"));
    QCOMPARE(text["annotations"].toArray()[0].toObject()["style"].toString(), QString("warm"));
    QCOMPARE(body["generation_config"].toObject()["speech_config"].toArray()[0].toObject()["voice"].toString(), QString("sulafat"));
    speech.style.clear();
    QVERIFY(!GeminiProvider::speechBody(speech, "m")["input"].toArray()[0].toObject()["content"].toArray()[0].toObject().contains("annotations"));

    Ai::TextRequest ask;
    ask.system = "Be brief.";
    ask.messages = {{true, "Who?"}, {false, "Weena."}, {true, "And?"}};
    ask.schema = QJsonObject{{"type", "object"}};
    const QJsonObject request = GeminiProvider::textBody(ask, "gemini-4-hydrogen");
    QCOMPARE(request["system_instruction"].toString(), QString("Be brief."));
    QCOMPARE(request["input"].toArray().size(), 3);
    QCOMPARE(request["input"].toArray()[1].toObject()["type"].toString(), QString("model_output"));
    QCOMPARE(request["response_format"].toObject()["mime_type"].toString(), QString("application/json"));
    QCOMPARE(request["generation_config"].toObject()["thinking_level"].toString(), QString("low"));

    Ai::VoiceDesign designSpec;
    designSpec.name = QStringLiteral("Narrator");
    designSpec.description = QStringLiteral("A calm voice.");
    designSpec.gender = QStringLiteral("male");
    designSpec.language = QStringLiteral("en-GB");
    const QJsonObject design = GeminiProvider::voiceDesignBody(designSpec, "gemini-3.8-flash-tts");
    QCOMPARE(design["store"].toBool(), true);
    QCOMPARE(design["voice"].toObject()["type"].toString(), QString("prompted"));
    QCOMPARE(design["voice"].toObject()["prompted"].toObject()["input"].toString(), QString("A calm voice."));
    QCOMPARE(design["voice"].toObject()["language_code"].toString(), QString("en-GB"));
}

void ClothboundTests::geminiReadsRecordedResponses() {
    const Ai::Usage usage = GeminiProvider::parseUsage(QJsonDocument::fromJson(fixture("tts-unary.json")).object()["usage"].toObject());
    QCOMPARE(usage.audioTokens, 90);
    QCOMPARE(usage.inputTokens, 10);
    const QList<Ai::Voice> voices = GeminiProvider::parseVoices(QJsonDocument::fromJson(fixture("voices.json")).object()["voices"].toArray());
    QCOMPARE(voices.size(), 5);
    auto byId = [&voices](const QString &id) { return *std::find_if(voices.cbegin(), voices.cend(), [&](const Ai::Voice &v) { return v.id == id; }); };
    QVERIFY(byId("voice_testnarrator1").designed);
    QVERIFY(byId("voice_testnarrator1").prompt.startsWith("A calm harbor-master"));
    QVERIFY(byId("voice_testnarrator1").expires.isValid());
    QVERIFY(byId("en-gb-storyteller-4").persona.contains("Narrator"));
    QCOMPARE(byId("en-gb-storyteller-4").language, QString("en-GB"));
    QVERIFY(!byId("achernar").designed);

    const QJsonObject unary = QJsonDocument::fromJson(fixture("tts-unary.json")).object();
    const QByteArray wav = QByteArray::fromBase64(unary["steps"].toArray()[0].toObject()["content"].toArray()[0].toObject()["data"].toString().toLatin1());
    int rate = 0;
    QCOMPARE(GeminiProvider::pcmFromWav(wav, &rate).size(), 8);
    QCOMPARE(rate, 24000);
    QCOMPARE(GeminiProvider::pcmFromWav("raw bytes"), QByteArray("raw bytes"));

    QCOMPARE(GeminiProvider::parseError(429, fixture("error-429.json"), 0).kind, Ai::Error::Limited);
    QCOMPARE(GeminiProvider::parseError(400, fixture("error-badkey.json"), 0).kind, Ai::Error::BadKey);
    QCOMPARE(GeminiProvider::parseError(0, {}, QNetworkReply::HostNotFoundError).kind, Ai::Error::Offline);
    QCOMPARE(GeminiProvider::parseError(503, "{}", 0).kind, Ai::Error::Server);
}

void ClothboundTests::geminiStreamsTextAndSpeech() {
    FakeServer server;
    server.responses = {{200, "text/event-stream", fixture("text-stream.sse")},
                        {200, "text/event-stream", fixture("tts-stream.sse")},
                        {200, "application/json", fixture("tts-unary.json")},
                        {429, "application/json", fixture("error-429.json")}};
    GeminiProvider gemini(nullptr, server.endpoint());
    gemini.setKey("test-key");

    Ai::TextRequest request;
    request.messages = {{true, "Count"}};
    request.stream = true;
    Ai::Reply *text = gemini.generate(request);
    QStringList deltas;
    connect(text, &Ai::Reply::textReceived, this, [&deltas](const QString &delta) { deltas.append(delta); });
    QTRY_VERIFY(text->isFinished());
    QVERIFY2(!text->error(), qPrintable(text->error().message));
    QCOMPARE(text->text(), QString("One, two, three"));
    QCOMPARE(deltas.size(), 2);
    QCOMPARE(text->usage().outputTokens, qint64(5));
    QCOMPARE(server.requests[0].path, QByteArray("/v1beta/interactions"));
    QCOMPARE(server.requests[0].headers.value("x-goog-api-key"), QByteArray("test-key"));
    QCOMPARE(server.requests[0].headers.value("api-revision"), QByteArray("2026-05-20"));
    QCOMPARE(QJsonDocument::fromJson(server.requests[0].body).object()["model"].toString(), gemini.textModelName(false));

    Ai::SpeechRequest speech;
    speech.text = "Hi";
    speech.voice = "sulafat";
    Ai::Reply *audio = gemini.synthesize(speech);
    int chunks = 0;
    connect(audio, &Ai::Reply::audioReceived, this, [&chunks] { ++chunks; });
    QTRY_VERIFY(audio->isFinished());
    QVERIFY(!audio->error());
    QCOMPARE(chunks, 3);
    QCOMPARE(audio->audio().size(), 24);
    QCOMPARE(audio->sampleRate(), 24000);
    QCOMPARE(audio->usage().audioTokens, qint64(87));

    speech.stream = false;
    Ai::Reply *unary = gemini.synthesize(speech);
    QTRY_VERIFY(unary->isFinished());
    QCOMPARE(unary->audio().size(), 8);

    Ai::Reply *limited = gemini.synthesize(speech);
    QTRY_VERIFY(limited->isFinished());
    QCOMPARE(limited->error().kind, Ai::Error::Limited);
}

void ClothboundTests::ledgerPricesByDateAndTier() {
    Ai::Usage speech;
    speech.inputTokens = 10;
    speech.outputTokens = 90;
    const QDate today(2026, 11, 23);
    QCOMPARE(AiUsageLedger::cost("gemini-3.8-flash-tts", speech, today, false), (10 * 0.5 + 90 * 9.0) / 1e6);
    QCOMPARE(AiUsageLedger::cost("gemini-3.8-flash-tts", speech, QDate(2027, 1, 2), false), (10 * 1.0 + 90 * 18.0) / 1e6);
    QCOMPARE(AiUsageLedger::cost("gemini-3.8-flash-tts", speech, today, true), (10 * 0.5 + 90 * 9.0) / 2e6);
    Ai::Usage ask;
    ask.inputTokens = 100000;
    ask.cachedTokens = 90000;
    ask.outputTokens = 500;
    ask.thoughtTokens = 500;
    QCOMPARE(AiUsageLedger::cost("gemini-4-hydrogen", ask, today, false), (10000 * 1.5 + 90000 * 0.075 + 1000 * 7.5) / 1e6);
    QCOMPARE(AiUsageLedger::cost("a-local-model", ask, today, false), 0.0);
    QVERIFY(qAbs(AiUsageLedger::listeningCost("gemini-3.8-flash-tts", 60, today, false) - 0.81) < 0.01);

    // OpenAI pricing table & prefix matching (with cached input discount).
    QCOMPARE(AiUsageLedger::cost("gpt-4.1", ask, today, false), (10000 * 2.00 + 90000 * 0.50 + 1000 * 8.00) / 1e6);
    QCOMPARE(AiUsageLedger::cost("gpt-4.1-mini", ask, today, false), (10000 * 0.40 + 90000 * 0.10 + 1000 * 1.60) / 1e6);
    QCOMPARE(AiUsageLedger::cost("gpt-4.1-mini-2025-04-14", ask, today, false),
             (10000 * 0.40 + 90000 * 0.10 + 1000 * 1.60) / 1e6);
    QCOMPARE(AiUsageLedger::cost("gpt-4.1-nano", ask, today, false),
             (10000 * 0.10 + 90000 * 0.025 + 1000 * 0.40) / 1e6);
    QCOMPARE(AiUsageLedger::cost("gpt-4o", ask, today, false), (10000 * 2.50 + 90000 * 1.25 + 1000 * 10.00) / 1e6);
    QCOMPARE(AiUsageLedger::cost("gpt-4o-mini", ask, today, false), (10000 * 0.15 + 90000 * 0.075 + 1000 * 0.60) / 1e6);
    Ai::Usage embedUsage;
    embedUsage.inputTokens = 100000;
    QCOMPARE(AiUsageLedger::cost("text-embedding-3-small", embedUsage, today, false), (100000 * 0.02) / 1e6);
    QCOMPARE(AiUsageLedger::cost("gpt-4o-mini-tts", speech, today, false), (10 * 0.60 + 90 * 12.00) / 1e6);
    QVERIFY(AiUsageLedger::listeningCost("gpt-4o-mini-tts", 60, today, false) > 0.5);

    // Anthropic pricing table & versioned snapshot prefix matching.
    QCOMPARE(AiUsageLedger::cost("claude-sonnet-4-5", ask, today, false),
             (10000 * 3.00 + 90000 * 0.30 + 1000 * 15.00) / 1e6);
    QCOMPARE(AiUsageLedger::cost("claude-sonnet-4-5-20250929", ask, today, false),
             (10000 * 3.00 + 90000 * 0.30 + 1000 * 15.00) / 1e6);
    QCOMPARE(AiUsageLedger::cost("claude-sonnet-4", ask, today, false),
             (10000 * 3.00 + 90000 * 0.30 + 1000 * 15.00) / 1e6);
    QCOMPARE(AiUsageLedger::cost("claude-haiku-4-5", ask, today, false),
             (10000 * 1.00 + 90000 * 0.10 + 1000 * 5.00) / 1e6);
    QCOMPARE(AiUsageLedger::cost("claude-3-5-haiku", ask, today, false),
             (10000 * 0.80 + 90000 * 0.08 + 1000 * 4.00) / 1e6);
    QCOMPARE(AiUsageLedger::cost("claude-opus-4", ask, today, false),
             (10000 * 15.00 + 90000 * 1.50 + 1000 * 75.00) / 1e6);

    // OpenRouter vendor-prefixed slugs & conservative fallback vs $0 local safety.
    QCOMPARE(AiUsageLedger::cost("openai/gpt-4.1-mini", ask, today, false),
             AiUsageLedger::cost("gpt-4.1-mini", ask, today, false));
    QCOMPARE(AiUsageLedger::cost("anthropic/claude-sonnet-4-5", ask, today, false),
             AiUsageLedger::cost("claude-sonnet-4-5", ask, today, false));
    QVERIFY(AiUsageLedger::cost("deepseek/deepseek-r1", ask, today, false) > 0.0);
    QVERIFY(AiUsageLedger::cost("openrouter/auto", ask, today, false) > 0.0);
    QVERIFY(AiUsageLedger::cost("gpt-5-future", ask, today, false) > 0.0);
    QVERIFY(AiUsageLedger::cost("claude-future-9", ask, today, false) > 0.0);
    QVERIFY(AiUsageLedger::costForProvider("openrouter", "custom-slug", ask, today, false) > 0.0);
    QCOMPARE(AiUsageLedger::cost("qwen3.5:4b", ask, today, false), 0.0);
    QCOMPARE(AiUsageLedger::cost("local/gpt-4.1-mini", ask, today, false), 0.0);
    QCOMPARE(AiUsageLedger::costForProvider("local", "claude-opus-4", ask, today, false), 0.0);
}

void ClothboundTests::servicesKeepOnlyWorkingKeysAndCountCosts() {
    qunsetenv("GEMINI_API_KEY");
    QTemporaryDir dir;
    Library library(dir.filePath("data"), dir.filePath("cache"));
    QVERIFY(library.open());
    FakeServer server;
    server.responses = {{400, "application/json", fixture("error-badkey.json")},
                        {200, "application/json", R"({"models":[{"name":"models/gemini-4-hydrogen"},{"name":"models/gemini-3.8-flash-tts"}]})"},
                        {200, "application/json", fixture("tts-unary.json")}};
    GeminiProvider gemini(nullptr, server.endpoint());
    MemoryKeyStore keys;
    AiServices services(&gemini, &keys, library.database().connectionName());
    QVERIFY(!services.hasKey());
    QVERIFY(!services.canSpeak());

    QSignalSpy checked(&services, &AiServices::keyChecked);
    services.setKey("wrong");
    QTRY_COMPARE(checked.count(), 1);
    QCOMPARE(checked[0][0].toBool(), false);
    QVERIFY(keys.load("gemini").isEmpty());
    QVERIFY(!services.hasKey());

    services.setKey("right");
    QTRY_COMPARE(checked.count(), 2);
    QVERIFY(checked[1][0].toBool());
    QCOMPARE(keys.load("gemini"), QString("right"));
    QVERIFY(services.connected());
    QVERIFY(services.canSpeak());

    Ai::SpeechRequest speech;
    speech.text = "Hi";
    speech.voice = "sulafat";
    speech.stream = false;
    Ai::Reply *reply = services.speech()->synthesize(speech);
    services.track(reply);
    QTRY_VERIFY(reply->isFinished());
    QTRY_VERIFY(services.spentThisMonth() > 0);
    QCOMPARE(services.usageThisMonth().value(0).toMap().value("feature").toString(), QString("listen"));

    services.forgetKey();
    QVERIFY(keys.load("gemini").isEmpty());
    QVERIFY(!services.hasKey());

    // Multi-provider AiServices: registration, metadata, per-provider KeyStore isolation,
    // checkKey() staging, switching, capability fallback, cloudModel persistence, and env auto-detect.
    {
        const QByteArray origGem = qgetenv("GEMINI_API_KEY");
        const QByteArray origOai = qgetenv("OPENAI_API_KEY");
        const QByteArray origAnt = qgetenv("ANTHROPIC_API_KEY");
        const QByteArray origOr = qgetenv("OPENROUTER_API_KEY");
        const QString settingsPath =
            QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + QStringLiteral("/settings.ini");
        auto restoreEnvAndSettings = qScopeGuard([&] {
            auto restoreVar = [](const char *name, const QByteArray &val) {
                if (val.isEmpty())
                    qunsetenv(name);
                else
                    qputenv(name, val);
            };
            restoreVar("GEMINI_API_KEY", origGem);
            restoreVar("OPENAI_API_KEY", origOai);
            restoreVar("ANTHROPIC_API_KEY", origAnt);
            restoreVar("OPENROUTER_API_KEY", origOr);
            QSettings(settingsPath, QSettings::IniFormat).remove(QStringLiteral("ai"));
        });
        qunsetenv("GEMINI_API_KEY");
        qunsetenv("OPENAI_API_KEY");
        qunsetenv("ANTHROPIC_API_KEY");
        qunsetenv("OPENROUTER_API_KEY");
        QSettings(settingsPath, QSettings::IniFormat).remove(QStringLiteral("ai"));

        FakeServer gemSrv;
        FakeServer oaiSrv;
        FakeServer antSrv;
        FakeServer orSrv;

        GeminiProvider gemProv(nullptr, gemSrv.endpoint());
        OpenAiCompatProvider oaiProv(OpenAiCompatProvider::Preset::OpenAi, nullptr,
                                     QUrl(oaiSrv.origin() + QStringLiteral("/v1")));
        AnthropicProvider antProv(nullptr, QUrl(antSrv.origin() + QStringLiteral("/v1")));
        OpenAiCompatProvider orProv(OpenAiCompatProvider::Preset::OpenRouter, nullptr,
                                    QUrl(orSrv.origin() + QStringLiteral("/v1")));

        MemoryKeyStore multiKeys;
        AiServices multi(&gemProv, &multiKeys, library.database().connectionName());
        multi.registerCloudProvider(QStringLiteral("openai"), &oaiProv);
        multi.registerCloudProvider(QStringLiteral("anthropic"), &antProv);
        multi.registerCloudProvider(QStringLiteral("openrouter"), &orProv);

        QCOMPARE(multi.cloudProvider(), QStringLiteral("gemini"));
        QCOMPARE(multi.providerName(), QStringLiteral("Gemini"));
        const QVariantList providers = multi.cloudProviders();
        QCOMPARE(providers.size(), 4);
        QMap<QString, QVariantMap> byId;
        for (const QVariant &v : providers) {
            const QVariantMap m = v.toMap();
            byId.insert(m.value(QStringLiteral("id")).toString(), m);
        }
        QVERIFY(byId.contains(QStringLiteral("gemini")));
        QVERIFY(byId.contains(QStringLiteral("openai")));
        QVERIFY(byId.contains(QStringLiteral("anthropic")));
        QVERIFY(byId.contains(QStringLiteral("openrouter")));
        QCOMPARE(byId[QStringLiteral("openai")].value(QStringLiteral("name")).toString(), QStringLiteral("OpenAI"));
        QCOMPARE(byId[QStringLiteral("openai")].value(QStringLiteral("envVar")).toString(), QStringLiteral("OPENAI_API_KEY"));
        QVERIFY(byId[QStringLiteral("openai")].value(QStringLiteral("supportsSpeech")).toBool());
        QVERIFY(byId[QStringLiteral("openai")].value(QStringLiteral("supportsEmbeddings")).toBool());
        QVERIFY(byId[QStringLiteral("openai")].value(QStringLiteral("supportsImages")).toBool());
        QCOMPARE(byId[QStringLiteral("anthropic")].value(QStringLiteral("envVar")).toString(), QStringLiteral("ANTHROPIC_API_KEY"));
        QVERIFY(!byId[QStringLiteral("anthropic")].value(QStringLiteral("supportsSpeech")).toBool());
        QVERIFY(!byId[QStringLiteral("anthropic")].value(QStringLiteral("supportsEmbeddings")).toBool());
        QVERIFY(!byId[QStringLiteral("anthropic")].value(QStringLiteral("supportsImages")).toBool());
        QCOMPARE(byId[QStringLiteral("openrouter")].value(QStringLiteral("envVar")).toString(), QStringLiteral("OPENROUTER_API_KEY"));
        QVERIFY(!byId[QStringLiteral("openrouter")].value(QStringLiteral("defaultModel")).toString().isEmpty());

        // Per-provider KeyStore isolation + checkKey() staging (failed check keeps existing key intact).
        QSignalSpy keySpy(&multi, &AiServices::keyChecked);
        oaiSrv.responses.append({200, "application/json", R"({"data":[{"id":"gpt-4.1-mini"}]})"});
        multi.setKeyFor(QStringLiteral("openai"), QStringLiteral("sk-openai-valid-123456"));
        QTRY_COMPARE(keySpy.count(), 1);
        QVERIFY(keySpy[0][0].toBool());
        QCOMPARE(multiKeys.load(QStringLiteral("openai")), QStringLiteral("sk-openai-valid-123456"));
        QVERIFY(multiKeys.load(QStringLiteral("gemini")).isEmpty());
        QVERIFY(multiKeys.load(QStringLiteral("anthropic")).isEmpty());
        QCOMPARE(multi.maskedKeyFor(QStringLiteral("openai")), QStringLiteral("sk-o••••3456"));
        QCOMPARE(multi.maskedKeyFor(QStringLiteral("anthropic")), QString());

        // Failed replacement check must NOT clobber the verified OpenAI key.
        oaiSrv.responses.append({401, "application/json", R"({"error":{"message":"Invalid API key"}})"});
        multi.setKeyFor(QStringLiteral("openai"), QStringLiteral("sk-bad-replacement"));
        QTRY_COMPARE(keySpy.count(), 2);
        QCOMPARE(keySpy[1][0].toBool(), false);
        QCOMPARE(multiKeys.load(QStringLiteral("openai")), QStringLiteral("sk-openai-valid-123456"));
        QVERIFY(oaiProv.hasKey());
        QCOMPARE(multi.maskedKeyFor(QStringLiteral("openai")), QStringLiteral("sk-o••••3456"));

        antSrv.responses.append({200, "application/json", R"({"data":[{"id":"claude-sonnet-4-5"}]})"});
        multi.setKeyFor(QStringLiteral("anthropic"), QStringLiteral("sk-ant-valid-987654"));
        QTRY_COMPARE(keySpy.count(), 3);
        QVERIFY(keySpy[2][0].toBool());
        QCOMPARE(multiKeys.load(QStringLiteral("anthropic")), QStringLiteral("sk-ant-valid-987654"));

        // Forgetting OpenAI leaves Anthropic completely untouched.
        multi.forgetKeyFor(QStringLiteral("openai"));
        QVERIFY(multiKeys.load(QStringLiteral("openai")).isEmpty());
        QVERIFY(!oaiProv.hasKey());
        QCOMPARE(multiKeys.load(QStringLiteral("anthropic")), QStringLiteral("sk-ant-valid-987654"));
        QVERIFY(antProv.hasKey());

        // Switching to Anthropic: speech/embed/images return nullptr -> routes seamlessly to offline/local.
        multi.setCloudProvider(QStringLiteral("anthropic"));
        QCOMPARE(multi.cloudProvider(), QStringLiteral("anthropic"));
        QCOMPARE(multi.providerName(), QStringLiteral("Anthropic"));
        QVERIFY(multi.hasKey());
        QCOMPARE(multi.maskedKey(), QStringLiteral("sk-a••••7654"));
        QVERIFY(multi.text() != nullptr);
        QVERIFY(multi.speech() == nullptr);
        QVERIFY(!multi.canSpeak());
        QVERIFY(multi.embedder() == nullptr);
        QVERIFY(multi.images() == nullptr);
        QCOMPARE(multi.routeFor(QStringLiteral("illustrate")), QString());

        // Local embedder seamlessly backs search when Anthropic is the active cloud provider.
        LocalModels localEmbed;
        LocalModels::Server localCfg;
        localCfg.kind = LocalModels::Ollama;
        localCfg.url = QUrl(QStringLiteral("http://127.0.0.1:11434"));
        localEmbed.configure(localCfg, {}, QStringLiteral("nomic-embed-text"));
        multi.setLocalModels(&localEmbed);
        multi.setPreset(QStringLiteral("cloud"));
        QCOMPARE(multi.embedderProvider(), static_cast<Ai::Provider *>(&localEmbed));
        QCOMPARE(multi.routeFor(QStringLiteral("search")), QStringLiteral("local"));

        // Offline built-in voice provider still serves builtin:* voices while Anthropic is active.
        class StubBuiltinSpeech : public Ai::Provider, public Ai::SpeechSynthesizer {
        public:
            QString id() const override { return QStringLiteral("builtin"); }
            QString name() const override { return QStringLiteral("Built-in"); }
            QString privacyNote() const override { return {}; }
            bool isLocal() const override { return true; }
            bool needsKey() const override { return false; }
            void setKey(const QString &) override {}
            bool hasKey() const override { return true; }
            Ai::Reply *check() override { return nullptr; }
            Ai::SpeechSynthesizer *speech() override { return this; }
            Ai::Reply *synthesize(const Ai::SpeechRequest &) override { return nullptr; }
            Ai::Reply *listVoices(const QString &) override { return nullptr; }
            QString speechModelName(bool) const override { return QStringLiteral("kokoro"); }
        };
        StubBuiltinSpeech stubBuiltin;
        multi.setLocalSpeech(&stubBuiltin);
        QCOMPARE(multi.speechFor(QStringLiteral("builtin:af_heart")), static_cast<Ai::SpeechSynthesizer *>(&stubBuiltin));
        QVERIFY(multi.canSpeakWith(QStringLiteral("builtin:af_heart")));

        // Per-provider cloudModel override persists cleanly across restarts.
        multi.setCloudProvider(QStringLiteral("openrouter"));
        multi.setCloudModel(QStringLiteral("deepseek/deepseek-r1"));
        QCOMPARE(multi.cloudModel(), QStringLiteral("deepseek/deepseek-r1"));
        QCOMPARE(multi.textModel(), QStringLiteral("deepseek/deepseek-r1"));
        multi.setCloudProvider(QStringLiteral("openai"));
        QCOMPARE(multi.cloudModel(), QString());
        QCOMPARE(multi.textModel(), QStringLiteral("gpt-4.1-mini"));

        // Reloading from QSettings restores both active cloudProvider ("openai") and openrouter cloudModel.
        {
            GeminiProvider gem2(nullptr, gemSrv.endpoint());
            OpenAiCompatProvider oai2(OpenAiCompatProvider::Preset::OpenAi, nullptr,
                                      QUrl(oaiSrv.origin() + QStringLiteral("/v1")));
            AnthropicProvider ant2(nullptr, QUrl(antSrv.origin() + QStringLiteral("/v1")));
            OpenAiCompatProvider or2(OpenAiCompatProvider::Preset::OpenRouter, nullptr,
                                     QUrl(orSrv.origin() + QStringLiteral("/v1")));
            AiServices reloaded(&gem2, &multiKeys, library.database().connectionName());
            reloaded.registerCloudProvider(QStringLiteral("openai"), &oai2);
            reloaded.registerCloudProvider(QStringLiteral("anthropic"), &ant2);
            reloaded.registerCloudProvider(QStringLiteral("openrouter"), &or2);
            QCOMPARE(reloaded.cloudProvider(), QStringLiteral("openai"));
            QCOMPARE(or2.textModelName(false), QStringLiteral("deepseek/deepseek-r1"));
        }

        // Env auto-detection: when no explicit provider is saved and no saved provider has a key,
        // ANTHROPIC_API_KEY activates Anthropic in 0 clicks; explicit saved choice is NEVER overridden.
        QSettings(settingsPath, QSettings::IniFormat).remove(QStringLiteral("ai/cloudProvider"));
        MemoryKeyStore emptyKeys;
        qputenv("ANTHROPIC_API_KEY", "sk-ant-env-1234567890");
        {
            GeminiProvider gEnv(nullptr, gemSrv.endpoint());
            OpenAiCompatProvider oEnv(OpenAiCompatProvider::Preset::OpenAi, nullptr,
                                      QUrl(oaiSrv.origin() + QStringLiteral("/v1")));
            AnthropicProvider aEnv(nullptr, QUrl(antSrv.origin() + QStringLiteral("/v1")));
            OpenAiCompatProvider rEnv(OpenAiCompatProvider::Preset::OpenRouter, nullptr,
                                      QUrl(orSrv.origin() + QStringLiteral("/v1")));
            AiServices envAi(&gEnv, &emptyKeys, library.database().connectionName());
            envAi.registerCloudProvider(QStringLiteral("openai"), &oEnv);
            envAi.registerCloudProvider(QStringLiteral("anthropic"), &aEnv);
            envAi.registerCloudProvider(QStringLiteral("openrouter"), &rEnv);
            QCOMPARE(envAi.cloudProvider(), QStringLiteral("anthropic"));
            QCOMPARE(envAi.providerName(), QStringLiteral("Anthropic"));
            QVERIFY(envAi.hasKey());
            QVERIFY(envAi.keyFromEnvironment());
            QVERIFY(envAi.keyLocation().contains(QStringLiteral("ANTHROPIC_API_KEY")));
            QCOMPARE(envAi.maskedKey(), QStringLiteral("sk-a••••7890"));
        }

        // Explicitly saved user choice ("openai") is NEVER overridden even when GEMINI_API_KEY & ANTHROPIC_API_KEY are set.
        QSettings(settingsPath, QSettings::IniFormat).setValue(QStringLiteral("ai/cloudProvider"), QStringLiteral("openai"));
        qputenv("GEMINI_API_KEY", "AIzaEnvKey1234567890");
        {
            GeminiProvider gExp(nullptr, gemSrv.endpoint());
            OpenAiCompatProvider oExp(OpenAiCompatProvider::Preset::OpenAi, nullptr,
                                      QUrl(oaiSrv.origin() + QStringLiteral("/v1")));
            AnthropicProvider aExp(nullptr, QUrl(antSrv.origin() + QStringLiteral("/v1")));
            AiServices explicitAi(&gExp, &emptyKeys, library.database().connectionName());
            explicitAi.registerCloudProvider(QStringLiteral("openai"), &oExp);
            explicitAi.registerCloudProvider(QStringLiteral("anthropic"), &aExp);
            QCOMPARE(explicitAi.cloudProvider(), QStringLiteral("openai"));
            QCOMPARE(explicitAi.providerName(), QStringLiteral("OpenAI"));
            // Env keys on non-active providers are still loaded and surfaced in cloudProviders.
            QVERIFY(gExp.hasKey());
            QVERIFY(aExp.hasKey());
        }
    }
}

void ClothboundTests::companionStripsMarkdownImagesAndHtmlImg() {
    const QString dirty = QStringLiteral(
        "See ![tracker](http://127.0.0.1:9999/leak.png) and ![ref alt][img1] "
        "plus <img src=\"https://evil.test/x.gif\" onerror=\"alert(1)\"> "
        "and <IMG SRC='file:///etc/passwd'/> and [safe](https://example.com) **bold** and stray ![open.");
    const QString cleaned = Companion::cleanMarkdown(dirty);
    QVERIFY2(!cleaned.contains(QStringLiteral("![")), qPrintable(cleaned));
    QVERIFY2(!cleaned.contains(QStringLiteral("<img"), Qt::CaseInsensitive), qPrintable(cleaned));
    QVERIFY2(!cleaned.contains(QStringLiteral("127.0.0.1")), qPrintable(cleaned));
    QVERIFY2(!cleaned.contains(QStringLiteral("evil.test")), qPrintable(cleaned));
    QVERIFY2(!cleaned.contains(QStringLiteral("/etc/passwd")), qPrintable(cleaned));
    QVERIFY(cleaned.contains(QStringLiteral("tracker")));
    QVERIFY(cleaned.contains(QStringLiteral("ref alt")));
    QVERIFY(cleaned.contains(QStringLiteral("[safe](https://example.com)")));
    QVERIFY(cleaned.contains(QStringLiteral("**bold**")));
    QVERIFY(cleaned.contains(QStringLiteral("!\u200B[open.")));

    // Nested "!![alt](url)" cannot re-form an active "![" after replacement.
    const QString nested = Companion::cleanMarkdown(QStringLiteral("!![alt](http://evil.test/x.png)"));
    QVERIFY(!nested.contains(QStringLiteral("![")));
    QVERIFY(!nested.contains(QStringLiteral("evil.test")));
}

void ClothboundTests::aiServicesLocalOverrideNeverFallsBackToCloud() {
    QTemporaryDir dir;
    Library library(dir.filePath("data"), dir.filePath("cache"));
    QVERIFY(library.open());
    qunsetenv("GEMINI_API_KEY");
    GeminiProvider gemini;
    gemini.setKey(QStringLiteral("cloud-key"));
    MemoryKeyStore keys;
    AiServices services(&gemini, &keys, library.database().connectionName());
    LocalModels local;
    services.setLocalModels(&local);

    // Cloud preset with valid Gemini key, no local model configured:
    // explicit "local" override MUST NOT fall back to cloud Gemini.
    services.setPreset(QStringLiteral("cloud"));
    services.setOverride(QStringLiteral("ask"), QStringLiteral("local"));
    QCOMPARE(services.routeFor(QStringLiteral("ask")), QString());
    QVERIFY(services.textFor(QStringLiteral("ask")) == nullptr);
    QVERIFY(services.textProviderFor(QStringLiteral("ask")) == nullptr);

    services.setOverride(QStringLiteral("search"), QStringLiteral("local"));
    QVERIFY(services.embedderProvider() == nullptr);
    QVERIFY(services.embedder() == nullptr);

    // Local preset without overrides also never falls back to cloud embedder.
    services.setOverride(QStringLiteral("ask"), QString());
    services.setOverride(QStringLiteral("search"), QString());
    services.setPreset(QStringLiteral("local"));
    QCOMPARE(services.routeFor(QStringLiteral("explain")), QString());
    QVERIFY(services.embedderProvider() == nullptr);

    // Honest loopback vs remote LAN reporting.
    LocalModels::Server loopback;
    loopback.kind = LocalModels::Ollama;
    loopback.url = QUrl(QStringLiteral("http://127.0.0.1:11434"));
    local.configure(loopback, QStringLiteral("qwen3.5:4b"));
    QVERIFY(services.localIsLoopback());
    QVERIFY(services.whereFor(QStringLiteral("ask")).contains(QStringLiteral("On this computer")));

    // Strict "local" ("This computer") preset blocks non-loopback LAN hosts unless localAllowLan is enabled.
    LocalModels::Server remote;
    remote.kind = LocalModels::Ollama;
    remote.url = QUrl(QStringLiteral("http://192.168.1.50:11434"));
    local.configure(remote, QStringLiteral("qwen3.5:4b"), QStringLiteral("qwen3-embedding:0.6b"),
                    QStringLiteral("kokoro-tts"));
    services.setLocalAllowLan(false);
    QVERIFY(!services.localIsLoopback());
    QVERIFY(!services.localAllowLan());
    QVERIFY(!local.isLocal());
    QCOMPARE(services.routeFor(QStringLiteral("ask")), QString());
    QVERIFY(services.textFor(QStringLiteral("ask")) == nullptr);
    QVERIFY(services.embedderProvider() == nullptr);
    QVERIFY(services.speechFor(QStringLiteral("studio:v1")) == nullptr);
    QVERIFY(services.whereFor(QStringLiteral("ask")).contains(QStringLiteral("192.168.1.50")));
    QVERIFY(services.whereFor(QStringLiteral("ask")).contains(QStringLiteral("Blocked")));

    // Explicit LAN opt-in allows routing in strict local mode and reports the remote host honestly.
    services.setLocalAllowLan(true);
    QVERIFY(services.localAllowLan());
    QCOMPARE(services.routeFor(QStringLiteral("ask")), QStringLiteral("local"));
    QVERIFY(services.textProviderFor(QStringLiteral("ask")) == &local);
    QVERIFY(services.embedderProvider() == &local);
    QVERIFY(services.speechFor(QStringLiteral("studio:v1")) != nullptr);
    QVERIFY(services.whereFor(QStringLiteral("ask")).contains(QStringLiteral("192.168.1.50")));
    QVERIFY(!services.whereFor(QStringLiteral("ask")).contains(QStringLiteral("Blocked")));
    services.setLocalAllowLan(false);

    // Candidate key staging, abort-after-generation, no-keyring maskedKey(), and Gemini path validation.
    {
        FakeServer geminiSrv;
        GeminiProvider stagedGemini(nullptr, geminiSrv.endpoint());
        AiServices stagedServices(&stagedGemini, nullptr, library.database().connectionName());

        // 1. Valid key accepted even without keyring: maskedKey() reflects active key.
        geminiSrv.responses.append({200, "application/json", "{\"models\":[]}"});
        QSignalSpy keySpy(&stagedServices, &AiServices::keyChecked);
        stagedServices.setKey(QStringLiteral("AIza-good-active-1234"));
        QTRY_COMPARE_WITH_TIMEOUT(keySpy.count(), 1, 5000);
        QVERIFY(keySpy.first().at(0).toBool());
        QVERIFY(stagedServices.hasKey());
        QVERIFY(stagedServices.connected());
        QVERIFY(stagedServices.maskedKey().endsWith(QStringLiteral("1234")));

        // 2. Bad candidate key must NEVER mutate active provider key during or after failed check.
        geminiSrv.responses.append({401, "application/json", "{\"error\":{\"message\":\"API_KEY_INVALID\"}}"});
        stagedServices.setKey(QStringLiteral("AIza-bad-candidate-9999"));
        QVERIFY(stagedGemini.hasKey());
        QVERIFY(stagedServices.maskedKey().endsWith(QStringLiteral("1234")));
        QTRY_COMPARE_WITH_TIMEOUT(keySpy.count(), 2, 5000);
        QVERIFY(!keySpy.last().at(0).toBool());
        QVERIFY(stagedServices.checkFailed());
        QVERIFY(stagedGemini.hasKey());
        QVERIFY(stagedServices.maskedKey().endsWith(QStringLiteral("1234")));

        // 3. Rapid setKey -> forgetKey increments generation before aborting, ignoring stale completion.
        geminiSrv.responses.append({200, "application/json", "{\"models\":[]}"});
        stagedServices.setKey(QStringLiteral("AIza-raced-key-5678"));
        stagedServices.forgetKey();
        QTest::qWait(50);
        QVERIFY(!stagedServices.hasKey());
        QCOMPARE(stagedServices.maskedKey(), QString());
        QCOMPARE(keySpy.count(), 2);

        // 4. Invalid path segments in GeminiProvider::forget() fail immediately without issuing HTTP.
        const int reqsBefore = int(geminiSrv.requests.size());
        std::unique_ptr<Ai::Reply> badVoice1(stagedGemini.forget(QStringLiteral("../evil")));
        std::unique_ptr<Ai::Reply> badVoice2(stagedGemini.forget(QStringLiteral("a/b?x=1")));
        QTRY_VERIFY(badVoice1->isFinished() && badVoice2->isFinished());
        QCOMPARE(badVoice1->error().kind, Ai::Error::Invalid);
        QCOMPARE(badVoice2->error().kind, Ai::Error::Invalid);
        QCOMPARE(int(geminiSrv.requests.size()), reqsBefore);
    }

    services.setPreset(QStringLiteral("cloud"));
    QSettings settings(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + "/settings.ini",
                       QSettings::IniFormat);
    settings.remove("ai");
    settings.remove("local/allowLan");
}

void ClothboundTests::aiServicesBudgetZeroStrictVsUnlimitedAndAskRollback() {
    QTemporaryDir dir;
    Library library(dir.filePath("data"), dir.filePath("cache"));
    QVERIFY(library.open());
    qunsetenv("GEMINI_API_KEY");
    GeminiProvider gemini;
    MemoryKeyStore keys;
    AiServices services(&gemini, &keys, library.database().connectionName());

    // $0 strict budget stops all cloud spending unless unlimitedBudget is explicitly enabled.
    services.setUnlimitedBudget(false);
    services.setBudget(0.0);
    QVERIFY(!services.fitsBudget(0.0));
    QVERIFY(!services.fitsBudget(0.001));

    services.setUnlimitedBudget(true);
    QVERIFY(services.fitsBudget(0.0));
    QVERIFY(services.fitsBudget(500.0));

    services.setUnlimitedBudget(false);
    services.setBudget(10.0);
    QVERIFY(services.fitsBudget(10.0));
    QVERIFY(!services.fitsBudget(10.01));

    // Companion::ask() rolls back orphaned user turn when the model fails.
    const QString epubPath = dir.filePath("ask.epub");
    QVERIFY(TestBooks::write(epubPath, TestBooks::epub2(png(20, 30))));
    const int bookId = library.addBookFile(epubPath);
    QVERIFY(bookId > 0);
    BookScheme scheme;
    Reader reader(&library, &scheme);
    QVERIFY(reader.openBook(bookId));
    reader.relocated({{"chapter", 0}, {"offset", 0}, {"end", 80}, {"page", 0}, {"pages", 1}});

    FakeServer server;
    server.responses.append({500, "application/json", "{\"error\":\"server exploded\"}"});
    LocalModels local;
    services.setLocalModels(&local);
    LocalModels::Server where;
    where.kind = LocalModels::Ollama;
    where.url = QUrl(server.origin());
    local.configure(where, QStringLiteral("qwen3.5:4b"));
    services.setPreset(QStringLiteral("local"));

    Companion companion(&services, &reader, library.database().connectionName());
    companion.ask(QStringLiteral("Who keeps the lantern?"));
    QTRY_VERIFY_WITH_TIMEOUT(!companion.busy(), 5000);
    QVERIFY(!companion.problem().isEmpty());
    QVERIFY(companion.conversation().isEmpty());

    QSettings(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + "/settings.ini", QSettings::IniFormat)
        .remove("ai");
}

void ClothboundTests::geminiPcmFromWavGuards32BitWraparound() {
    auto le32 = [](quint32 v) {
        QByteArray b(4, Qt::Uninitialized);
        b[0] = char(v & 0xff);
        b[1] = char((v >> 8) & 0xff);
        b[2] = char((v >> 16) & 0xff);
        b[3] = char((v >> 24) & 0xff);
        return b;
    };

    // Chunk size 0xFFFFFFF8u: naive 32-bit `at += 8 + size` would wrap back to `at` (infinite loop).
    const QByteArray wrapEven = "RIFF" + le32(32) + "WAVE" + "JUNK" + le32(0xFFFFFFF8u) + QByteArray(16, '\0');
    QVERIFY(GeminiProvider::pcmFromWav(wrapEven).isEmpty());

    // Chunk size 0xFFFFFFFFu: `size + (size & 1)` wraps 32-bit unsigned to 0.
    const QByteArray wrapOdd = "RIFF" + le32(32) + "WAVE" + "JUNK" + le32(0xFFFFFFFFu) + QByteArray(16, '\0');
    QVERIFY(GeminiProvider::pcmFromWav(wrapOdd).isEmpty());

    // Oversized data chunk size safely clamped to available bytes.
    const QByteArray tail("ABCDEFGH");
    const QByteArray clamped = "RIFF" + le32(100) + "WAVE" + "data" + le32(0xFFFFFFFFu) + tail;
    QCOMPARE(GeminiProvider::pcmFromWav(clamped), tail);
}

void ClothboundTests::localModelsStripsChunkSplitThinkTagsAndRejectsNonHttpUrls() {
    QVERIFY(!LocalModels::isHttpUrl(QUrl(QStringLiteral("file:///etc/passwd"))));
    QVERIFY(!LocalModels::isHttpUrl(QUrl(QStringLiteral("ftp://127.0.0.1:11434"))));
    QVERIFY(!LocalModels::isHttpUrl(QUrl(QStringLiteral("http://"))));
    QVERIFY(LocalModels::isHttpUrl(QUrl(QStringLiteral("http://127.0.0.1:11434"))));
    QVERIFY(LocalModels::isHttpUrl(QUrl(QStringLiteral("https://llm.example.com/v1"))));

    LocalModels local;
    LocalModels::Server badServer;
    badServer.kind = LocalModels::Ollama;
    badServer.url = QUrl(QStringLiteral("file:///tmp"));
    local.configure(badServer, QStringLiteral("qwen"));
    QVERIFY(!local.isConfigured());
    QVERIFY(local.text() == nullptr);

    QTemporaryDir dir;
    Library library(dir.filePath("data"), dir.filePath("cache"));
    QVERIFY(library.open());
    GeminiProvider gemini;
    MemoryKeyStore keys;
    AiServices services(&gemini, &keys, library.database().connectionName());
    services.setLocalModels(&local);
    services.useLocal(QStringLiteral("ollama"), QStringLiteral("file:///etc/passwd"), QStringLiteral("qwen"), {});
    QVERIFY(!services.hasLocal());

    // Chunk-split <think>...</think> across Ollama NDJSON stream lines.
    FakeServer server;
    LocalModels::Server where;
    where.kind = LocalModels::Ollama;
    where.url = QUrl(server.origin());
    local.configure(where, QStringLiteral("qwen3.5:4b"));
    server.responses.append({200, "application/x-ndjson",
                             "{\"message\":{\"content\":\"<th\"},\"done\":false}\n"
                             "{\"message\":{\"content\":\"ink>secret \"},\"done\":false}\n"
                             "{\"message\":{\"content\":\"plan</th\"},\"done\":false}\n"
                             "{\"message\":{\"content\":\"ink>\\n\\nFinal \"},\"done\":false}\n"
                             "{\"message\":{\"content\":\"answer.\"},\"done\":false}\n"
                             "{\"message\":{\"content\":\"\"},\"done\":true,\"eval_count\":5}\n"});
    Ai::TextRequest req;
    req.stream = true;
    req.messages = {{true, QStringLiteral("Hi")}};
    Ai::Reply *reply = local.generate(req);
    QString streamed;
    connect(reply, &Ai::Reply::textReceived, this, [&](const QString &delta) {
        QVERIFY2(!delta.contains(QStringLiteral("think")), qPrintable(delta));
        QVERIFY2(!delta.contains(QStringLiteral("secret")), qPrintable(delta));
        QVERIFY2(!delta.contains(QStringLiteral("plan")), qPrintable(delta));
        streamed += delta;
    });
    QSignalSpy done(reply, &Ai::Reply::finished);
    QVERIFY(done.wait(3000));
    QVERIFY(!reply->error());
    QCOMPARE(streamed, QStringLiteral("Final answer."));
    QCOMPARE(reply->text(), QStringLiteral("Final answer."));

    // Non-<think> leading "<..." prefix is flushed intact without loss.
    server.responses.append({200, "application/x-ndjson",
                             "{\"message\":{\"content\":\"<em\"},\"done\":false}\n"
                             "{\"message\":{\"content\":\"phasis>\"},\"done\":false}\n"
                             "{\"message\":{\"content\":\"\"},\"done\":true}\n"});
    Ai::Reply *nonThink = local.generate(req);
    QString nonThinkStreamed;
    connect(nonThink, &Ai::Reply::textReceived, this, [&](const QString &d) { nonThinkStreamed += d; });
    QSignalSpy done2(nonThink, &Ai::Reply::finished);
    QVERIFY(done2.wait(3000));
    QCOMPARE(nonThinkStreamed, QStringLiteral("<emphasis>"));
    QCOMPARE(nonThink->text(), QStringLiteral("<emphasis>"));
}

void ClothboundTests::passageIndexSplitsMinifiedSingleLineEpub() {
    QString minified;
    for (int i = 0; i < 120; ++i)
        minified += QStringLiteral("The lantern shone brightly over the dark harbor #%1. ").arg(i);
    minified = minified.trimmed();
    QVERIFY(!minified.contains(QLatin1Char('\n')));

    const QList<PassageIndex::Passage> passages = PassageIndex::split(2, minified, 400);
    QVERIFY(passages.size() >= 12);
    for (int i = 0; i < passages.size(); ++i) {
        const auto &p = passages[i];
        QCOMPARE(p.chapter, 2);
        QVERIFY2(p.text.size() <= 400, qPrintable(QString::number(p.text.size())));
        QCOMPARE(minified.mid(p.start, p.end - p.start), p.text);
        if (i + 1 < passages.size())
            QVERIFY2(p.text.endsWith(QLatin1Char('.')), qPrintable(p.text));
    }

    // Single-line paragraph without sentence punctuation splits cleanly at word boundaries.
    QString words;
    for (int i = 0; i < 200; ++i)
        words += QStringLiteral("harborlight ");
    words = words.trimmed();
    const QList<PassageIndex::Passage> wordPassages = PassageIndex::split(0, words, 250);
    QVERIFY(wordPassages.size() >= 8);
    for (const auto &p : wordPassages) {
        QVERIFY(p.text.size() <= 250);
        QCOMPARE(words.mid(p.start, p.end - p.start), p.text);
        QVERIFY(p.text.startsWith(QStringLiteral("harborlight")));
        QVERIFY(p.text.endsWith(QStringLiteral("harborlight")));
    }
}

void ClothboundTests::companionHistoryFollowsScopeAndPosition_data() {
    QTest::addColumn<QString>("transition");
    for (const char *name : {"scope", "mode", "chapter", "page"})
        QTest::newRow(name) << QString::fromLatin1(name);
}

void ClothboundTests::companionHistoryFollowsScopeAndPosition() {
    QFETCH(QString, transition);
    QTemporaryDir dir;
    const QString path = dir.filePath("story.epub");
    QVERIFY(TestBooks::write(path, TestBooks::epub2(png(16, 16))));
    Library library(dir.filePath("data"), dir.filePath("cache"));
    QVERIFY(library.open());
    const int id = library.addBookFile(path);
    const QString connection = library.database().connectionName();
    BookScheme scheme;
    Reader reader(&library, &scheme);
    QVERIFY(reader.openBook(id));
    auto move = [&](int chapter, int start, int end) {
        reader.relocated({{"chapter", chapter}, {"offset", start}, {"end", end}, {"page", 0}, {"pages", 2}});
    };
    move(0, 0, 45);
    ControlledProvider provider("gemini");
    MemoryKeyStore keys;
    AiServices services(&provider, &keys, connection);
    const QString previousPreset = services.preset();
    auto restore = qScopeGuard([&] { services.setPreset(previousPreset); });
    services.setPreset("cloud");
    Companion companion(&services, &reader, connection);
    companion.setReadingMode("fiction");
    const bool broad = transition == "scope" || transition == "mode";
    if (broad)
        companion.setReadingMode("study");
    else if (transition == "chapter")
        move(1, 0, 30);
    else
        move(0, 45, 85);
    companion.ask("PRIVATE_QUESTION about the ending");
    QTRY_COMPARE_WITH_TIMEOUT(provider.questions.size(), 1, 5000);
    provider.replies.last()->answer("PRIVATE_ANSWER from a later page.");
    QTRY_VERIFY_WITH_TIMEOUT(!companion.busy(), 5000);
    QCOMPARE(companion.conversation().size(), 2);

    QSignalSpy changed(&companion, &Companion::conversationChanged);
    if (transition == "scope")
        companion.setScope("upto");
    else if (transition == "mode")
        companion.setReadingMode("fiction");
    else
        move(0, 0, 45);
    const auto hiddenView = companion.conversation();
    const int notifications = changed.count();
    companion.ask("What do I know so far?");
    QTRY_COMPARE_WITH_TIMEOUT(provider.questions.size(), 2, 5000);
    const auto request = provider.questions.last();
    QString prompt = request.system;
    for (const auto &message : request.messages)
        prompt += message.text;
    QVERIFY(prompt.contains("What do I know so far?"));
    QVERIFY(!prompt.contains("PRIVATE_QUESTION") && !prompt.contains("PRIVATE_ANSWER"));
    QVERIFY(hiddenView.isEmpty());
    QVERIFY(notifications > 0);
    provider.replies.last()->answer("Only the opening is known.");
    QTRY_VERIFY_WITH_TIMEOUT(!companion.busy(), 5000);
    QCOMPARE(companion.conversation().size(), 2);
    const auto saved = CompanionStore(connection).loadConversation(id);
    QCOMPARE(saved.size(), 4);
    QCOMPARE(saved.at(1).text, QStringLiteral("PRIVATE_ANSWER from a later page."));

    // A fresh instance reads from disk. Widening the scope or reading forward
    // must recover the original question, answer and the new earlier exchange.
    Companion reloaded(&services, &reader, connection);
    reloaded.setScope("upto");
    QCOMPARE(reloaded.conversation().size(), 2);
    if (broad)
        reloaded.setScope("book");
    else if (transition == "chapter")
        move(1, 0, 30);
    else
        move(0, 45, 85);
    QCOMPARE(reloaded.conversation().size(), 4);
    QCOMPARE(reloaded.conversation().at(1).toMap()["text"].toString(), saved.at(1).text);
    reloaded.newConversation();
    QVERIFY(CompanionStore(connection).loadConversation(id).isEmpty());
}

void ClothboundTests::companionScopeChangeCancelsStreamingAnswer() {
    QTemporaryDir dir;
    const QString path = dir.filePath("story.epub");
    QVERIFY(TestBooks::write(path, TestBooks::epub2(png(16, 16))));
    Library library(dir.filePath("data"), dir.filePath("cache"));
    QVERIFY(library.open());
    const int id = library.addBookFile(path);
    const QString connection = library.database().connectionName();
    BookScheme scheme;
    Reader reader(&library, &scheme);
    QVERIFY(reader.openBook(id));
    reader.relocated({{"chapter", 0}, {"offset", 0}, {"end", 45}, {"page", 0}, {"pages", 2}});
    ControlledProvider provider("gemini");
    MemoryKeyStore keys;
    AiServices services(&provider, &keys, connection);
    const QString previousPreset = services.preset();
    auto restore = qScopeGuard([&] { services.setPreset(previousPreset); });
    services.setPreset("cloud");
    Companion companion(&services, &reader, connection);
    companion.setReadingMode("study");
    companion.ask("Reveal the ending");
    QTRY_COMPARE_WITH_TIMEOUT(provider.questions.size(), 1, 5000);
    provider.replies.last()->stream("PRIVATE_PARTIAL");
    QVERIFY(companion.answer().contains("PRIVATE_PARTIAL"));
    companion.setScope("upto");
    QVERIFY(!companion.busy());
    QVERIFY(companion.answer().isEmpty());
    QVERIFY(companion.subject().isEmpty());
    QVERIFY(!companion.canRetry());
    QVERIFY(companion.conversation().isEmpty());
    QCOMPARE(services.reservedBudget(), 0.0);
    companion.retry();
    QVERIFY(!companion.busy());
}

void ClothboundTests::companionPersistsThreadsWhosWhoCascadesAndGuardsSpoilers() {
    QTemporaryDir dir;
    const QString epubPath = dir.filePath("story.epub");
    const QByteArray opf =
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
        "<package version=\"2.0\" xmlns=\"http://www.idpf.org/2007/opf\">\n"
        "  <metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">\n"
        "    <dc:title>Harbor Mystery</dc:title><dc:creator>Ada Marsh</dc:creator><dc:language>en</dc:language>\n"
        "  </metadata>\n"
        "  <manifest>\n"
        "    <item id=\"c1\" href=\"c1.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
        "    <item id=\"c2\" href=\"c2.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
        "  </manifest>\n"
        "  <spine><itemref idref=\"c1\"/><itemref idref=\"c2\"/></spine>\n"
        "</package>";
    QVERIFY(TestBooks::write(
        epubPath,
        TestBooks::epub({
            {"OEBPS/content.opf", opf},
            {"OEBPS/c1.xhtml",
             TestBooks::chapter("Ch 1", "<p>Ada Marsh lit the brass lantern at dusk along the pier.</p>")},
            {"OEBPS/c2.xhtml",
             TestBooks::chapter("Ch 2", "<p>Captain Reed arrived aboard the silver cutter at dawn.</p>")},
        })));

    const QString settingsPath =
        QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + QStringLiteral("/settings.ini");
    auto restorePreset = qScopeGuard([&] {
        QSettings s(settingsPath, QSettings::IniFormat);
        s.remove(QStringLiteral("ai/preset"));
    });

    Library library(dir.filePath("data"), dir.filePath("cache"));
    QVERIFY(library.open());
    const int bookId = library.addBookFile(epubPath);
    QVERIFY(bookId > 0);
    BookScheme scheme;
    Reader reader(&library, &scheme);
    QVERIFY(reader.openBook(bookId));
    reader.relocated({{"chapter", 0}, {"offset", 0}, {"end", 55}, {"page", 0}, {"pages", 1}});

    FakeServer server;
    GeminiProvider gemini;
    MemoryKeyStore keys;
    AiServices services(&gemini, &keys, library.database().connectionName());
    LocalModels local;
    LocalModels::Server where;
    where.kind = LocalModels::Ollama;
    where.url = QUrl(server.origin());
    local.configure(where, QStringLiteral("qwen3.5:4b"));
    services.setLocalModels(&local);
    services.setPreset(QStringLiteral("local"));

    Companion companion(&services, &reader, library.database().connectionName());

    // 1. Ask persists conversation turns + passage citations to SQLite `companion_threads`.
    server.responses.append({200, "application/x-ndjson",
                             "{\"message\":{\"content\":\"Ada Marsh keeps the brass lantern.\"},\"done\":false}\n"
                             "{\"message\":{\"content\":\"\"},\"done\":true}\n"});
    companion.ask(QStringLiteral("Who lit the brass lantern?"));
    QTRY_VERIFY_WITH_TIMEOUT(!companion.busy(), 5000);
    QVERIFY2(companion.problem().isEmpty(), qPrintable(companion.problem()));
    QCOMPARE(companion.conversation().size(), 2);
    QCOMPARE(companion.conversation()[0].toMap().value(QStringLiteral("text")).toString(),
             QStringLiteral("Who lit the brass lantern?"));
    QCOMPARE(companion.conversation()[1].toMap().value(QStringLiteral("text")).toString(),
             QStringLiteral("Ada Marsh keeps the brass lantern."));
    QVERIFY(!companion.conversation()[1].toMap().value(QStringLiteral("sources")).toList().isEmpty());

    // A fresh Companion instance restores the persisted Ask thread from SQLite.
    {
        Companion restored(&services, &reader, library.database().connectionName());
        QCOMPARE(restored.conversation().size(), 2);
        QCOMPARE(restored.conversation()[1].toMap().value(QStringLiteral("text")).toString(),
                 QStringLiteral("Ada Marsh keeps the brass lantern."));
        QVERIFY(!restored.conversation()[1].toMap().value(QStringLiteral("sources")).toList().isEmpty());
    }

    // 2. Who's Who persists checkpoints to `companion_whoswho` with first-seen jump metadata.
    const QByteArray ch0Who =
        "{\"message\":{\"content\":\"{\\\"people\\\":[{\\\"name\\\":\\\"Ada Marsh\\\",\\\"also\\\":\\\"\\\","
        "\\\"who\\\":\\\"Lantern keeper.\\\",\\\"chapter\\\":\\\"Chapter 1\\\"}]}\"},\"done\":true}\n";
    server.responses.append({200, "application/x-ndjson", ch0Who});
    companion.whosWho();
    QTRY_VERIFY_WITH_TIMEOUT(!companion.busy(), 5000);
    QVERIFY(companion.peopleLoaded());
    QCOMPARE(companion.peopleChapter(), 0);
    QCOMPARE(companion.people().size(), 1);
    QCOMPARE(companion.people().first().toMap().value(QStringLiteral("chapterIndex")).toInt(), 0);
    QCOMPARE(companion.people().first().toMap().value(QStringLiteral("offset")).toLongLong(), qint64(0));

    // Advance to chapter 1 and save a second Who's Who checkpoint with Captain Reed.
    reader.relocated({{"chapter", 1}, {"offset", 0}, {"end", 55}, {"page", 0}, {"pages", 1}});
    const QByteArray ch1Who =
        "{\"message\":{\"content\":\"{\\\"people\\\":[{\\\"name\\\":\\\"Ada Marsh\\\",\\\"also\\\":\\\"\\\","
        "\\\"who\\\":\\\"Lantern keeper.\\\",\\\"chapter\\\":\\\"Chapter 1\\\"},"
        "{\\\"name\\\":\\\"Captain Reed\\\",\\\"also\\\":\\\"\\\","
        "\\\"who\\\":\\\"Cutter captain.\\\",\\\"chapter\\\":\\\"Chapter 2\\\"}]}\"},\"done\":true}\n";
    server.responses.append({200, "application/x-ndjson", ch1Who});
    companion.whosWho();
    QTRY_VERIFY_WITH_TIMEOUT(!companion.busy(), 5000);
    QCOMPARE(companion.peopleChapter(), 1);
    QCOMPARE(companion.people().size(), 2);

    // Cold reload at chapter 1 hits SQLite checkpoint with zero network calls.
    const int reqCountBefore = int(server.requests.size());
    {
        Companion reloaded(&services, &reader, library.database().connectionName());
        QVERIFY(reloaded.peopleLoaded());
        QCOMPARE(reloaded.peopleChapter(), 1);
        QCOMPARE(reloaded.people().size(), 2);
        reloaded.whosWho();
        QVERIFY(!reloaded.busy());
        QCOMPARE(int(server.requests.size()), reqCountBefore);
    }

    // 3. Backward-nav spoiler guard: jumping back to chapter 0 hides chapter 1's Captain Reed.
    reader.relocated({{"chapter", 0}, {"offset", 0}, {"end", 55}, {"page", 0}, {"pages", 1}});
    QVERIFY(companion.peopleLoaded());
    QCOMPARE(companion.peopleChapter(), 0);
    QCOMPARE(companion.people().size(), 1);
    QCOMPARE(companion.people().first().toMap().value(QStringLiteral("name")).toString(),
             QStringLiteral("Ada Marsh"));

    // Navigating before the earliest saved offset (end=10 < saved offset 55) clears Who's Who completely.
    reader.relocated({{"chapter", 0}, {"offset", 0}, {"end", 10}, {"page", 0}, {"pages", 1}});
    QVERIFY(!companion.peopleLoaded());
    QVERIFY(companion.people().isEmpty());

    // 4. AFTER DELETE ON books trigger cascades cleanup to companion_threads and companion_whoswho.
    auto countRows = [&](const QString &table) {
        QSqlQuery q(library.database());
        q.prepare(QStringLiteral("SELECT COUNT(*) FROM %1 WHERE book_id = ?").arg(table));
        q.addBindValue(bookId);
        return (q.exec() && q.next()) ? q.value(0).toInt() : -1;
    };
    QCOMPARE(countRows(QStringLiteral("companion_threads")), 2);
    QCOMPARE(countRows(QStringLiteral("companion_whoswho")), 2);

    QSqlQuery delBook(library.database());
    delBook.prepare(QStringLiteral("DELETE FROM books WHERE id = ?"));
    delBook.addBindValue(bookId);
    QVERIFY(delBook.exec());

    QCOMPARE(countRows(QStringLiteral("companion_threads")), 0);
    QCOMPARE(countRows(QStringLiteral("companion_whoswho")), 0);
}

void ClothboundTests::hybridSearchRrfSentenceSpanAndSpoilerFree() {
    // 1. PassageIndex::fuseHybrid() RRF blending + matchKind classification + edge cases.
    const QList<PassageIndex::Passage> passages{
        {0, 0, 50, QStringLiteral("She calibrated the brass astrolabe for nocturnal navigation.")},
        {0, 60, 120, QStringLiteral("They sailed under bright constellations across calm water.")},
        {0, 130, 180, QStringLiteral("An antique astrolabe sat dusty on the library shelf.")},
        {0, 190, 240, QStringLiteral("Morning bread baked slowly inside the quiet village oven.")},
    };
    const QList<double> cosines{0.85, 0.90, 0.10, 0.05};
    const QList<PassageIndex::Hit> fused =
        PassageIndex::fuseHybrid(passages, cosines, QStringLiteral("astrolabe navigation"), 4, 0.25);
    QCOMPARE(fused.size(), 3);  // passage 3 excluded (low cosine + zero BM25)
    // Passage 0 has both strong semantic (#2) and #1 lexical BM25 -> wins RRF over semantic-only passage 1!
    QCOMPARE(fused[0].passage.start, qint64(0));
    QCOMPARE(fused[0].matchKind, QStringLiteral("hybrid"));
    QVERIFY(fused[0].semantic > 0.8 && fused[0].lexical > 0.0);
    // Semantic-only passage 1 & lexical-only passage 2 both surface with proper matchKind.
    QCOMPARE(fused[1].passage.start, qint64(60));
    QCOMPARE(fused[1].matchKind, QStringLiteral("semantic"));
    QCOMPARE(fused[1].lexical, 0.0);
    QCOMPARE(fused[2].passage.start, qint64(130));
    QCOMPARE(fused[2].matchKind, QStringLiteral("lexical"));
    QVERIFY(fused[2].lexical > 0.0);
    // Edge cases.
    QVERIFY(PassageIndex::fuseHybrid(passages, {0.5}, QStringLiteral("astrolabe"), 4).isEmpty());
    QVERIFY(PassageIndex::fuseHybrid({}, {}, QStringLiteral("astrolabe"), 4).isEmpty());
    QVERIFY(PassageIndex::fuseHybrid(passages, cosines, QStringLiteral("astrolabe"), 0).isEmpty());

    // 2. BookSearch::sentenceSpan() keeps abbreviations intact, picks best sentence, and caps long spans.
    const QString chText = QStringLiteral(
        "Dr. Wells examined the brass astrolabe at noon. Meanwhile Mr. Hyde waited quietly outside the gate. "
        "The dense harbor fog thickened rapidly before midnight.");
    const auto s1 = BookSearch::sentenceSpan(chText, 0, chText.size(), QStringLiteral("astrolabe"));
    QCOMPARE(chText.mid(s1.first, s1.second - s1.first),
             QStringLiteral("Dr. Wells examined the brass astrolabe at noon."));
    const auto s3 = BookSearch::sentenceSpan(chText, 0, chText.size(), QStringLiteral("harbor fog"));
    QCOMPARE(chText.mid(s3.first, s3.second - s3.first),
             QStringLiteral("The dense harbor fog thickened rapidly before midnight."));
    // Short sentence (<45 chars) coalesces with following sentence when total <= 240.
    const QString shortPair = QStringLiteral("The key vanished. Nobody saw who unlocked the iron chest.");
    const auto sp = BookSearch::sentenceSpan(shortPair, 0, shortPair.size(), QStringLiteral("key"));
    QCOMPARE(shortPair.mid(sp.first, sp.second - sp.first), shortPair);
    // Overlong punctuationless text caps cleanly <= 240 chars on a word boundary.
    QString longRun;
    for (int i = 0; i < 45; ++i)
        longRun += QStringLiteral("harborlight ");
    longRun = longRun.trimmed();
    const auto capped = BookSearch::sentenceSpan(longRun, 0, longRun.size(), QStringLiteral("harborlight"));
    QVERIFY(capped.second - capped.first <= 240);
    QVERIFY(longRun.mid(capped.first, capped.second - capped.first).endsWith(QStringLiteral("harborlight")));

    // 3. BookSearch::spoilerFree restricts semantic search strictly up to the reader's current place.
    QTemporaryDir dir;
    const QString epubPath = dir.filePath("spoiler.epub");
    const QByteArray opf =
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
        "<package version=\"2.0\" xmlns=\"http://www.idpf.org/2007/opf\">\n"
        "  <metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><dc:title>Vault</dc:title><dc:language>en</dc:language></metadata>\n"
        "  <manifest>\n"
        "    <item id=\"c1\" href=\"c1.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
        "    <item id=\"c2\" href=\"c2.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
        "  </manifest>\n"
        "  <spine><itemref idref=\"c1\"/><itemref idref=\"c2\"/></spine>\n"
        "</package>";
    QVERIFY(TestBooks::write(
        epubPath,
        TestBooks::epub({
            {"OEBPS/content.opf", opf},
            {"OEBPS/c1.xhtml", TestBooks::chapter("Ch 1", "<p>A quiet morning over the misty harbor pier.</p>")},
            {"OEBPS/c2.xhtml",
             TestBooks::chapter("Ch 2", "<p>The secret sapphire treasure lay hidden beneath the clocktower.</p>")},
        })));

    const QString settingsPath =
        QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + QStringLiteral("/settings.ini");
    auto restoreSettings = qScopeGuard([&] {
        QSettings s(settingsPath, QSettings::IniFormat);
        s.remove(QStringLiteral("ai/preset"));
        s.remove(QStringLiteral("search/spoilerFree"));
    });

    Library library(dir.filePath("data"), dir.filePath("cache"));
    QVERIFY(library.open());
    const int bookId = library.addBookFile(epubPath);
    QVERIFY(bookId > 0);
    BookScheme scheme;
    Reader reader(&library, &scheme);
    QVERIFY(reader.openBook(bookId));
    reader.relocated({{"chapter", 0}, {"offset", 0}, {"end", 46}, {"page", 0}, {"pages", 1}});

    FakeServer server;
    GeminiProvider gemini;
    MemoryKeyStore keys;
    AiServices services(&gemini, &keys, library.database().connectionName());
    LocalModels local;
    LocalModels::Server where;
    where.kind = LocalModels::Ollama;
    where.url = QUrl(server.origin());
    local.configure(where, QStringLiteral("qwen3.5:4b"), QStringLiteral("qwen3-embedding:0.6b"));
    services.setLocalModels(&local);
    services.setPreset(QStringLiteral("local"));

    BookSearch search(&reader);
    search.setMeaning(&services, library.database().connectionName());
    QVERIFY(search.canSearchByMeaning());
    search.setByMeaning(true);
    search.setSpoilerFree(true);
    QVERIFY(search.spoilerFree());

    // Build chapter 0 (1 passage) + query embedding; chapter 1 must NOT appear.
    server.responses.append({200, "application/json", "{\"embeddings\":[[1,0]]}"});
    server.responses.append({200, "application/json", "{\"embeddings\":[[0,1]]}"});
    search.find(QStringLiteral("sapphire treasure"));
    QTRY_VERIFY_WITH_TIMEOUT(!search.searching(), 5000);
    QCOMPARE(search.count(), 0);

    // Disabling spoilerFree re-runs the search across the full book and finds chapter 1!
    server.responses.append({200, "application/json", "{\"embeddings\":[[0,1]]}"});  // embeds chapter 1 passage
    server.responses.append({200, "application/json", "{\"embeddings\":[[0,1]]}"});  // query embedding
    search.setSpoilerFree(false);
    QTRY_VERIFY_WITH_TIMEOUT(!search.searching() && search.count() > 0, 5000);
    QCOMPARE(search.results().first().toMap().value(QStringLiteral("chapter")).toInt(), 1);
    QVERIFY(search.results().first().toMap().value(QStringLiteral("match")).toString().contains(
        QStringLiteral("sapphire")));
    QCOMPARE(search.results().first().toMap().value(QStringLiteral("matchKind")).toString(),
             QStringLiteral("hybrid"));
}

void ClothboundTests::localModelsNormalizesProxyUrlsAndParsesContextWindow() {
    // 1. normalizeServerUrl() preserves reverse-proxy prefixes while stripping API suffixes/query/fragment.
    QCOMPARE(LocalModels::normalizeServerUrl(QUrl(QStringLiteral("http://127.0.0.1:11434/api/tags"))).toString(),
             QStringLiteral("http://127.0.0.1:11434"));
    QCOMPARE(LocalModels::normalizeServerUrl(
                 QUrl(QStringLiteral("https://proxy.example.com/ollama/v1/chat/completions?foo=1#bar")))
                 .toString(),
             QStringLiteral("https://proxy.example.com/ollama"));
    QCOMPARE(LocalModels::normalizeServerUrl(QUrl(QStringLiteral("https://proxy.example.com/llm/v1/"))).toString(),
             QStringLiteral("https://proxy.example.com/llm"));
    QCOMPARE(LocalModels::normalizeServerUrl(QUrl(QStringLiteral("https://proxy.example.com/llama/props"))).toString(),
             QStringLiteral("https://proxy.example.com/llama"));
    QCOMPARE(LocalModels::normalizeServerUrl(QUrl(QStringLiteral("http://localhost:8080/nested/sub/v1/models")))
                 .toString(),
             QStringLiteral("http://localhost:8080/nested/sub"));

    // 2. parseContextWindow() prefers Ollama runtime `num_ctx` over architectural max `model_info`,
    //    and falls back to `model_info` when `num_ctx` is absent.
    const QJsonObject ollamaModelInfo{
        {"model_info", QJsonObject{{"qwen3.context_length", 131072}, {"general.architecture", "qwen3"}}},
        {"parameters", "num_ctx 4096\ntemperature 0.7"},
    };
    QCOMPARE(LocalModels::parseContextWindow(LocalModels::Ollama, ollamaModelInfo), 4096);

    const QJsonObject ollamaModelInfoOnly{
        {"model_info", QJsonObject{{"qwen3.context_length", 131072}, {"general.architecture", "qwen3"}}},
        {"parameters", "temperature 0.7"},
    };
    QCOMPARE(LocalModels::parseContextWindow(LocalModels::Ollama, ollamaModelInfoOnly), 131072);

    const QJsonObject ollamaParamsOnly{{"parameters", "stop <|end|>\nnum_ctx 16384\n"}};
    QCOMPARE(LocalModels::parseContextWindow(LocalModels::Ollama, ollamaParamsOnly), 16384);

    const QJsonObject ollamaTopFallback{{"context_length", 8192}};
    QCOMPARE(LocalModels::parseContextWindow(LocalModels::Ollama, ollamaTopFallback), 8192);

    const QJsonObject llamaProps{{"default_generation_settings", QJsonObject{{"n_ctx", 65536}}}};
    QCOMPARE(LocalModels::parseContextWindow(LocalModels::LlamaCpp, llamaProps), 65536);

    const QJsonObject llamaTop{{"n_ctx", 4096}};
    QCOMPARE(LocalModels::parseContextWindow(LocalModels::LlamaCpp, llamaTop), 4096);
    QCOMPARE(LocalModels::parseContextWindow(LocalModels::Generic, llamaProps), 0);
    QCOMPARE(LocalModels::parseContextWindow(LocalModels::Ollama, QJsonObject{}), 0);

    // 2b. ServerFinder probes both IPv4 127.0.0.1 and IPv6 [::1] loopback addresses.
    const QList<QUrl> places = ServerFinder::usualPlaces();
    QVERIFY(places.contains(QUrl(QStringLiteral("http://127.0.0.1:11434"))));
    QVERIFY(places.contains(QUrl(QStringLiteral("http://[::1]:11434"))));

    // 2c. Linux LocalSetup::installCommandFor covers Flatpak, installed systemd, Omarchy, Arch, and generic Linux.
    QCOMPARE(LocalSetup::installCommandFor(false, true, true, true, QStringLiteral("ollama-cuda")),
             QStringLiteral("curl -fsSL https://ollama.com/install.sh | sh"));
    QCOMPARE(LocalSetup::installCommandFor(true, false, true, true, QStringLiteral("ollama")),
             QStringLiteral("sudo systemctl enable --now ollama"));
    QCOMPARE(LocalSetup::installCommandFor(false, false, true, true, QStringLiteral("ollama-cuda")),
             QStringLiteral("omarchy-pkg-add ollama-cuda && sudo systemctl enable --now ollama"));
    QCOMPARE(LocalSetup::installCommandFor(false, false, false, true, QStringLiteral("ollama-vulkan")),
             QStringLiteral("sudo pacman -S --needed ollama-vulkan && sudo systemctl enable --now ollama"));
    QCOMPARE(LocalSetup::installCommandFor(false, false, false, false, QStringLiteral("ollama")),
             QStringLiteral("curl -fsSL https://ollama.com/install.sh | sh"));

    // 3. Live reverse-proxy path preservation + queryContextWindow() against FakeServer.
    FakeServer server;
    LocalModels local;
    LocalModels::Server proxyOllama;
    proxyOllama.kind = LocalModels::Ollama;
    proxyOllama.url = QUrl(server.origin() + QStringLiteral("/proxy/ollama/v1/chat/completions"));
    local.configure(proxyOllama, QStringLiteral("qwen3.5:4b"));
    QCOMPARE(local.server().url.path(), QStringLiteral("/proxy/ollama"));

    server.responses.append({200, "application/json", "{\"models\":[{\"name\":\"qwen3.5:4b\"}]}"});
    Ai::Reply *checkReply = local.check();
    QTRY_VERIFY(checkReply->isFinished());
    QVERIFY(!checkReply->error());
    QCOMPARE(server.requests.last().path, QStringLiteral("/proxy/ollama/api/tags"));

    server.responses.append({200, "application/json", "{\"model_info\":{\"qwen3.context_length\":16384}}"});
    QSignalSpy ctxSpy(&local, &LocalModels::contextWindowChanged);
    local.queryContextWindow();
    QTRY_COMPARE(ctxSpy.count(), 1);
    QCOMPARE(server.requests.last().path, QStringLiteral("/proxy/ollama/api/show"));
    QCOMPARE(local.reportedContextWindow(), 16384);
    QCOMPARE(local.contextWindow(false), 16384);
    QCOMPARE(local.contextWindow(true), 8192);  // fast tier caps at min(8192, reported)

    // Oversized (>1 MiB) probe response is bounded on readyRead and ignored without mutating contextWindow.
    const QByteArray hugeProps = "{\"default_generation_settings\":{\"n_ctx\":99999,\"pad\":\"" +
                                 QByteArray(1100 * 1024, 'x') + "\"}}";
    LocalModels::Server llamaServer;
    llamaServer.kind = LocalModels::LlamaCpp;
    llamaServer.url = QUrl(server.origin() + QStringLiteral("/edge/llama/props"));
    local.configure(llamaServer, QStringLiteral("gemma-3"));
    server.responses.append({200, "application/json", hugeProps});
    local.queryContextWindow();
    QTRY_VERIFY_WITH_TIMEOUT(server.requests.last().path == QByteArray("/edge/llama/props"), 3000);
    QTest::qWait(80);
    QCOMPARE(local.reportedContextWindow(), 0);

    server.responses.append({200, "application/json", "{\"default_generation_settings\":{\"n_ctx\":12288}}"});
    local.queryContextWindow();
    QTRY_COMPARE(local.reportedContextWindow(), 12288);
    QCOMPARE(server.requests.last().path, QStringLiteral("/edge/llama/props"));
    QCOMPARE(local.contextWindow(false), 12288);
}

void ClothboundTests::wave4MultimodalPayloadsAndVisionErrors() {
    const QByteArray samplePng = png(48, 32);
    const QString expectedBase64 = QString::fromLatin1(samplePng.toBase64());

    // 1. GeminiProvider::textBody() attaches inline base64 image part to the LAST user turn.
    {
        Ai::TextRequest req;
        req.feature = QStringLiteral("ask");
        req.system = QStringLiteral("Be concise.");
        req.stream = true;
        req.imagePng = samplePng;
        req.messages = {
            {true, QStringLiteral("Earlier question")},
            {false, QStringLiteral("Earlier answer")},
            {true, QStringLiteral("Explain this equation")},
        };
        const QJsonObject body = GeminiProvider::textBody(req, QStringLiteral("gemini-2.5-flash"));
        QVERIFY(body.value(QStringLiteral("stream")).toBool());
        const QJsonArray input = body.value(QStringLiteral("input")).toArray();
        QCOMPARE(input.size(), 3);
        QCOMPARE(input[0].toObject().value(QStringLiteral("content")).toArray().size(), 1);
        const QJsonArray lastContent = input[2].toObject().value(QStringLiteral("content")).toArray();
        QCOMPARE(lastContent.size(), 2);
        QCOMPARE(lastContent[0].toObject().value(QStringLiteral("type")).toString(), QStringLiteral("text"));
        QCOMPARE(lastContent[0].toObject().value(QStringLiteral("text")).toString(),
                 QStringLiteral("Explain this equation"));
        const QJsonObject imgPart = lastContent[1].toObject();
        QCOMPARE(imgPart.value(QStringLiteral("type")).toString(), QStringLiteral("image"));
        QCOMPARE(imgPart.value(QStringLiteral("mime_type")).toString(), QStringLiteral("image/png"));
        QCOMPARE(imgPart.value(QStringLiteral("data")).toString(), expectedBase64);

        // Image-only request with no user messages still emits a valid user_input turn.
        Ai::TextRequest imageOnly;
        imageOnly.imagePng = samplePng;
        const QJsonObject onlyBody = GeminiProvider::textBody(imageOnly, QStringLiteral("gemini-2.5-flash"));
        const QJsonArray onlyInput = onlyBody.value(QStringLiteral("input")).toArray();
        QCOMPARE(onlyInput.size(), 1);
        QCOMPARE(onlyInput[0].toObject().value(QStringLiteral("content")).toArray()[0].toObject().value(QStringLiteral("type")).toString(),
                 QStringLiteral("image"));
    }

    // 2. GeminiProvider::generate() streams SSE multimodal response cleanly.
    {
        FakeServer server;
        const QByteArray sse =
            "event: step.delta\n"
            "data: {\"delta\":{\"type\":\"text\",\"text\":\"Euler's identity \"}}\n\n"
            "event: step.delta\n"
            "data: {\"delta\":{\"type\":\"text\",\"text\":\"holds.\"}}\n\n"
            "event: interaction.completed\n"
            "data: {\"interaction\":{\"usage\":{\"total_input_tokens\":42,\"total_output_tokens\":9}}}\n\n";
        server.responses.append({200, "text/event-stream", sse});

        GeminiProvider gemini(nullptr, server.endpoint());
        gemini.setKey(QStringLiteral("test-key"));
        Ai::TextRequest req;
        req.feature = QStringLiteral("ask");
        req.stream = true;
        req.imagePng = samplePng;
        req.messages = {{true, QStringLiteral("What is shown?")}};
        Ai::Reply *reply = gemini.generate(req);
        QString streamed;
        QObject::connect(reply, &Ai::Reply::textReceived, [&](const QString &d) { streamed += d; });
        QTRY_VERIFY_WITH_TIMEOUT(reply->isFinished(), 5000);
        QVERIFY(!reply->error());
        QCOMPARE(streamed, QStringLiteral("Euler's identity holds."));
        QCOMPARE(reply->usage().inputTokens, qint64(42));
        QCOMPARE(server.requests.size(), 1);
        QVERIFY(server.requests.first().body.contains(samplePng.toBase64()));
        delete reply;
    }

    // 3. LocalModels::chatBody(): Ollama uses native /api/chat `images` + `options.num_ctx`,
    //    while OpenAI-compatible servers use OpenAI content array (text + image_url data URI).
    {
        Ai::TextRequest req;
        req.feature = QStringLiteral("ask");
        req.stream = true;
        req.imagePng = samplePng;
        req.messages = {{true, QStringLiteral("Convert to LaTeX")}};
        const QString expectedUri = QStringLiteral("data:image/png;base64,") + expectedBase64;

        const QJsonObject ollamaBody = LocalModels::chatBody(LocalModels::Ollama, req, QStringLiteral("qwen2.5vl:7b"), 16384);
        QCOMPARE(ollamaBody.value(QStringLiteral("options")).toObject().value(QStringLiteral("num_ctx")).toInt(), 16384);
        const QJsonArray ollamaMsgs = ollamaBody.value(QStringLiteral("messages")).toArray();
        QCOMPARE(ollamaMsgs.size(), 1);
        QCOMPARE(ollamaMsgs[0].toObject().value(QStringLiteral("content")).toString(), QStringLiteral("Convert to LaTeX"));
        const QJsonArray ollamaImages = ollamaMsgs[0].toObject().value(QStringLiteral("images")).toArray();
        QCOMPARE(ollamaImages.size(), 1);
        QCOMPARE(ollamaImages[0].toString(), expectedBase64);

        for (LocalModels::Kind kind : {LocalModels::LmStudio, LocalModels::LlamaCpp}) {
            const QJsonObject body = LocalModels::chatBody(kind, req, QStringLiteral("qwen2.5vl:7b"));
            QVERIFY(!body.contains(QStringLiteral("options")));
            const QJsonArray msgs = body.value(QStringLiteral("messages")).toArray();
            QCOMPARE(msgs.size(), 1);
            const QJsonArray content = msgs[0].toObject().value(QStringLiteral("content")).toArray();
            QCOMPARE(content.size(), 2);
            QCOMPARE(content[0].toObject().value(QStringLiteral("type")).toString(), QStringLiteral("text"));
            QCOMPARE(content[1].toObject().value(QStringLiteral("type")).toString(), QStringLiteral("image_url"));
            QCOMPARE(content[1].toObject().value(QStringLiteral("image_url")).toObject().value(QStringLiteral("url")).toString(),
                     expectedUri);
        }
    }

    // 4. Ollama multimodal routes to native /api/chat with `images` + `options.num_ctx`,
    //    and HTTP 400 / 422 / unsupported-image errors map to LocalModels::visionUnsupportedMessage().
    {
        FakeServer server;
        LocalModels local;
        LocalModels::Server cfg;
        cfg.kind = LocalModels::Ollama;
        cfg.url = QUrl(server.origin());
        local.configure(cfg, QStringLiteral("gemma3:12b"));

        // Multimodal -> native /api/chat (preserves options.num_ctx)
        server.responses.append({200, "application/x-ndjson",
                                 "{\"message\":{\"content\":\"x^2 + y^2\"},\"done\":true}\n"});
        Ai::TextRequest mmReq;
        mmReq.feature = QStringLiteral("ask");
        mmReq.stream = true;
        mmReq.imagePng = samplePng;
        mmReq.messages = {{true, QStringLiteral("Read formula")}};
        Ai::Reply *mmReply = local.generate(mmReq);
        QTRY_VERIFY_WITH_TIMEOUT(mmReply->isFinished(), 5000);
        QVERIFY2(!mmReply->error(), qPrintable(mmReply->error().message));
        QCOMPARE(mmReply->text(), QStringLiteral("x^2 + y^2"));
        QCOMPARE(server.requests.last().path, QByteArray("/api/chat"));
        const QJsonObject sentMm = QJsonDocument::fromJson(server.requests.last().body).object();
        QVERIFY(sentMm.value(QStringLiteral("options")).toObject().value(QStringLiteral("num_ctx")).toInt() > 0);
        QCOMPARE(sentMm.value(QStringLiteral("messages")).toArray().last().toObject().value(QStringLiteral("images")).toArray().first().toString(),
                 expectedBase64);
        delete mmReply;

        // Text-only -> /api/chat
        server.responses.append({200, "application/x-ndjson",
                                 "{\"message\":{\"content\":\"Plain text reply\"},\"done\":true}\n"});
        Ai::TextRequest txtReq;
        txtReq.feature = QStringLiteral("ask");
        txtReq.stream = true;
        txtReq.messages = {{true, QStringLiteral("Hello")}};
        Ai::Reply *txtReply = local.generate(txtReq);
        QTRY_VERIFY_WITH_TIMEOUT(txtReply->isFinished(), 5000);
        QVERIFY(!txtReply->error());
        QCOMPARE(server.requests.last().path, QByteArray("/api/chat"));
        delete txtReply;

        // HTTP 400, 422, and 500 vision-unsupported responses map cleanly to visionUnsupportedMessage().
        const QList<QPair<int, QByteArray>> errorCases{
            {400, "{\"error\":{\"message\":\"invalid input\"}}"},
            {422, "{\"error\":\"unprocessable multimodal content\"}"},
            {500, "{\"error\":\"model does not support vision or image inputs\"}"},
        };
        for (const auto &[status, body] : errorCases) {
            server.responses.append({status, "application/json", body});
            Ai::Reply *errReply = local.generate(mmReq);
            QTRY_VERIFY_WITH_TIMEOUT(errReply->isFinished(), 5000);
            QCOMPARE(errReply->error().kind, Ai::Error::Invalid);
            QCOMPARE(errReply->error().message, LocalModels::visionUnsupportedMessage());
            QVERIFY(errReply->error().message.contains(QStringLiteral("Gemma 3")));
            QVERIFY(errReply->error().message.contains(QStringLiteral("Qwen2.5-VL")));
            delete errReply;
        }
    }
}

void ClothboundTests::wave4SmartScopeSpoilerGuardAndShelfCitations() {
    QTemporaryDir dir;
    auto writeSimpleEpub = [&](const QString &fileName, const QString &title,
                               const QList<QPair<QString, QString>> &chapters) {
        const QString path = dir.filePath(fileName);
        QByteArray manifest, spine;
        QList<QPair<QString, QByteArray>> files;
        for (int i = 0; i < chapters.size(); ++i) {
            const QByteArray id = "c" + QByteArray::number(i + 1);
            const QByteArray href = id + ".xhtml";
            manifest += "    <item id=\"" + id + "\" href=\"" + href + "\" media-type=\"application/xhtml+xml\"/>\n";
            spine += "<itemref idref=\"" + id + "\"/>";
            files.append({QStringLiteral("OEBPS/") + QString::fromLatin1(href),
                          TestBooks::chapter(chapters[i].first.toUtf8(),
                                             "<p>" + chapters[i].second.toUtf8() + "</p>")});
        }
        const QByteArray opf =
            "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
            "<package version=\"2.0\" xmlns=\"http://www.idpf.org/2007/opf\">\n"
            "  <metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">\n"
            "    <dc:title>" + title.toUtf8() + "</dc:title><dc:creator>Researcher</dc:creator><dc:language>en</dc:language>\n"
            "  </metadata>\n"
            "  <manifest>\n" + manifest + "  </manifest>\n"
            "  <spine>" + spine + "</spine>\n"
            "</package>";
        files.prepend({QStringLiteral("OEBPS/content.opf"), opf});
        return TestBooks::write(path, TestBooks::epub(files)) ? path : QString();
    };

    const QString book1Path = writeSimpleEpub(
        QStringLiteral("main.epub"), QStringLiteral("Attention Mechanisms"),
        {{QStringLiteral("Introduction"), QStringLiteral("Self-attention computes scaled dot products across query tokens.")},
         {QStringLiteral("Appendix"), QStringLiteral("Secret Appendix Proof of Lemma Nine: eigenvalues decay exponentially.")}});
    const QString book2Path = writeSimpleEpub(
        QStringLiteral("shelf_peer.epub"), QStringLiteral("Variational Bounds"),
        {{QStringLiteral("Chapter 1"), QStringLiteral("Variational inference uses the ELBO objective to bound log-likelihood cleanly.")}});
    const QString book3Path = writeSimpleEpub(
        QStringLiteral("outside.epub"), QStringLiteral("Outside Unrelated"),
        {{QStringLiteral("Chapter 1"), QStringLiteral("Outside-only ELBO sentinel SECRET_OUTSIDE_SHELF_TOKEN should never leak.")}});
    QVERIFY(!book1Path.isEmpty() && !book2Path.isEmpty() && !book3Path.isEmpty());

    const QString settingsPath =
        QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + QStringLiteral("/settings.ini");
    auto restoreSettings = qScopeGuard([&] {
        QSettings s(settingsPath, QSettings::IniFormat);
        s.remove(QStringLiteral("ai/preset"));
    });

    Library library(dir.filePath(QStringLiteral("data")), dir.filePath(QStringLiteral("cache")));
    QVERIFY(library.open());
    const int book1Id = library.addBookFile(book1Path);
    const int book2Id = library.addBookFile(book2Path);
    const int book3Id = library.addBookFile(book3Path);
    QVERIFY(book1Id > 0 && book2Id > 0 && book3Id > 0);

    const int shelfId = library.createCollection(QStringLiteral("ML Papers"));
    QVERIFY(shelfId > 0);
    QVERIFY(library.addToCollection(book1Id, shelfId));
    QVERIFY(library.addToCollection(book2Id, shelfId));
    // book3Id is intentionally NOT in "ML Papers".

    FakeServer server;
    GeminiProvider gemini;
    MemoryKeyStore keys;
    AiServices services(&gemini, &keys, library.database().connectionName());
    LocalModels local;
    LocalModels::Server cfg;
    cfg.kind = LocalModels::Ollama;
    cfg.url = QUrl(server.origin());
    local.configure(cfg, QStringLiteral("qwen3.5:4b"), QStringLiteral("nomic-embed-text"));
    services.setLocalModels(&local);
    services.setPreset(QStringLiteral("local"));

    // 1. PassageIndex::rankLibrary() and searchLibrary() enforce `bookIds` scoping.
    server.routes.insert("/api/embed",
                         {200, "application/json", "{\"embeddings\":[[1.0,0.0,0.0]]}"});
    {
        PassageIndex pIndex(&services, library.database().connectionName());
        auto embedBook = [&](int id, const QString &text) {
            bool done = false;
            pIndex.build(id, {{0, 0, text.size(), text}}, nullptr, [&](const QString &err) {
                QVERIFY2(err.isEmpty(), qPrintable(err));
                done = true;
            });
            QTRY_VERIFY_WITH_TIMEOUT(done, 5000);
        };
        embedBook(book1Id, QStringLiteral("Self-attention scaled dot products."));
        embedBook(book2Id, QStringLiteral("Variational inference ELBO bound."));
        embedBook(book3Id, QStringLiteral("Outside-only ELBO sentinel."));

        const QSet<int> shelfSet{book1Id, book2Id};
        const QList<PassageIndex::LibraryHit> ranked =
            PassageIndex::rankLibrary(library.database().databaseName(), QStringLiteral("local/nomic-embed-text"),
                                      {1.0f, 0.0f, 0.0f}, 10, 0.25, shelfSet);
        QCOMPARE(ranked.size(), 2);
        for (const auto &h : ranked)
            QVERIFY(shelfSet.contains(h.bookId));

        QList<PassageIndex::LibraryHit> searched;
        bool searchDone = false;
        pIndex.searchLibrary(QStringLiteral("ELBO"), 10,
                             [&](const QList<PassageIndex::LibraryHit> &hits) {
                                 searched = hits;
                                 searchDone = true;
                             },
                             shelfSet);
        QTRY_VERIFY_WITH_TIMEOUT(searchDone, 5000);
        QCOMPARE(searched.size(), 2);
        for (const auto &h : searched)
            QVERIFY(shelfSet.contains(h.bookId));
    }

    BookScheme scheme;
    Reader reader(&library, &scheme);
    QVERIFY(reader.openBook(book1Id));
    reader.relocated({{"chapter", 0}, {"offset", 0}, {"end", 80}, {"page", 0}, {"pages", 1}});

    Companion companion(&services, &reader, library.database().connectionName());
    QCOMPARE(companion.shelfLabel(), QStringLiteral("ML Papers"));

    // 2. "upto" scope enforces spoiler guard (never sends Ch 1 Appendix while reader is on Ch 0).
    companion.setReadingMode(QStringLiteral("fiction"));
    QCOMPARE(companion.scope(), QStringLiteral("upto"));
    server.requests.clear();
    server.responses.append({200, "application/x-ndjson",
                             "{\"message\":{\"content\":\"Scaled dot products.\"},\"done\":true}\n"});
    companion.ask(QStringLiteral("What about Lemma Nine?"));
    QTRY_VERIFY_WITH_TIMEOUT(!companion.busy(), 5000);
    QVERIFY2(companion.problem().isEmpty(), qPrintable(companion.problem()));
    QByteArray uptoBody;
    for (const auto &r : server.requests)
        if (r.path == "/api/chat")
            uptoBody = r.body;
    QVERIFY(!uptoBody.isEmpty());
    QVERIFY(!uptoBody.contains("Secret Appendix Proof of Lemma Nine"));

    // 3. "book" scope accesses later chapters / appendix while reader is still on Ch 0.
    companion.setReadingMode(QStringLiteral("study"));
    QCOMPARE(companion.scope(), QStringLiteral("book"));
    companion.newConversation();
    server.requests.clear();
    server.responses.append({200, "application/x-ndjson",
                             "{\"message\":{\"content\":\"Eigenvalues decay exponentially.\"},\"done\":true}\n"});
    companion.ask(QStringLiteral("Explain Secret Appendix Proof of Lemma Nine"));
    QTRY_VERIFY_WITH_TIMEOUT(!companion.busy(), 5000);
    QVERIFY2(companion.problem().isEmpty(), qPrintable(companion.problem()));
    QByteArray bookBody;
    for (const auto &r : server.requests)
        if (r.path == "/api/chat")
            bookBody = r.body;
    QVERIFY(bookBody.contains("Secret Appendix Proof of Lemma Nine"));

    // 4. "shelf" scope searches strictly inside "ML Papers" (includes Book 2, excludes Book 3).
    companion.setScope(QStringLiteral("shelf"));
    QCOMPARE(companion.scope(), QStringLiteral("shelf"));
    companion.newConversation();
    server.requests.clear();
    server.responses.append({200, "application/x-ndjson",
                             "{\"message\":{\"content\":\"ELBO bounds log-likelihood [Variational Bounds, Ch. 1].\"},\"done\":true}\n"});
    companion.ask(QStringLiteral("How does the ELBO objective work across this shelf?"));
    QTRY_VERIFY_WITH_TIMEOUT(!companion.busy(), 5000);
    QVERIFY2(companion.problem().isEmpty(), qPrintable(companion.problem()));
    QByteArray shelfBody;
    for (const auto &r : server.requests)
        if (r.path == "/api/chat")
            shelfBody = r.body;
    QVERIFY(shelfBody.contains("Variational Bounds"));
    QVERIFY(!shelfBody.contains("SECRET_OUTSIDE_SHELF_TOKEN"));
    QCOMPARE(companion.conversation().size(), 2);
    companion.setScope(QStringLiteral("upto"));
    QVERIFY(companion.conversation().isEmpty());
    companion.setScope(QStringLiteral("shelf"));
    QCOMPARE(companion.conversation().size(), 2);

    // 5. activateCitation() emits openBookPassage only for cross-book citations.
    QSignalSpy jumpSpy(&companion, &Companion::openBookPassage);
    companion.activateCitation(book1Id, 0, 0, QStringLiteral("Self-attention"));
    QCOMPARE(jumpSpy.count(), 0);
    companion.activateCitation(book2Id, 0, 12, QStringLiteral("Variational inference uses the ELBO"));
    QCOMPARE(jumpSpy.count(), 1);
    QCOMPARE(jumpSpy.first().at(0).toInt(), book2Id);
    QCOMPARE(jumpSpy.first().at(1).toInt(), 0);
    QCOMPARE(jumpSpy.first().at(2).toString(), QStringLiteral("Variational inference uses the ELBO"));
}

void ClothboundTests::wave4OfflineLatexMathAndSsrfPreservation() {
    QTemporaryDir dir;
    Library library(dir.filePath(QStringLiteral("data")), dir.filePath(QStringLiteral("cache")));
    QVERIFY(library.open());
    BookScheme scheme;
    Reader reader(&library, &scheme);
    GeminiProvider gemini;
    MemoryKeyStore keys;
    AiServices services(&gemini, &keys, library.database().connectionName());
    Companion companion(&services, &reader, library.database().connectionName());

    // 1. Inline ($...$, \(...\)) and display ($$...$$, \[...\]) math: Greek, operators, \mathbb, \mathcal, \sqrt, sup/sub, \frac.
    const QString inlineMath =
        Companion::cleanMarkdown(QStringLiteral("Let $\\theta \\in \\mathbb{R}^d$ minimize $\\mathcal{L}(x_i) = \\sqrt{a + b}$ and \\(\\alpha \\to \\beta\\)."));
    QVERIFY(inlineMath.contains(QStringLiteral("class=\"math-inline\"")));
    QVERIFY(inlineMath.contains(QStringLiteral("θ")));
    QVERIFY(inlineMath.contains(QStringLiteral("ℝ")));
    QVERIFY(inlineMath.contains(QStringLiteral("<sup>d</sup>")));
    QVERIFY(inlineMath.contains(QStringLiteral("ℒ")));
    QVERIFY(inlineMath.contains(QStringLiteral("<sub>i</sub>")));
    QVERIFY(inlineMath.contains(QStringLiteral("√")));
    QVERIFY(inlineMath.contains(QStringLiteral("→")));
    QVERIFY(companion.hasMath(QStringLiteral("Check $\\nabla \\mathcal{L}$")));

    const QString displayMath =
        Companion::cleanMarkdown(QStringLiteral("Formula:\n$$\\sum_{i=1}^n \\frac{x_i}{n} \\le \\int_0^1 f(t) dt$$\nAlso:\n\\[a \\times b\\]"));
    QVERIFY(displayMath.contains(QStringLiteral("class=\"math-block\"")));
    QVERIFY(displayMath.contains(QStringLiteral("∑")));
    QVERIFY(displayMath.contains(QStringLiteral("≤")));
    QVERIFY(displayMath.contains(QStringLiteral("∫")));
    QVERIFY(displayMath.contains(QStringLiteral("×")));

    const QString rich = companion.formatDisplayHtml(
        QStringLiteral("**Result**: $\\alpha + \\beta$\n\n$$\\frac{1}{2}$$"), QStringLiteral("#222633"));
    QVERIFY(rich.contains(QStringLiteral("α")));
    QVERIFY(rich.contains(QStringLiteral("#222633")));

    // 2. Currency preservation ($5 to $10 stays literal plain text, not math).
    const QString currency = QStringLiteral("Tickets cost $5 to $10, or $12.50 at the door.");
    QVERIFY(!companion.hasMath(currency));
    const QString cleanedCurrency = Companion::cleanMarkdown(currency);
    QCOMPARE(cleanedCurrency, currency);

    // 3. Fenced code block preservation (LaTeX inside ```latex ... ``` stays verbatim).
    const QString fenced = QStringLiteral("```latex\n$\\alpha + \\beta$\n```");
    const QString cleanedFence = Companion::cleanMarkdown(fenced);
    QVERIFY(!cleanedFence.contains(QStringLiteral("class=\"math-inline\"")));
    QVERIFY(cleanedFence.contains(QStringLiteral("$\\alpha + \\beta$")));

    // 4. Zero-click SSRF preservation (outside AND inside math delimiters!).
    const QString hostile = QStringLiteral(
        "Text <img src=\"http://evil.invalid/a.png\"> ![leak](https://evil.invalid/b.png) "
        "<script>alert(1)</script><link rel=\"stylesheet\" href=\"http://evil.invalid/c.css\">"
        "<iframe src=\"http://evil.invalid/d\"></iframe> "
        "Math $\\alpha <img src=\"http://evil.invalid/m.png\"> + \\beta$ "
        "$$![nested](http://evil.invalid/n.png) + \\theta$$");
    const QString safe = Companion::cleanMarkdown(hostile);
    QVERIFY(!safe.contains(QStringLiteral("<img"), Qt::CaseInsensitive));
    QVERIFY(!safe.contains(QStringLiteral("<script"), Qt::CaseInsensitive));
    QVERIFY(!safe.contains(QStringLiteral("<link"), Qt::CaseInsensitive));
    QVERIFY(!safe.contains(QStringLiteral("<iframe"), Qt::CaseInsensitive));
    QVERIFY(!safe.contains(QStringLiteral("evil.invalid")));
    QVERIFY(!safe.contains(QStringLiteral("![")));
    QVERIFY(safe.contains(QStringLiteral("α")));
    QVERIFY(safe.contains(QStringLiteral("θ")));
}

void ClothboundTests::wave4VisualSnipEntryAndPrivacyBudgetInvariants() {
    QTemporaryDir dir;
    const QString pdfPath = dir.filePath(QStringLiteral("eq.pdf"));
    QVERIFY(TestBooks::write(pdfPath, TestBooks::pdf("Equations", "A. Researcher")));

    const QString settingsPath =
        QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + QStringLiteral("/settings.ini");
    auto restoreSettings = qScopeGuard([&] {
        QSettings s(settingsPath, QSettings::IniFormat);
        s.remove(QStringLiteral("ai/preset"));
        s.remove(QStringLiteral("ai/budget"));
    });

    Library library(dir.filePath(QStringLiteral("data")), dir.filePath(QStringLiteral("cache")));
    QVERIFY(library.open());
    const int bookId = library.addBookFile(pdfPath);
    QVERIFY(bookId > 0);
    BookScheme scheme;
    Reader reader(&library, &scheme);
    QVERIFY(reader.openBook(bookId));

    FakeServer localServer;
    FakeServer cloudServer;
    GeminiProvider gemini(nullptr, cloudServer.endpoint());
    MemoryKeyStore keys;
    keys.save(QStringLiteral("gemini"), QStringLiteral("test-cloud-key"));
    AiServices services(&gemini, &keys, library.database().connectionName());
    LocalModels local;
    LocalModels::Server cfg;
    cfg.kind = LocalModels::Ollama;
    cfg.url = QUrl(localServer.origin());
    local.configure(cfg, QStringLiteral("qwen2.5vl:7b"));
    services.setLocalModels(&local);
    services.setPreset(QStringLiteral("local"));

    Companion companion(&services, &reader, library.database().connectionName());
    const QString b64 = QString::fromLatin1(png(40, 24).toBase64());

    // 1. "ask" with empty prompt attaches pending snip & emits openAskRequested() without network call.
    QSignalSpy openAskSpy(&companion, &Companion::openAskRequested);
    companion.askAboutSnipBase64(b64, QStringLiteral("ask"), QString(), 0);
    QVERIFY(companion.hasPendingSnip());
    QVERIFY(companion.pendingSnipUrl().startsWith(QStringLiteral("data:image/png;base64,")));
    QCOMPARE(companion.pendingSnipPage(), 0);
    QCOMPARE(openAskSpy.count(), 1);
    QCOMPARE(localServer.requests.size(), 0);

    // Sending ask() consumes pending snip, posts image to native Ollama /api/chat (with num_ctx), and restricts snipUrl strictly to user turn.
    localServer.responses.append({200, "application/x-ndjson",
                                  "{\"message\":{\"content\":\"Solved: $x = 2$.\"},\"done\":true}\n"});
    companion.ask(QStringLiteral("Solve for x"));
    QVERIFY(!companion.hasPendingSnip());
    QTRY_VERIFY_WITH_TIMEOUT(!companion.busy(), 5000);
    QVERIFY2(companion.problem().isEmpty(), qPrintable(companion.problem()));
    QCOMPARE(localServer.requests.size(), 1);
    QCOMPARE(localServer.requests.first().path, QByteArray("/api/chat"));
    QCOMPARE(companion.conversation().size(), 2);
    QVERIFY(companion.conversation()[0].toMap().value(QStringLiteral("fromUser")).toBool());
    QVERIFY(companion.conversation()[0].toMap().value(QStringLiteral("snipUrl")).toString().startsWith(QStringLiteral("data:image/png;base64,")));
    QVERIFY(!companion.conversation()[1].toMap().value(QStringLiteral("fromUser")).toBool());
    QVERIFY(companion.conversation()[1].toMap().value(QStringLiteral("snipUrl")).toString().isEmpty());

    // 2. Direct snip actions: "explain", "latex", "table".
    for (const QString &action : {QStringLiteral("explain"), QStringLiteral("latex"), QStringLiteral("table")}) {
        localServer.responses.append({200, "application/x-ndjson",
                                      "{\"message\":{\"content\":\"Answer for " + action.toUtf8() + "\"},\"done\":true}\n"});
        companion.askAboutSnipBase64(b64, action, QString(), 0);
        QTRY_VERIFY_WITH_TIMEOUT(!companion.busy(), 5000);
        QVERIFY2(companion.problem().isEmpty(), qPrintable(companion.problem()));
    }
    QCOMPARE(localServer.requests.size(), 4);

    // 3. Invalid image payload fails cleanly without sending a request.
    companion.askAboutSnipBase64(QStringLiteral("not-valid-png!!!"), QStringLiteral("explain"), QString(), 0);
    QVERIFY(!companion.problem().isEmpty());
    QCOMPARE(localServer.requests.size(), 4);

    // 4. Strict "local" invariant: when local server rejects images (HTTP 400), NEVER fall back to Gemini even with key set.
    localServer.responses.append({400, "application/json", "{\"error\":\"vision unsupported\"}"});
    companion.askAboutSnipBase64(b64, QStringLiteral("explain"), QString(), 0);
    QTRY_VERIFY_WITH_TIMEOUT(!companion.busy(), 5000);
    QCOMPARE(companion.problem(), LocalModels::visionUnsupportedMessage());
    QCOMPARE(cloudServer.requests.size(), 0);

    // 5. $0 cloud budget invariant: switching to "cloud" with $0 budget blocks outbound cloud snip & ask calls.
    services.setPreset(QStringLiteral("cloud"));
    services.setBudget(0.0);
    companion.clearProblem();
    companion.askAboutSnipBase64(b64, QStringLiteral("explain"), QString(), 0);
    QTRY_VERIFY_WITH_TIMEOUT(!companion.busy(), 5000);
    QVERIFY(!companion.problem().isEmpty());
    QCOMPARE(cloudServer.requests.size(), 0);
}

void ClothboundTests::wave5CompanionResponseSpeechAndResize() {
    // 1. Narration::cleanSpeechText() coverage.
    {
        const QString mdLinks = Narration::cleanSpeechText(
            QStringLiteral("![Architecture](fig1.png) Read [Clothbound](https://clothbound.app/docs) now."));
        QVERIFY2(mdLinks.contains(QStringLiteral("Architecture")) && mdLinks.contains(QStringLiteral("Clothbound")),
                 qPrintable(mdLinks));
        QVERIFY(!mdLinks.contains(QStringLiteral("https://")));
        QVERIFY(!mdLinks.contains(QStringLiteral("](")));

        const QString cites = Narration::cleanSpeechText(
            QStringLiteral("Transformers scale well [1] across benchmarks [2, 3] and chapters [p. 4] [Ch. 3]."));
        QVERIFY2(!cites.contains(QStringLiteral("[1]")) && !cites.contains(QStringLiteral("[2, 3]")) &&
                     !cites.contains(QStringLiteral("[p. 4]")) && !cites.contains(QStringLiteral("[Ch. 3]")),
                 qPrintable(cites));
        QVERIFY(cites.contains(QStringLiteral("Transformers scale well")));

        const QString formatting = Narration::cleanSpeechText(
            QStringLiteral("## Summary\n> A **bold**, *italic*, and _quiet_ line.\n- First item\n"));
        QVERIFY2(formatting.contains(QStringLiteral("Summary")) &&
                     formatting.contains(QStringLiteral("A bold, italic, and quiet line.")) &&
                     formatting.contains(QStringLiteral("First item")),
                 qPrintable(formatting));
        QVERIFY(!formatting.contains(QStringLiteral("##")) && !formatting.contains(QStringLiteral("**")) &&
                !formatting.contains(QLatin1Char('>')));

        const QString code = Narration::cleanSpeechText(
            QStringLiteral("```python\nscore = calc_norm(x)\n```\nCall `snake_case_fn` directly."));
        QVERIFY2(code.contains(QStringLiteral("score = calc_norm(x)")) &&
                     code.contains(QStringLiteral("snake_case_fn")),
                 qPrintable(code));
        QVERIFY(!code.contains(QLatin1Char('`')));

        const QString html = Narration::cleanSpeechText(
            QStringLiteral("H<sup>2</sup>O &amp; <span class=\"note\">pure</span>&mdash;clear."));
        QVERIFY2(html.contains(QStringLiteral("H2O & pure\u2014clear.")), qPrintable(html));
        QVERIFY(!html.contains(QStringLiteral("<sup>")) && !html.contains(QStringLiteral("<span")));

        const QString latex = Narration::cleanSpeechText(
            QStringLiteral("Using $\\frac{a}{b}$, $\\alpha + \\nabla f = \\sqrt{x}$, and bare \\frac{1}{2} \\alpha."));
        QVERIFY2(latex.contains(QStringLiteral("a over b")) && latex.contains(QStringLiteral("alpha")) &&
                     latex.contains(QStringLiteral("gradient")) && latex.contains(QStringLiteral("square root of x")) &&
                     latex.contains(QStringLiteral("1 over 2")),
                 qPrintable(latex));
        QVERIFY(!latex.contains(QStringLiteral("\\frac")) && !latex.contains(QStringLiteral("\\alpha")) &&
                !latex.contains(QStringLiteral("\\nabla")) && !latex.contains(QStringLiteral("\\sqrt")) &&
                !latex.contains(QLatin1Char('$')));

        // Currency guard: "$5 to $10" must stay verbatim.
        const QString currency = Narration::cleanSpeechText(QStringLiteral("Expect costs of $5 to $10 per month."));
        QVERIFY2(currency.contains(QStringLiteral("$5 to $10")), qPrintable(currency));

        // Markup-only text collapses to empty.
        QVERIFY(Narration::cleanSpeechText(QStringLiteral("---\n***\n   \n")).isEmpty());
    }

    // 2. Narration::speakResponse() / stopResponse() runtime behavior in headless mode.
    QTemporaryDir dir;
    const QString epubPath = dir.filePath(QStringLiteral("companion-speech.epub"));
    QVERIFY(TestBooks::write(epubPath, TestBooks::epub2(png(16, 16))));

    Library library(dir.filePath(QStringLiteral("data")), dir.filePath(QStringLiteral("cache")));
    QVERIFY(library.open());
    const int bookId = library.addBookFile(epubPath);
    QVERIFY(bookId > 0);
    BookScheme scheme;
    Reader reader(&library, &scheme);
    QVERIFY(reader.openBook(bookId));

    qunsetenv("GEMINI_API_KEY");
    GeminiProvider gemini;
    MemoryKeyStore keys;  // No Gemini key saved -> tests missing voice & local fallback.
    AiServices services(&gemini, &keys, library.database().connectionName());
    AudioCache cache(dir.filePath(QStringLiteral("audio")), library.database().connectionName());
    Narration narration(&services, &cache, &reader, &library);
    narration.m_player->setHeadless(true);

    // 2a. Missing-voice friendly prompt.
    {
        QSignalSpy probSpy(&narration, &Narration::responseSpeechProblem);
        narration.speakResponse(QStringLiteral("Here is a concise answer."), QStringLiteral("ask-0"));
        QCOMPARE(probSpy.count(), 1);
        const QString msg = probSpy.first().first().toString();
        QVERIFY2(msg.contains(QStringLiteral("Choose or download a voice first (P)")), qPrintable(msg));
        QCOMPARE(narration.problem(), msg);
        QVERIFY(!narration.speakingResponse());
    }

    // 2b. Local voice fallback when m_voice is empty + fast-start multi-sentence chunking.
    VoicePacks packs(dir.filePath(QStringLiteral("voices")), nullptr, QStringLiteral("aarch64"),
                     packsManifest(QStringLiteral("http://x")));
    fakeInstall(dir.filePath(QStringLiteral("voices")), QStringLiteral("engine-arm"));
    fakeInstall(dir.filePath(QStringLiteral("voices")), QStringLiteral("kokoro-fp32"));
    LocalSpeech local(&packs, nullptr, [](const QString &) { return std::make_unique<ToneEngine>(); });
    services.setLocalSpeech(&local);

    const QString longReply = QStringLiteral(
        "Scaled dot-product attention stabilizes softmax gradients across large key dimensions. "
        "Without dividing by the square root of the key width, dot products grow linearly in variance and saturate the exponential curve. "
        "Each query vector attends simultaneously across all key vectors in a single dense matrix multiplication. "
        "Multi-head projection lets distinct subspaces track syntax, positional distance, and long-range semantic references in parallel. "
        "Residual connections and layer normalization then keep gradients well-conditioned through every encoder and decoder block. "
        "This combination replaces sequential recurrence while preserving strong modeling fidelity.");

    narration.speakResponse(longReply, QStringLiteral("ask-1"));
    QVERIFY(narration.speakingResponse());
    QCOMPARE(narration.speakingResponseId(), QStringLiteral("ask-1"));
    QVERIFY2(narration.m_responseVoice.startsWith(QStringLiteral("builtin:")), qPrintable(narration.m_responseVoice));
    QVERIFY2(narration.m_responseChunks.size() >= 2, qPrintable(QString::number(narration.m_responseChunks.size())));
    QVERIFY2(narration.m_responseChunks.first().text.size() <= 220,
             qPrintable(QString::number(narration.m_responseChunks.first().text.size())));
    QTRY_VERIFY_WITH_TIMEOUT(!narration.responseBuffering() &&
                                 !narration.m_responseChunks.isEmpty() &&
                                 narration.m_responseChunks.first().state == Narration::ResponseChunk::Complete,
                             5000);

    // 2c. Same-id toggle turns playback off; invoking another id switches cleanly.
    narration.speakResponse(longReply, QStringLiteral("ask-1"));
    QVERIFY(!narration.speakingResponse());
    QVERIFY(narration.speakingResponseId().isEmpty());

    narration.speakResponse(QStringLiteral("First item reply."), QStringLiteral("ask-2"));
    QVERIFY(narration.speakingResponse());
    QCOMPARE(narration.speakingResponseId(), QStringLiteral("ask-2"));
    narration.speakResponse(QStringLiteral("Recap summary reply."), QStringLiteral("recap"));
    QVERIFY(narration.speakingResponse());
    QCOMPARE(narration.speakingResponseId(), QStringLiteral("recap"));
    narration.stopResponse();
    QVERIFY(!narration.speakingResponse());

    // 2d. Coexistence with book narration: pauses book cleanly, resume() restores book & stops response.
    narration.setVoice(QStringLiteral("builtin:kokoro:bm_george"), QStringLiteral("George"));
    narration.start(0, 0);
    narration.addBlocks(0, R"([{"start":0,"end":42,"text":"The harbour lamp glowed through the storm.","kind":"text"}])");
    QTRY_VERIFY_WITH_TIMEOUT(!narration.m_clips.isEmpty() && narration.m_clips[0].state == Narration::Clip::Complete, 5000);
    QVERIFY(narration.active() && narration.playing());

    narration.speakResponse(QStringLiteral("Answering while book narration pauses."), QStringLiteral("ask-3"));
    QVERIFY(narration.active());
    QVERIFY(!narration.playing());
    QVERIFY(narration.m_bookPlayerDirty);
    QVERIFY(narration.speakingResponse());
    QCOMPARE(narration.speakingResponseId(), QStringLiteral("ask-3"));

    narration.resume();
    QVERIFY(!narration.speakingResponse());
    QVERIFY(narration.playing());
    QVERIFY(!narration.m_bookPlayerDirty);
    QVERIFY(narration.m_clips[0].queued);
    narration.stop();

    // 2e. reader.close() cleanly stops response speech in headless mode.
    narration.speakResponse(QStringLiteral("Reading selection explanation aloud."), QStringLiteral("selection"));
    QVERIFY(narration.speakingResponse());
    reader.close();
    QVERIFY(!narration.speakingResponse());
    QVERIFY(narration.speakingResponseId().isEmpty());

    // 3. CompanionPanel.qml resize bounds, ui/companionWidth persistence, and SpeakButton wiring.
    const QString srcRoot = QFINDTESTDATA("../src");
    QFile compFile(srcRoot + QStringLiteral("/ui/companion/CompanionPanel.qml"));
    QVERIFY(compFile.open(QIODevice::ReadOnly));
    const QString compQml = QString::fromUtf8(compFile.readAll());
    QVERIFY(compQml.contains(QStringLiteral("property int companionWidth: 384")));
    QVERIFY(compQml.contains(QStringLiteral("readonly property int minWidth: 320")));
    QVERIFY(compQml.contains(QStringLiteral("readonly property bool resizing: resizeDrag.active")));
    QVERIFY(compQml.contains(QStringLiteral("component SpeakButton:")));
}

void ClothboundTests::fixAiMcpCompanionSanitizerAndSpoilerGuards() {
    QTemporaryDir dir;
    Library library(dir.filePath(QStringLiteral("data")), dir.filePath(QStringLiteral("cache")));
    QVERIFY(library.open());
    BookScheme scheme;
    Reader reader(&library, &scheme);
    GeminiProvider gemini;
    MemoryKeyStore keys;
    AiServices services(&gemini, &keys, library.database().connectionName());
    Companion companion(&services, &reader, library.database().connectionName());

    // 1. Forged <div class="math-block"> and <span class="math-inline"> MUST NEVER bypass sanitization.
    const QString forgedBlock = QStringLiteral(
        "<div class=\"math-block\"><a href=\"http://evil.invalid/phish\">Click</a>"
        "<img src=\"http://evil.invalid/beacon.png\"></div>"
        "<span class=\"math-inline\"><a href=\"http://evil.invalid/in\">Link</a></span>"
        " Real math: $x + 1$");
    const QString html = companion.formatDisplayHtml(forgedBlock, QStringLiteral("#1f2430"));
    QVERIFY2(!html.contains(QStringLiteral("<img"), Qt::CaseInsensitive), qPrintable(html));
    QVERIFY2(!html.contains(QStringLiteral("<a "), Qt::CaseInsensitive), qPrintable(html));
    QVERIFY2(!html.contains(QStringLiteral("href="), Qt::CaseInsensitive), qPrintable(html));
    QVERIFY2(!html.contains(QStringLiteral("beacon.png")), qPrintable(html));
    QVERIFY2(!html.contains(QStringLiteral("<div class=\"math-block\"")), qPrintable(html));
    QVERIFY2(html.contains(QStringLiteral("&lt;div")), qPrintable(html));
    QVERIFY2(html.contains(QStringLiteral("x")), qPrintable(html));

    // Forged math wrapper with currency ($5 to $10) must NOT trick hasMath().
    QVERIFY(!companion.hasMath(QStringLiteral("<div class=\"math-block\">fake</div> $5 to $10")));

    // 2. Doubly/triply nested malformed <img> tags and unclosed backtick desyncs are neutralized.
    const QString nestedImg =
        QStringLiteral("Hello <i<i<i<img >mg >mg >mg src=\"http://evil.invalid/nested.png\"> world");
    const QString cleanedNested = Companion::cleanMarkdown(nestedImg);
    QVERIFY2(!cleanedNested.contains(QStringLiteral("<img"), Qt::CaseInsensitive), qPrintable(cleanedNested));
    QVERIFY2(!cleanedNested.contains(QStringLiteral("evil.invalid")), qPrintable(cleanedNested));

    const QString loneTick = QStringLiteral("Odd ` <a href=\"http://evil.invalid/x\">phish</a>");
    const QString cleanedTick = Companion::cleanMarkdown(loneTick);
    QVERIFY2(!cleanedTick.contains(QStringLiteral("<a "), Qt::CaseInsensitive), qPrintable(cleanedTick));
    QVERIFY2(cleanedTick.contains(QStringLiteral("&lt;a ")), qPrintable(cleanedTick));

    // 3. Companion::textUpTo() treats offset <= 0 on PDFs as full current page (never left(0)).
    const QString pdfPath = dir.filePath(QStringLiteral("pages.pdf"));
    {
        QPdfWriter writer(pdfPath);
        writer.setPageSize(QPageSize(QPageSize::A4));
        writer.setResolution(72);
        QPainter p(&writer);
        p.drawText(QRect(20, 60, 550, 120), QStringLiteral("Page zero has the brass astrolabe theorem."));
        writer.newPage();
        p.drawText(QRect(20, 60, 550, 120), QStringLiteral("Page one hides the secret spoiler epilogue."));
        p.end();
    }
    const QList<Companion::Chapter> pdfPage0Unlimited = Companion::textUpTo(pdfPath, QStringLiteral("pdf"), 0, 0, -1);
    QCOMPARE(pdfPage0Unlimited.size(), 1);
    QVERIFY2(pdfPage0Unlimited.first().text.contains(QStringLiteral("brass astrolabe")),
             qPrintable(pdfPage0Unlimited.first().text));
    QVERIFY(!pdfPage0Unlimited.first().text.contains(QStringLiteral("secret spoiler")));

    const QList<Companion::Chapter> pdfPage0Limited = Companion::textUpTo(pdfPath, QStringLiteral("pdf"), 0, 0, 4000);
    QCOMPARE(pdfPage0Limited.size(), 1);
    QVERIFY(pdfPage0Limited.first().text.contains(QStringLiteral("brass astrolabe")));

    // Explicit positive offset on PDF still slices cleanly.
    const QList<Companion::Chapter> pdfSliced = Companion::textUpTo(pdfPath, QStringLiteral("pdf"), 0, 9, -1);
    QCOMPARE(pdfSliced.size(), 1);
    QCOMPARE(pdfSliced.first().text.size(), qsizetype(9));

    // 4. Backward chapter jump hides future-chapter Ask turns, keeps them out of prompts,
    //    and cancels in-flight Ask requests.
    const QString settingsPath =
        QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + QStringLiteral("/settings.ini");
    auto restorePreset = qScopeGuard([&] {
        QSettings(settingsPath, QSettings::IniFormat).remove(QStringLiteral("ai"));
    });
    const QString epubPath = dir.filePath(QStringLiteral("spoiler-thread.epub"));
    const QByteArray opf =
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
        "<package version=\"2.0\" xmlns=\"http://www.idpf.org/2007/opf\">\n"
        "  <metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">\n"
        "    <dc:title>Fog Harbor</dc:title><dc:creator>A. Writer</dc:creator><dc:language>en</dc:language>\n"
        "  </metadata>\n"
        "  <manifest>\n"
        "    <item id=\"c1\" href=\"c1.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
        "    <item id=\"c2\" href=\"c2.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
        "  </manifest>\n"
        "  <spine><itemref idref=\"c1\"/><itemref idref=\"c2\"/></spine>\n"
        "</package>";
    QVERIFY(TestBooks::write(
        epubPath,
        TestBooks::epub({
            {"OEBPS/content.opf", opf},
            {"OEBPS/c1.xhtml", TestBooks::chapter("Ch 1", "<p>Opening chapter about the brass lantern on the pier.</p>")},
            {"OEBPS/c2.xhtml", TestBooks::chapter("Ch 2", "<p>Chapter two reveals the SECRET_KILLER_IDENTITY at midnight.</p>")},
        })));
    const int bookId = library.addBookFile(epubPath);
    QVERIFY(bookId > 0);
    QVERIFY(reader.openBook(bookId));
    reader.relocated({{"chapter", 0}, {"offset", 0}, {"end", 80}, {"page", 0}, {"pages", 1}});

    FakeServer localSrv;
    LocalModels local;
    LocalModels::Server cfg;
    cfg.kind = LocalModels::Ollama;
    cfg.url = QUrl(localSrv.origin());
    local.configure(cfg, QStringLiteral("qwen3.5:4b"));
    services.setLocalModels(&local);
    services.setPreset(QStringLiteral("local"));

    Companion comp(&services, &reader, library.database().connectionName());
    localSrv.responses.append({200, "application/x-ndjson",
                               "{\"message\":{\"content\":\"The brass lantern sits on the pier.\"},\"done\":true}\n"});
    comp.ask(QStringLiteral("What is on the pier?"));
    QTRY_VERIFY_WITH_TIMEOUT(!comp.busy(), 5000);
    QCOMPARE(comp.conversation().size(), 2);

    // Advance to chapter 1 and ask a chapter-1 question.
    reader.relocated({{"chapter", 1}, {"offset", 0}, {"end", 80}, {"page", 0}, {"pages", 1}});
    localSrv.responses.append({200, "application/x-ndjson",
                               "{\"message\":{\"content\":\"It reveals SECRET_KILLER_IDENTITY.\"},\"done\":true}\n"});
    comp.ask(QStringLiteral("What is revealed in chapter two?"));
    QTRY_VERIFY_WITH_TIMEOUT(!comp.busy(), 5000);
    QCOMPARE(comp.conversation().size(), 4);

    // Jump backward to chapter 0 -> chapter-1 turns vanish from visible conversation and next prompt!
    reader.relocated({{"chapter", 0}, {"offset", 0}, {"end", 80}, {"page", 0}, {"pages", 1}});
    QCOMPARE(comp.conversation().size(), 2);

    localSrv.requests.clear();
    localSrv.responses.append({200, "application/x-ndjson",
                               "{\"message\":{\"content\":\"Only the brass lantern so far.\"},\"done\":true}\n"});
    comp.ask(QStringLiteral("Remind me what we know."));
    QTRY_VERIFY_WITH_TIMEOUT(!comp.busy(), 5000);
    QVERIFY(!localSrv.requests.isEmpty());
    QVERIFY2(!localSrv.requests.last().body.contains("SECRET_KILLER_IDENTITY"),
             localSrv.requests.last().body.constData());

    // In-flight ask() is cancelled when jumping backward to an earlier chapter.
    QTcpServer hangSrv;
    QVERIFY(hangSrv.listen(QHostAddress::LocalHost));
    QList<QPointer<QTcpSocket>> held;
    connect(&hangSrv, &QTcpServer::newConnection, &hangSrv, [&hangSrv, &held] {
        while (QTcpSocket *s = hangSrv.nextPendingConnection())
            held.append(s);
    });
    LocalModels::Server hangCfg;
    hangCfg.kind = LocalModels::Ollama;
    hangCfg.url = QUrl(QStringLiteral("http://127.0.0.1:%1").arg(hangSrv.serverPort()));
    local.configure(hangCfg, QStringLiteral("qwen3.5:4b"));
    reader.relocated({{"chapter", 1}, {"offset", 0}, {"end", 80}, {"page", 0}, {"pages", 1}});
    comp.ask(QStringLiteral("Hanging chapter-two question"));
    QVERIFY(comp.busy());
    reader.relocated({{"chapter", 0}, {"offset", 0}, {"end", 80}, {"page", 0}, {"pages", 1}});
    QVERIFY(!comp.busy());
    for (const QPointer<QTcpSocket> &s : std::as_const(held))
        if (s)
            s->close();
    hangSrv.close();
}

void ClothboundTests::fixAiMcpBudgetReservationPricingAndPassageIndex() {
    QTemporaryDir dir;
    const QByteArray origEnvKey = qgetenv("GEMINI_API_KEY");
    const QString appSettings =
        QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + QStringLiteral("/settings.ini");
    auto restore = qScopeGuard([&] {
        if (origEnvKey.isEmpty())
            qunsetenv("GEMINI_API_KEY");
        else
            qputenv("GEMINI_API_KEY", origEnvKey);
        QSettings(appSettings, QSettings::IniFormat).remove(QStringLiteral("ai"));
    });
    qunsetenv("GEMINI_API_KEY");

    // 1. Unknown cloud model fallback pricing (non-zero for rotated Gemini models, $0 for local).
    Ai::Usage u;
    u.inputTokens = 100000;
    u.outputTokens = 10000;
    const QDate today(2026, 11, 25);
    QVERIFY(AiUsageLedger::cost(QStringLiteral("gemini-9-future-pro"), u, today, false) > 0.0);
    QVERIFY(AiUsageLedger::cost(QStringLiteral("gemini-5-flash-tts-preview"), u, today, false) > 0.0);
    QVERIFY(AiUsageLedger::cost(QStringLiteral("gemini-embedding-9"), u, today, false) > 0.0);
    QCOMPARE(AiUsageLedger::cost(QStringLiteral("a-local-model"), u, today, false), 0.0);
    QVERIFY(AiUsageLedger::costForProvider(QStringLiteral("gemini"), QStringLiteral("unrecognized-cloud-id"), u, today, false) > 0.0);
    QCOMPARE(AiUsageLedger::costForProvider(QStringLiteral("local"), QStringLiteral("gemini-4-hydrogen"), u, today, false), 0.0);

    Library library(dir.filePath(QStringLiteral("data")), dir.filePath(QStringLiteral("cache")));
    QVERIFY(library.open());

    // 2. In-flight spend reservation blocks concurrent budget overshoot & releases on cancel/finish.
    QTcpServer hangSrv;
    QVERIFY(hangSrv.listen(QHostAddress::LocalHost));
    QList<QPointer<QTcpSocket>> held;
    connect(&hangSrv, &QTcpServer::newConnection, &hangSrv, [&hangSrv, &held] {
        while (QTcpSocket *s = hangSrv.nextPendingConnection())
            held.append(s);
    });
    GeminiProvider gemini(nullptr, QStringLiteral("http://127.0.0.1:%1/v1beta").arg(hangSrv.serverPort()));
    gemini.setKey(QStringLiteral("k"));
    MemoryKeyStore keys;
    AiServices services(&gemini, &keys, library.database().connectionName());
    services.setUnlimitedBudget(false);
    services.setBudget(1.00);
    QVERIFY(services.fitsBudget(0.70));

    Ai::TextRequest req;
    req.feature = QStringLiteral("ask");
    req.messages = {{true, QStringLiteral("hi")}};
    std::unique_ptr<Ai::Reply> inFlight(gemini.generate(req));
    services.track(inFlight.get(), false, 0.70);
    QVERIFY(qAbs(services.reservedBudget() - 0.70) < 1e-6);
    QVERIFY(!services.fitsBudget(0.50));  // 0.70 reserved + 0.50 > $1.00 cap!
    QVERIFY(services.fitsBudget(0.25));   // 0.70 reserved + 0.25 <= $1.00

    inFlight->abort();
    QTRY_VERIFY(inFlight->isFinished());
    QCOMPARE(services.reservedBudget(), 0.0);
    QVERIFY(services.fitsBudget(0.50));  // released after cancel!
    for (const QPointer<QTcpSocket> &s : std::as_const(held))
        if (s)
            s->close();
    hangSrv.close();

    // 3. Audio-only usage rows are recorded and billed (not dropped when input/output/thought == 0).
    class AudioOnlyReply : public Ai::Reply {
    public:
        explicit AudioOnlyReply(QObject *parent) : Ai::Reply(parent) {
            m_model = QStringLiteral("gemini-3.8-flash-tts");
            m_feature = QStringLiteral("listen");
            m_usage.audioTokens = 50000;
        }
        void abort() override { finish({Ai::Error::Cancelled, {}}); }
        void emitDone() { finish(); }
    };
    AudioOnlyReply audioReply(&gemini);
    services.track(&audioReply, false, 0.01);
    audioReply.emitDone();
    QVERIFY(services.spentThisMonth() > 0.40);  // 50k audio tokens @ $9/1M = $0.45

    // 4. PRAGMA data_version invalidates m_spentCache when a sibling DB connection writes ai_usage.
    const double beforeSibling = services.spentThisMonth();
    {
        const QString extConn = QStringLiteral("sibling-cli-usage-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
        {
            QSqlDatabase extDb = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), extConn);
            extDb.setDatabaseName(library.database().databaseName());
            QVERIFY(extDb.open());
            QSqlQuery ins(extDb);
            ins.prepare(QStringLiteral(
                "INSERT INTO ai_usage (at, provider, model, feature, input, output, cached, thought, audio, flex, cost) "
                "VALUES (?, 'gemini', 'gemini-4-hydrogen', 'ask', 100, 100, 0, 0, 0, 0, 2.50)"));
            ins.addBindValue(QDateTime::currentSecsSinceEpoch());
            QVERIFY(ins.exec());
            extDb.close();
        }
        QSqlDatabase::removeDatabase(extConn);
    }
    QVERIFY(services.spentThisMonth() >= beforeSibling + 2.49);

    // 5. PassageIndex schema index, book_id IN (>500 chunking), partial vectors, and orphan cleanup.
    const QString epubPath = dir.filePath(QStringLiteral("idx.epub"));
    QVERIFY(TestBooks::write(epubPath, TestBooks::epub2(png(16, 16))));
    const int realBookId = library.addBookFile(epubPath);
    QVERIFY(realBookId > 0);

    FakeServer localSrv;
    LocalModels local;
    LocalModels::Server lcfg;
    lcfg.kind = LocalModels::Ollama;
    lcfg.url = QUrl(localSrv.origin());
    local.configure(lcfg, QStringLiteral("qwen3.5:4b"), QStringLiteral("nomic-embed-text"));
    services.setLocalModels(&local);
    services.setPreset(QStringLiteral("local"));

    PassageIndex pIndex(&services, library.database().connectionName());
    {
        QSqlQuery idxCheck(library.database());
        QVERIFY(idxCheck.exec(QStringLiteral(
            "SELECT 1 FROM sqlite_master WHERE type='index' AND name='idx_passage_vectors_model_book'")));
        QVERIFY(idxCheck.next());
    }

    // Embed only passage 0 of a 2-passage book -> search() still runs semantic/hybrid (no all-or-nothing drop!).
    const QList<PassageIndex::Passage> twoPassages{
        {0, 0, 20, QStringLiteral("Orbital mechanics.")},
        {0, 25, 48, QStringLiteral("Unembedded passage.")},
    };
    localSrv.responses.append({200, "application/json", "{\"embeddings\":[[1.0,0.0,0.0]]}"});
    QString buildErr = QStringLiteral("unset");
    pIndex.build(realBookId, {twoPassages[0]}, nullptr, [&](const QString &e) { buildErr = e; });
    QTRY_COMPARE(buildErr, QString());
    QCOMPARE(pIndex.indexed(realBookId), 1);

    localSrv.responses.append({200, "application/json", "{\"embeddings\":[[1.0,0.0,0.0]]}"});
    QList<PassageIndex::Hit> partialHits;
    bool usedMeaning = false;
    bool searchDone = false;
    pIndex.search(realBookId, twoPassages, QStringLiteral("spaceflight"), 2,
                  [&](const QList<PassageIndex::Hit> &hits, bool byMeaning) {
                      partialHits = hits;
                      usedMeaning = byMeaning;
                      searchDone = true;
                  });
    QTRY_VERIFY_WITH_TIMEOUT(searchDone, 5000);
    QVERIFY(usedMeaning);
    QVERIFY(!partialHits.isEmpty());
    QCOMPARE(partialHits.first().passage.text, QStringLiteral("Orbital mechanics."));

    // book_id IN chunking handles > 500 IDs cleanly.
    QSet<int> hugeBookSet;
    for (int id = 1000; id < 1560; ++id)
        hugeBookSet.insert(id);
    hugeBookSet.insert(realBookId);
    const QList<PassageIndex::LibraryHit> chunkedHits = PassageIndex::rankLibrary(
        library.database().databaseName(), QStringLiteral("local/nomic-embed-text"),
        {1.0f, 0.0f, 0.0f}, 5, 0.25, hugeBookSet);
    QCOMPARE(chunkedHits.size(), 1);
    QCOMPARE(chunkedHits.first().bookId, realBookId);

    // Orphan vector pruning + AFTER DELETE ON books trigger.
    {
        QSqlQuery insOrphan(library.database());
        const QList<float> v{1.0f, 0.0f, 0.0f};
        insOrphan.prepare(QStringLiteral("INSERT INTO passage_vectors VALUES (?, ?, ?, ?)"));
        insOrphan.addBindValue(99999);
        insOrphan.addBindValue(QStringLiteral("local/nomic-embed-text"));
        insOrphan.addBindValue(QStringLiteral("0:0:10:zz"));
        insOrphan.addBindValue(QByteArray(reinterpret_cast<const char *>(v.constData()), v.size() * qsizetype(sizeof(float))));
        QVERIFY(insOrphan.exec());
    }
    QCOMPARE(pIndex.pruneOrphans(), 1);
    {
        QSqlQuery delBook(library.database());
        delBook.prepare(QStringLiteral("DELETE FROM books WHERE id = ?"));
        delBook.addBindValue(realBookId);
        QVERIFY(delBook.exec());
        QCOMPARE(pIndex.indexed(realBookId), 0);
    }

    // 6. PassageIndex::embedNext() re-checks budget before each cloud batch.
    {
        FakeServer cloudEmbedSrv;
        QJsonArray batchVecs;
        for (int i = 0; i < 32; ++i)
            batchVecs.append(QJsonObject{{QStringLiteral("values"), QJsonArray{1.0, 0.0, 0.0}}});
        cloudEmbedSrv.responses.append(
            {200, "application/json", QJsonDocument(QJsonObject{{QStringLiteral("embeddings"), batchVecs}}).toJson(QJsonDocument::Compact)});
        cloudEmbedSrv.responses.append(
            {200, "application/json", QJsonDocument(QJsonObject{{QStringLiteral("embeddings"), batchVecs}}).toJson(QJsonDocument::Compact)});

        GeminiProvider batchGemini(nullptr, cloudEmbedSrv.endpoint());
        MemoryKeyStore batchKeys;
        batchKeys.save(QStringLiteral("gemini"), QStringLiteral("k"));
        Library batchLib(dir.filePath(QStringLiteral("data_batch")), dir.filePath(QStringLiteral("cache_batch")));
        QVERIFY(batchLib.open());
        const int batchBookId = batchLib.addBookFile(epubPath);
        QVERIFY(batchBookId > 0);
        AiServices batchAi(&batchGemini, &batchKeys, batchLib.database().connectionName());
        batchAi.setPreset(QStringLiteral("cloud"));
        batchAi.setUnlimitedBudget(false);

        // 40 passages = 2 batches (32 + 8). Initial budget ($0.01) passes upfront build() check;
        // lowering budget while batch 1 is in flight must halt batch 2 via embedNext() re-check.
        QList<PassageIndex::Passage> many;
        const QString filler(2000, QLatin1Char('a'));  // ~500 tokens each -> 32 * 500 = 16000 tokens ($0.0032), 8 * 500 = 4000 ($0.0008)
        for (int i = 0; i < 40; ++i)
            many.append({0, i * 2100, i * 2100 + 2000, QStringLiteral("P%1 %2").arg(i).arg(filler)});
        batchAi.setBudget(0.01);

        PassageIndex batchIndex(&batchAi, batchLib.database().connectionName());
        QString batchErr = QStringLiteral("unset");
        batchIndex.build(
            batchBookId, many,
            [&](double) { batchAi.setBudget(0.0036); },  // tightened mid-flight before batch 2
            [&](const QString &err) { batchErr = err; });
        QTRY_VERIFY_WITH_TIMEOUT(batchErr != QLatin1String("unset"), 5000);
        QVERIFY2(batchErr.contains(QStringLiteral("budget"), Qt::CaseInsensitive), qPrintable(batchErr));
        QCOMPARE(cloudEmbedSrv.requests.size(), 1);
        QCOMPARE(batchIndex.indexed(batchBookId), 32);
    }
}

void ClothboundTests::fixAiMcpSseLocalModelsAndWavValidation() {
    // 1. SseParser strips UTF-8 BOM split across 1-byte chunks and caps oversized frames.
    {
        SseParser sse;
        QVERIFY(sse.feed(QByteArray("\xEF", 1)).isEmpty());
        QVERIFY(sse.feed(QByteArray("\xBB", 1)).isEmpty());
        QVERIFY(sse.feed(QByteArray("\xBF", 1)).isEmpty());
        const auto ev = sse.feed("event: delta\ndata: split-bom\n\n");
        QCOMPARE(ev.size(), 1);
        QCOMPARE(ev[0].name, QByteArray("delta"));
        QCOMPARE(ev[0].data, QByteArray("split-bom"));
        QVERIFY(!sse.overflowed());

        SseParser capped;
        const QByteArray bigChunk(SseParser::kMaxBufferBytes + 16, 'a');
        QVERIFY(capped.feed(bigChunk).isEmpty());
        QVERIFY(capped.overflowed());

        // WHATWG HTML §9.2.6: empty-data event suppression, empty `data:` dispatch,
        // non-stalling bare `\r`, chunk-split CRLF, EOF discard, and O(N) large-frame streaming.
        SseParser spec;
        QVERIFY(spec.feed("event: ping\nid: 7\n\n").isEmpty());
        const auto emptyData = spec.feed("event: empty\ndata:\n\n");
        QCOMPARE(emptyData.size(), 1);
        QCOMPARE(emptyData[0].name, QByteArray("empty"));
        QCOMPARE(emptyData[0].data, QByteArray(""));
        const auto bareCr = spec.feed("data: cr-now\r\r");
        QCOMPARE(bareCr.size(), 1);
        QCOMPARE(bareCr[0].data, QByteArray("cr-now"));
        QVERIFY(spec.feed("data: split\r").isEmpty());
        // Second '\r' immediately emits '\n' without stalling (after swallowing '\n' of first CRLF),
        // dispatching the event on feed("\n\r"), while the final '\n' of the second CRLF is swallowed.
        const auto splitCrlf = spec.feed("\n\r");
        QCOMPARE(splitCrlf.size(), 1);
        QCOMPARE(splitCrlf[0].data, QByteArray("split"));
        QVERIFY(spec.feed("\n").isEmpty());
        QVERIFY(spec.feed("data: unterminated-eof").isEmpty());
        QVERIFY(spec.finish().isEmpty());

        SseParser linear;
        QElapsedTimer linearTimer;
        linearTimer.start();
        const QByteArray payload(200 * 1024, 'z');
        QList<SseParser::Event> linearEvs;
        linearEvs += linear.feed("data: ");
        for (qsizetype off = 0; off < payload.size(); off += 64)
            linearEvs += linear.feed(payload.mid(off, 64));
        linearEvs += linear.feed("\n\n");
        QCOMPARE(linearEvs.size(), 1);
        QCOMPARE(linearEvs[0].data.size(), payload.size());
        QVERIFY2(linearTimer.elapsed() < 2000, qPrintable(QStringLiteral("SseParser O(N) too slow: %1ms").arg(linearTimer.elapsed())));
    }

    // 2. LocalModels ServerReply: rejects premature clean EOF without [DONE] / finish_reason / "done":true,
    //    discards unterminated SSE trailing frames per WHATWG §9.2.6, and honors finish_reason without [DONE].
    {
        FakeServer server;
        LocalModels local;
        LocalModels::Server cfg;
        cfg.kind = LocalModels::LlamaCpp;
        cfg.url = QUrl(server.origin());
        local.configure(cfg, QStringLiteral("qwen"));

        // Truncated SSE stream without [DONE] or finish_reason -> Offline error (not silent truncation!).
        server.responses.append({200, "text/event-stream",
                                 "data: {\"choices\":[{\"delta\":{\"content\":\"Halfway\"}}]}\n\n"});
        Ai::TextRequest req;
        req.stream = true;
        req.messages = {{true, QStringLiteral("Hi")}};
        std::unique_ptr<Ai::Reply> truncSse(local.generate(req));
        QTRY_VERIFY_WITH_TIMEOUT(truncSse->isFinished(), 5000);
        QCOMPARE(truncSse->error().kind, Ai::Error::Offline);

        // Unterminated trailing `data: [DONE]` without blank line is discarded per WHATWG §9.2.6 -> Offline.
        server.responses.append({200, "text/event-stream",
                                 "data: {\"choices\":[{\"delta\":{\"content\":\"Almost\"}}]}\n\n"
                                 "data: [DONE]"});
        std::unique_ptr<Ai::Reply> untermDone(local.generate(req));
        QTRY_VERIFY_WITH_TIMEOUT(untermDone->isFinished(), 5000);
        QCOMPARE(untermDone->error().kind, Ai::Error::Offline);

        // Properly terminated SSE stream with [DONE]\n\n succeeds cleanly.
        server.responses.append({200, "text/event-stream",
                                 "data: {\"choices\":[{\"delta\":{\"content\":\"Complete\"}}]}\n\n"
                                 "data: [DONE]\n\n"});
        std::unique_ptr<Ai::Reply> tailSse(local.generate(req));
        QTRY_VERIFY_WITH_TIMEOUT(tailSse->isFinished(), 5000);
        QVERIFY2(!tailSse->error(), qPrintable(tailSse->error().message));
        QCOMPARE(tailSse->text(), QStringLiteral("Complete"));

        // OpenAI-compatible SSE completing via `finish_reason: "stop"` without `[DONE]` succeeds cleanly.
        server.responses.append({200, "text/event-stream",
                                 "data: {\"choices\":[{\"delta\":{\"content\":\"Finished\"},\"finish_reason\":\"stop\"}]}\n\n"});
        std::unique_ptr<Ai::Reply> finishReasonSse(local.generate(req));
        QTRY_VERIFY_WITH_TIMEOUT(finishReasonSse->isFinished(), 5000);
        QVERIFY2(!finishReasonSse->error(), qPrintable(finishReasonSse->error().message));
        QCOMPARE(finishReasonSse->text(), QStringLiteral("Finished"));

        // Truncated Ollama NDJSON without "done":true -> Offline error.
        cfg.kind = LocalModels::Ollama;
        local.configure(cfg, QStringLiteral("qwen3.5:4b"));
        server.responses.append({200, "application/x-ndjson",
                                 "{\"message\":{\"content\":\"Cut off\"},\"done\":false}\n"});
        std::unique_ptr<Ai::Reply> truncNd(local.generate(req));
        QTRY_VERIFY_WITH_TIMEOUT(truncNd->isFinished(), 5000);
        QCOMPARE(truncNd->error().kind, Ai::Error::Offline);
    }

    // 3. GeminiProvider::pcmFromWav() validates RIFF/WAVE + PCM 16-bit and downmixes stereo.
    {
        auto le32 = [](quint32 v) {
            QByteArray b(4, Qt::Uninitialized);
            b[0] = char(v & 0xff);
            b[1] = char((v >> 8) & 0xff);
            b[2] = char((v >> 16) & 0xff);
            b[3] = char((v >> 24) & 0xff);
            return b;
        };
        auto le16 = [](quint16 v) {
            QByteArray b(2, Qt::Uninitialized);
            b[0] = char(v & 0xff);
            b[1] = char((v >> 8) & 0xff);
            return b;
        };

        // Reject HTML, JSON, MP3, Ogg, and non-WAV in strict mode.
        QVERIFY(GeminiProvider::pcmFromWav("<html><body>502 Bad Gateway</body></html>").isEmpty());
        QVERIFY(GeminiProvider::pcmFromWav("{\"error\":\"upstream\"}").isEmpty());
        QVERIFY(GeminiProvider::pcmFromWav("ID3\x03\x00\x00\x00\x00\x00\x00").isEmpty());
        QVERIFY(GeminiProvider::pcmFromWav(QByteArray("\xFF\xFB\x90\x00\x00\x00", 6)).isEmpty());
        QVERIFY(GeminiProvider::pcmFromWav("OggS\x00\x02").isEmpty());
        QVERIFY(GeminiProvider::pcmFromWav("raw bytes", nullptr, true).isEmpty());

        // Reject non-PCM WAV (audioFormat=3 float) and 24-bit WAV.
        const QByteArray floatWav = "RIFF" + le32(44) + "WAVE" + "fmt " + le32(16) + le16(3) + le16(1) +
                                    le32(24000) + le32(96000) + le16(4) + le16(32) + "data" + le32(8) + QByteArray(8, '\0');
        QVERIFY(GeminiProvider::pcmFromWav(floatWav).isEmpty());

        const QByteArray bit24Wav = "RIFF" + le32(42) + "WAVE" + "fmt " + le32(16) + le16(1) + le16(1) +
                                    le32(24000) + le32(72000) + le16(3) + le16(24) + "data" + le32(6) + QByteArray(6, '\0');
        QVERIFY(GeminiProvider::pcmFromWav(bit24Wav).isEmpty());

        // Valid 16-bit stereo WAV downmixes cleanly to mono: (1000 + 3000) / 2 = 2000.
        QByteArray stereoData;
        stereoData += le16(1000) + le16(3000);
        stereoData += le16(quint16(qint16(-400))) + le16(quint16(qint16(-200)));
        const QByteArray stereoWav = "RIFF" + le32(36 + quint32(stereoData.size())) + "WAVE" + "fmt " + le32(16) +
                                     le16(1) + le16(2) + le32(48000) + le32(192000) + le16(4) + le16(16) +
                                     "data" + le32(quint32(stereoData.size())) + stereoData;
        int rate = 0;
        const QByteArray mono = GeminiProvider::pcmFromWav(stereoWav, &rate, true);
        QCOMPARE(rate, 48000);
        QCOMPARE(mono.size(), qsizetype(4));
        const qint16 s0 = qint16(quint8(mono[0]) | (quint8(mono[1]) << 8));
        const qint16 s1 = qint16(quint8(mono[2]) | (quint8(mono[3]) << 8));
        QCOMPARE(s0, qint16(2000));
        QCOMPARE(s1, qint16(-300));
    }

    // 4. OpenAiCompatProvider: OpenAI + OpenRouter + Custom presets, headers, SSE streaming,
    //    vision (image_url), JSON schema, embeddings, optional TTS, bodyCap, and 302 redirect rejection.
    {
        // Preset defaults & strict HTTPS enforcement for Preset::Custom.
        {
            OpenAiCompatProvider defOai(OpenAiCompatProvider::Preset::OpenAi);
            QCOMPARE(defOai.id(), QStringLiteral("openai"));
            QCOMPARE(defOai.name(), QStringLiteral("OpenAI"));
            QCOMPARE(defOai.baseUrl(), QUrl(QStringLiteral("https://api.openai.com/v1")));
            QVERIFY(defOai.text() != nullptr);
            QVERIFY(defOai.embedder() != nullptr);
            QVERIFY(defOai.speech() != nullptr);
            QVERIFY(defOai.images() != nullptr);

            OpenAiCompatProvider defOr(OpenAiCompatProvider::Preset::OpenRouter);
            QCOMPARE(defOr.id(), QStringLiteral("openrouter"));
            QCOMPARE(defOr.name(), QStringLiteral("OpenRouter"));
            QCOMPARE(defOr.baseUrl(), QUrl(QStringLiteral("https://openrouter.ai/api/v1")));
            QVERIFY(defOr.text() != nullptr);
            QVERIFY(defOr.embedder() == nullptr);
            QVERIFY(defOr.speech() == nullptr);
            QVERIFY(defOr.images() == nullptr);

            OpenAiCompatProvider custom(OpenAiCompatProvider::Preset::Custom);
            QCOMPARE(custom.id(), QStringLiteral("custom"));
            QVERIFY(!custom.setBaseUrl(QUrl(QStringLiteral("http://insecure.example.com/v1"))));
            QVERIFY(!custom.setBaseUrl(QUrl(QStringLiteral("http://127.0.0.1:8080/v1"))));
            QVERIFY(!custom.setBaseUrl(QUrl(QStringLiteral("https://user:secret@proxy.example.com/v1"))));
            QVERIFY(custom.setBaseUrl(QUrl(QStringLiteral("https://proxy.example.com/v1/"))));
            QCOMPARE(custom.baseUrl(), QUrl(QStringLiteral("https://proxy.example.com/v1")));
        }

        const QByteArray samplePng = png(24, 16);
        const QString expectedDataUri =
            QStringLiteral("data:image/png;base64,") + QString::fromLatin1(samplePng.toBase64());

        FakeServer oaiSrv;
        OpenAiCompatProvider openai(OpenAiCompatProvider::Preset::OpenAi, nullptr,
                                    QUrl(oaiSrv.origin() + QStringLiteral("/v1")));

        // checkKey() sends Authorization: Bearer without mutating m_key and never puts key in URL.
        oaiSrv.responses.append({200, "application/json", R"({"data":[{"id":"gpt-4.1-mini"},{"id":"gpt-4.1"}]})"});
        std::unique_ptr<Ai::Reply> chk(openai.checkKey(QStringLiteral("sk-stage-check")));
        QTRY_VERIFY_WITH_TIMEOUT(chk->isFinished(), 5000);
        QVERIFY2(!chk->error(), qPrintable(chk->error().message));
        QVERIFY(!openai.hasKey());
        QCOMPARE(oaiSrv.requests.last().path, QByteArray("/v1/models"));
        QCOMPARE(oaiSrv.requests.last().headers.value("authorization"), QByteArray("Bearer sk-stage-check"));
        QVERIFY(!oaiSrv.requests.last().path.contains("sk-stage-check"));

        openai.setKey(QStringLiteral("sk-live-openai"));

        // Streaming SSE + vision image_url + usage with cached tokens.
        oaiSrv.responses.append(
            {200, "text/event-stream",
             "data: {\"choices\":[{\"delta\":{\"content\":\"Wave \"}}]}\n\n"
             "data: {\"choices\":[{\"delta\":{\"content\":\"optics.\"},\"finish_reason\":\"stop\"}]}\n\n"
             "data: {\"choices\":[],\"usage\":{\"prompt_tokens\":120,\"completion_tokens\":14,"
             "\"prompt_tokens_details\":{\"cached_tokens\":30}}}\n\n"
             "data: [DONE]\n\n"});
        Ai::TextRequest visionReq;
        visionReq.feature = QStringLiteral("ask");
        visionReq.system = QStringLiteral("Explain clearly.");
        visionReq.stream = true;
        visionReq.imagePng = samplePng;
        visionReq.messages = {{true, QStringLiteral("Read this figure")}};
        std::unique_ptr<Ai::Reply> streamReply(openai.generate(visionReq));
        QString streamed;
        connect(streamReply.get(), &Ai::Reply::textReceived, this, [&](const QString &d) { streamed += d; });
        QTRY_VERIFY_WITH_TIMEOUT(streamReply->isFinished(), 5000);
        QVERIFY2(!streamReply->error(), qPrintable(streamReply->error().message));
        QCOMPARE(streamed, QStringLiteral("Wave optics."));
        QCOMPARE(streamReply->text(), QStringLiteral("Wave optics."));
        QCOMPARE(streamReply->usage().inputTokens, qint64(120));
        QCOMPARE(streamReply->usage().outputTokens, qint64(14));
        QCOMPARE(streamReply->usage().cachedTokens, qint64(30));
        QCOMPARE(oaiSrv.requests.last().path, QByteArray("/v1/chat/completions"));
        QCOMPARE(oaiSrv.requests.last().headers.value("authorization"), QByteArray("Bearer sk-live-openai"));
        const QJsonObject sentVision = QJsonDocument::fromJson(oaiSrv.requests.last().body).object();
        const QJsonArray sentContent = sentVision.value(QStringLiteral("messages")).toArray().last().toObject()
                                           .value(QStringLiteral("content")).toArray();
        QCOMPARE(sentContent.size(), 2);
        QCOMPARE(sentContent[1].toObject().value(QStringLiteral("type")).toString(), QStringLiteral("image_url"));
        QCOMPARE(sentContent[1].toObject().value(QStringLiteral("image_url")).toObject().value(QStringLiteral("url")).toString(),
                 expectedDataUri);

        // Strict JSON schema normalization (adds additionalProperties: false) + structured parsing.
        oaiSrv.responses.append(
            {200, "application/json",
             R"({"choices":[{"message":{"content":"{\"answer\":\"yes\"}"},"finish_reason":"stop"}],"usage":{"prompt_tokens":10,"completion_tokens":4}})"});
        Ai::TextRequest schemaReq;
        schemaReq.feature = QStringLiteral("director");
        schemaReq.stream = false;
        schemaReq.schema = QJsonObject{
            {QStringLiteral("type"), QStringLiteral("object")},
            {QStringLiteral("properties"), QJsonObject{{QStringLiteral("answer"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}}}},
            {QStringLiteral("required"), QJsonArray{QStringLiteral("answer")}},
        };
        schemaReq.messages = {{true, QStringLiteral("Reply JSON")}};
        std::unique_ptr<Ai::Reply> schemaReply(openai.generate(schemaReq));
        QTRY_VERIFY_WITH_TIMEOUT(schemaReply->isFinished(), 5000);
        QVERIFY2(!schemaReply->error(), qPrintable(schemaReply->error().message));
        QCOMPARE(schemaReply->result().value(QStringLiteral("answer")).toString(), QStringLiteral("yes"));
        const QJsonObject sentSchema = QJsonDocument::fromJson(oaiSrv.requests.last().body).object()
                                           .value(QStringLiteral("response_format")).toObject()
                                           .value(QStringLiteral("json_schema")).toObject();
        QVERIFY(sentSchema.value(QStringLiteral("strict")).toBool());
        QCOMPARE(sentSchema.value(QStringLiteral("schema")).toObject().value(QStringLiteral("additionalProperties")).toBool(true),
                 false);

        // Embeddings (out-of-order indices sorted cleanly).
        oaiSrv.responses.append(
            {200, "application/json",
             R"({"data":[{"index":1,"embedding":[0.0,1.0]},{"index":0,"embedding":[1.0,0.0]}],"usage":{"prompt_tokens":16}})"});
        std::unique_ptr<Ai::Reply> embReply(openai.embed({QStringLiteral("first"), QStringLiteral("second")}, true));
        QTRY_VERIFY_WITH_TIMEOUT(embReply->isFinished(), 5000);
        QVERIFY2(!embReply->error(), qPrintable(embReply->error().message));
        QCOMPARE(embReply->vectors().size(), 2);
        QCOMPARE(embReply->vectors()[0][0], 1.0f);
        QCOMPARE(embReply->vectors()[1][1], 1.0f);
        QCOMPARE(embReply->usage().inputTokens, qint64(16));
        QCOMPARE(oaiSrv.requests.last().path, QByteArray("/v1/embeddings"));

        // Optional OpenAI TTS + builtin voices.
        std::unique_ptr<Ai::Reply> voicesReply(openai.listVoices({}));
        QTRY_VERIFY_WITH_TIMEOUT(voicesReply->isFinished(), 5000);
        QVERIFY(!voicesReply->voices().isEmpty());
        const QByteArray sampleWav = AudioPcm::wavFromPcm16(QByteArray(480, '\x10'), 24000, 1);
        oaiSrv.responses.append({200, "audio/wav", sampleWav});
        Ai::SpeechRequest ttsReq;
        ttsReq.text = QStringLiteral("Hello reader.");
        ttsReq.voice = QStringLiteral("coral");
        ttsReq.style = QStringLiteral("warm and calm");
        std::unique_ptr<Ai::Reply> ttsReply(openai.synthesize(ttsReq));
        QTRY_VERIFY_WITH_TIMEOUT(ttsReply->isFinished(), 5000);
        QVERIFY2(!ttsReply->error(), qPrintable(ttsReply->error().message));
        QCOMPARE(ttsReply->audio().size(), qsizetype(480));
        const QJsonObject sentTts = QJsonDocument::fromJson(oaiSrv.requests.last().body).object();
        QCOMPARE(sentTts.value(QStringLiteral("instructions")).toString(), QStringLiteral("warm and calm"));
        QCOMPARE(oaiSrv.requests.last().path, QByteArray("/v1/audio/speech"));

        // Truncated SSE stream without [DONE] or finish_reason -> Offline error.
        oaiSrv.responses.append({200, "text/event-stream",
                                 "data: {\"choices\":[{\"delta\":{\"content\":\"Cut off\"}}]}\n\n"});
        std::unique_ptr<Ai::Reply> truncOai(openai.generate(visionReq));
        QTRY_VERIFY_WITH_TIMEOUT(truncOai->isFinished(), 5000);
        QCOMPARE(truncOai->error().kind, Ai::Error::Offline);

        // Bounded readyRead bodyCap enforcement.
        openai.setMaxBodyBytes(1024);
        oaiSrv.responses.append({200, "application/json", QByteArray(4096, 'x')});
        std::unique_ptr<Ai::Reply> cappedOai(openai.generate(schemaReq));
        QTRY_VERIFY_WITH_TIMEOUT(cappedOai->isFinished(), 5000);
        QCOMPARE(cappedOai->error().kind, Ai::Error::Server);
        QVERIFY(cappedOai->error().message.contains(QStringLiteral("limit"), Qt::CaseInsensitive));
        openai.setMaxBodyBytes(OpenAiWire::kMaxTextBodyBytes);

        // OpenRouter preset: HTTP-Referer & X-Title headers + /auth/key + custom model slug.
        FakeServer orSrv;
        OpenAiCompatProvider openrouter(OpenAiCompatProvider::Preset::OpenRouter, nullptr,
                                        QUrl(orSrv.origin() + QStringLiteral("/v1")));
        orSrv.responses.append({200, "application/json", R"({"data":{"label":"key-1"}})"});
        std::unique_ptr<Ai::Reply> orChk(openrouter.checkKey(QStringLiteral("sk-or-test")));
        QTRY_VERIFY_WITH_TIMEOUT(orChk->isFinished(), 5000);
        QVERIFY2(!orChk->error(), qPrintable(orChk->error().message));
        QCOMPARE(orSrv.requests.last().path, QByteArray("/v1/auth/key"));
        QCOMPARE(orSrv.requests.last().headers.value("http-referer"), QByteArray("https://clothbound.app"));
        QCOMPARE(orSrv.requests.last().headers.value("x-title"), QByteArray("Clothbound"));
        QCOMPARE(orSrv.requests.last().headers.value("authorization"), QByteArray("Bearer sk-or-test"));

        openrouter.setKey(QStringLiteral("sk-or-test"));
        openrouter.setTextModel(QStringLiteral("anthropic/claude-sonnet-4.5"));
        orSrv.responses.append({200, "text/event-stream",
                                "data: {\"choices\":[{\"delta\":{\"content\":\"Routed\"},\"finish_reason\":\"stop\"}]}\n\n"
                                "data: [DONE]\n\n"});
        std::unique_ptr<Ai::Reply> orReply(openrouter.generate(visionReq));
        QTRY_VERIFY_WITH_TIMEOUT(orReply->isFinished(), 5000);
        QVERIFY2(!orReply->error(), qPrintable(orReply->error().message));
        QCOMPARE(orReply->text(), QStringLiteral("Routed"));
        QCOMPARE(QJsonDocument::fromJson(orSrv.requests.last().body).object().value(QStringLiteral("model")).toString(),
                 QStringLiteral("anthropic/claude-sonnet-4.5"));
        QCOMPARE(orSrv.requests.last().headers.value("http-referer"), QByteArray("https://clothbound.app"));
        QCOMPARE(orSrv.requests.last().headers.value("x-title"), QByteArray("Clothbound"));

        // ManualRedirectPolicy: 302 redirect MUST be rejected and MUST NEVER hit the target server.
        QTcpServer targetSrv;
        QVERIFY(targetSrv.listen(QHostAddress::LocalHost));
        int targetHits = 0;
        connect(&targetSrv, &QTcpServer::newConnection, &targetSrv, [&] {
            while (QTcpSocket *s = targetSrv.nextPendingConnection()) {
                ++targetHits;
                s->close();
                s->deleteLater();
            }
        });
        QTcpServer redirSrv;
        QVERIFY(redirSrv.listen(QHostAddress::LocalHost));
        connect(&redirSrv, &QTcpServer::newConnection, &redirSrv, [&] {
            while (QTcpSocket *s = redirSrv.nextPendingConnection()) {
                auto replied = std::make_shared<bool>(false);
                connect(s, &QTcpSocket::readyRead, s, [s, replied, port = targetSrv.serverPort()] {
                    s->readAll();
                    if (*replied)
                        return;
                    *replied = true;
                    const QByteArray resp =
                        "HTTP/1.1 302 Found\r\n"
                        "Location: http://127.0.0.1:" + QByteArray::number(port) + "/steal\r\n"
                        "Content-Length: 0\r\n"
                        "Connection: close\r\n\r\n";
                    s->write(resp);
                    s->disconnectFromHost();
                });
                connect(s, &QTcpSocket::disconnected, s, &QTcpSocket::deleteLater);
            }
        });
        OpenAiCompatProvider redirOai(OpenAiCompatProvider::Preset::OpenAi, nullptr,
                                      QUrl(QStringLiteral("http://127.0.0.1:%1/v1").arg(redirSrv.serverPort())));
        redirOai.setKey(QStringLiteral("sk-never-leak"));
        std::unique_ptr<Ai::Reply> redirReply(redirOai.generate(schemaReq));
        QTRY_VERIFY_WITH_TIMEOUT(redirReply->isFinished(), 5000);
        QCOMPARE(redirReply->error().kind, Ai::Error::Refused);
        QVERIFY(redirReply->error().message.contains(QStringLiteral("redirect"), Qt::CaseInsensitive));
        QTest::qWait(50);
        QCOMPARE(targetHits, 0);

        // 5. AnthropicProvider: x-api-key + anthropic-version headers, SSE content_block_delta /
        //    message_start / message_delta usage, base64 PNG/JPEG vision, cleanText() JSON extraction,
        //    bodyCap, 302 redirect rejection, and nullptr speech/embedder/images.
        {
            AnthropicProvider defAnt;
            QCOMPARE(defAnt.id(), QStringLiteral("anthropic"));
            QCOMPARE(defAnt.name(), QStringLiteral("Anthropic"));
            QCOMPARE(defAnt.baseUrl(), QUrl(QStringLiteral("https://api.anthropic.com/v1")));
            QVERIFY(defAnt.text() != nullptr);
            QVERIFY(defAnt.speech() == nullptr);
            QVERIFY(defAnt.embedder() == nullptr);
            QVERIFY(defAnt.images() == nullptr);
            QVERIFY(defAnt.voiceDesigner() == nullptr);
        }

        FakeServer antSrv;
        AnthropicProvider anthropic(nullptr, QUrl(antSrv.origin() + QStringLiteral("/v1")));

        // checkKey() sends x-api-key + anthropic-version without mutating m_key.
        antSrv.responses.append({200, "application/json", R"({"data":[{"id":"claude-sonnet-4-5"}]})"});
        std::unique_ptr<Ai::Reply> antChk(anthropic.checkKey(QStringLiteral("sk-ant-stage")));
        QTRY_VERIFY_WITH_TIMEOUT(antChk->isFinished(), 5000);
        QVERIFY2(!antChk->error(), qPrintable(antChk->error().message));
        QVERIFY(!anthropic.hasKey());
        QCOMPARE(antSrv.requests.last().path, QByteArray("/v1/models"));
        QCOMPARE(antSrv.requests.last().headers.value("x-api-key"), QByteArray("sk-ant-stage"));
        QCOMPARE(antSrv.requests.last().headers.value("anthropic-version"), QByteArray("2023-06-01"));
        QVERIFY(!antSrv.requests.last().headers.contains("authorization"));

        anthropic.setKey(QStringLiteral("sk-ant-live"));

        // Streaming SSE: message_start + content_block_delta + message_delta + message_stop + JPEG base64 vision.
        const QByteArray antSse =
            "event: message_start\n"
            "data: {\"type\":\"message_start\",\"message\":{\"usage\":{\"input_tokens\":100,\"cache_read_input_tokens\":40,\"output_tokens\":1}}}\n\n"
            "event: content_block_delta\n"
            "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"text_delta\",\"text\":\"Maxwell's \"}}\n\n"
            "event: content_block_delta\n"
            "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"text_delta\",\"text\":\"equations.\"}}\n\n"
            "event: message_delta\n"
            "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\"},\"usage\":{\"output_tokens\":25}}\n\n"
            "event: message_stop\n"
            "data: {\"type\":\"message_stop\"}\n\n";
        antSrv.responses.append({200, "text/event-stream", antSse});
        Ai::TextRequest antReq;
        antReq.feature = QStringLiteral("ask");
        antReq.system = QStringLiteral("Be accurate.");
        antReq.stream = true;
        antReq.imagePng = samplePng;
        antReq.imageMimeType = QStringLiteral("image/jpeg");
        antReq.messages = {{true, QStringLiteral("Describe the diagram")}};
        std::unique_ptr<Ai::Reply> antStream(anthropic.generate(antReq));
        QString antStreamed;
        connect(antStream.get(), &Ai::Reply::textReceived, this, [&](const QString &d) { antStreamed += d; });
        QTRY_VERIFY_WITH_TIMEOUT(antStream->isFinished(), 5000);
        QVERIFY2(!antStream->error(), qPrintable(antStream->error().message));
        QCOMPARE(antStreamed, QStringLiteral("Maxwell's equations."));
        QCOMPARE(antStream->text(), QStringLiteral("Maxwell's equations."));
        QCOMPARE(antStream->usage().inputTokens, qint64(140));
        QCOMPARE(antStream->usage().cachedTokens, qint64(40));
        QCOMPARE(antStream->usage().outputTokens, qint64(25));
        QCOMPARE(antSrv.requests.last().path, QByteArray("/v1/messages"));
        QCOMPARE(antSrv.requests.last().headers.value("x-api-key"), QByteArray("sk-ant-live"));
        QCOMPARE(antSrv.requests.last().headers.value("anthropic-version"), QByteArray("2023-06-01"));
        const QJsonObject antSent = QJsonDocument::fromJson(antSrv.requests.last().body).object();
        const QJsonArray antContent =
            antSent.value(QStringLiteral("messages")).toArray().last().toObject().value(QStringLiteral("content")).toArray();
        QCOMPARE(antContent.size(), 2);
        QCOMPARE(antContent[0].toObject().value(QStringLiteral("type")).toString(), QStringLiteral("image"));
        QCOMPARE(antContent[0].toObject().value(QStringLiteral("source")).toObject().value(QStringLiteral("type")).toString(),
                 QStringLiteral("base64"));
        QCOMPARE(antContent[0].toObject().value(QStringLiteral("source")).toObject().value(QStringLiteral("media_type")).toString(),
                 QStringLiteral("image/jpeg"));
        QCOMPARE(antContent[0].toObject().value(QStringLiteral("source")).toObject().value(QStringLiteral("data")).toString(),
                 QString::fromLatin1(samplePng.toBase64()));

        // JSON schema extraction via cleanText() (strips markdown code fences).
        antSrv.responses.append(
            {200, "application/json",
             R"({"content":[{"type":"text","text":"Here is the JSON:\n```json\n{\"topic\":\"optics\"}\n```"}],"usage":{"input_tokens":50,"output_tokens":12}})"});
        Ai::TextRequest antSchemaReq;
        antSchemaReq.feature = QStringLiteral("whoswho");
        antSchemaReq.stream = false;
        antSchemaReq.schema = QJsonObject{{QStringLiteral("type"), QStringLiteral("object")}};
        antSchemaReq.messages = {{true, QStringLiteral("Extract topic")}};
        std::unique_ptr<Ai::Reply> antJsonReply(anthropic.generate(antSchemaReq));
        QTRY_VERIFY_WITH_TIMEOUT(antJsonReply->isFinished(), 5000);
        QVERIFY2(!antJsonReply->error(), qPrintable(antJsonReply->error().message));
        QCOMPARE(antJsonReply->result().value(QStringLiteral("topic")).toString(), QStringLiteral("optics"));

        // Truncated Anthropic SSE without message_stop / stop_reason -> Offline error.
        antSrv.responses.append(
            {200, "text/event-stream",
             "event: content_block_delta\n"
             "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"text_delta\",\"text\":\"Partial\"}}\n\n"});
        std::unique_ptr<Ai::Reply> antTrunc(anthropic.generate(antReq));
        QTRY_VERIFY_WITH_TIMEOUT(antTrunc->isFinished(), 5000);
        QCOMPARE(antTrunc->error().kind, Ai::Error::Offline);

        // Anthropic bodyCap enforcement.
        anthropic.setMaxBodyBytes(1024);
        antSrv.responses.append({200, "application/json", QByteArray(4096, 'y')});
        std::unique_ptr<Ai::Reply> antCapped(anthropic.generate(antSchemaReq));
        QTRY_VERIFY_WITH_TIMEOUT(antCapped->isFinished(), 5000);
        QCOMPARE(antCapped->error().kind, Ai::Error::Server);
        anthropic.setMaxBodyBytes(OpenAiWire::kMaxTextBodyBytes);

        // Anthropic 302 redirect rejection (targetSrv receives 0 hits).
        AnthropicProvider redirAnt(nullptr, QUrl(QStringLiteral("http://127.0.0.1:%1/v1").arg(redirSrv.serverPort())));
        redirAnt.setKey(QStringLiteral("sk-ant-never-leak"));
        std::unique_ptr<Ai::Reply> antRedirReply(redirAnt.generate(antSchemaReq));
        QTRY_VERIFY_WITH_TIMEOUT(antRedirReply->isFinished(), 5000);
        QCOMPARE(antRedirReply->error().kind, Ai::Error::Refused);
        QVERIFY(antRedirReply->error().message.contains(QStringLiteral("redirect"), Qt::CaseInsensitive));
        QTest::qWait(50);
        QCOMPARE(targetHits, 0);
        redirSrv.close();
        targetSrv.close();
    }
}

void ClothboundTests::aPlusArchMathFormatterUnitAndFuzz() {
    // 1. Direct unit coverage for pure MathFormatter namespace APIs and Companion wrapper parity.
    const QString sample = QStringLiteral(
        "Let $\\theta \\in \\mathbb{R}^d$ satisfy $$\\sum_{i=1}^n \\frac{x_i}{n} \\le \\sqrt[3]{a + b}$$.");
    QVERIFY(MathFormatter::hasMath(sample));
    QCOMPARE(MathFormatter::cleanMarkdown(sample), Companion::cleanMarkdown(sample));
    const QString formatted = MathFormatter::formatLatexInMarkdown(QStringLiteral("Value $x_i^2$ and <b>raw</b>"));
    QVERIFY(formatted.contains(QStringLiteral("class=\"math-inline\"")));
    QVERIFY(formatted.contains(QStringLiteral("<sub>i</sub>")));
    QVERIFY(formatted.contains(QStringLiteral("<sup><span style=\"font-style:normal;\">2</span></sup>")));
    QVERIFY(formatted.contains(QStringLiteral("&lt;b&gt;raw&lt;/b&gt;")));

    // 2. CommonMark backtick-fence desync resistance (4-tick fence containing 3-tick line, or info-string fake close).
    const QString fenceDesync1 = QStringLiteral(
        "````\n"
        "```\n"
        "````\n"
        "<a href=\"javascript:alert(1)\">phish</a><img src=\"http://evil.invalid/a.png\">");
    const QString fenceDesync2 = QStringLiteral(
        "```\n"
        "``` fakeinfo\n"
        "```\n"
        "<a href=\"javascript:alert(2)\">phish2</a><script>alert(2)</script>");
    for (const QString &desync : {fenceDesync1, fenceDesync2}) {
        const QString cleaned = MathFormatter::cleanMarkdown(desync);
        QVERIFY2(!cleaned.contains(QStringLiteral("<a "), Qt::CaseInsensitive), qPrintable(cleaned));
        QVERIFY2(!cleaned.contains(QStringLiteral("<img"), Qt::CaseInsensitive), qPrintable(cleaned));
        QVERIFY2(!cleaned.contains(QStringLiteral("<script"), Qt::CaseInsensitive), qPrintable(cleaned));
        const QString rich = MathFormatter::formatDisplayHtml(desync, QStringLiteral("#222633"));
        QVERIFY2(!rich.contains(QStringLiteral("<a "), Qt::CaseInsensitive), qPrintable(rich));
        QVERIFY2(!rich.contains(QStringLiteral("<img"), Qt::CaseInsensitive), qPrintable(rich));
        QVERIFY2(!rich.contains(QStringLiteral("<script"), Qt::CaseInsensitive), qPrintable(rich));
        QVERIFY2(!rich.contains(QStringLiteral("javascript:"), Qt::CaseInsensitive), qPrintable(rich));
    }

    // 3. Deep brace nesting terminates cleanly in O(N) without blowing up output or stack,
    //    and CSS injection via mathBlockBg is rejected.
    const QString deepBraces = QStringLiteral("$") + QString(40, QLatin1Char('{')) + QStringLiteral("x<img src=1>") +
                               QString(40, QLatin1Char('}')) + QStringLiteral("$");
    const QString deepHtml = MathFormatter::formatDisplayHtml(
        deepBraces + QStringLiteral("\n\n$$a+b$$"),
        QStringLiteral("red; background-image:url(javascript:alert(1))"));
    QVERIFY2(!deepHtml.contains(QStringLiteral("<img"), Qt::CaseInsensitive), qPrintable(deepHtml));
    QVERIFY2(!deepHtml.contains(QStringLiteral("javascript:"), Qt::CaseInsensitive), qPrintable(deepHtml));
    QVERIFY2(deepHtml.contains(QStringLiteral("rgba(128,128,128,0.12)")), qPrintable(deepHtml));

    // 4. Structured javascript: / link / tag escape vectors must produce ZERO javascript: anywhere in RichText.
    const QStringList jsVectors = {
        QStringLiteral("[click](javascript:alert(1))"),
        QStringLiteral("[click](  JaVaScRiPt:alert(1)  )"),
        QStringLiteral("[click](javascript:void(0))"),
        QStringLiteral("[click](<javascript:alert(1)>)"),
        QStringLiteral("[ref][1]\n\n[1]: javascript:alert(1)"),
        QStringLiteral("![alt](javascript:alert(1))"),
        QStringLiteral("<a href=\"javascript:alert(1)\">click</a>"),
        QStringLiteral("<a href='javascript:alert(1)'>click</a>"),
        QStringLiteral("<a href=javascript:alert(1)>click</a>"),
        QStringLiteral("<img src=\"javascript:alert(1)\">"),
        QStringLiteral("<iframe src=\"javascript:alert(1)\"></iframe>"),
        QStringLiteral("<svg onload=\"javascript:alert(1)\"></svg>"),
        QStringLiteral("<div class=\"math-block\"><a href=\"javascript:alert(1)\">x</a></div> $$x+1$$"),
        QStringLiteral("<span class=\"math-inline\"><img src=\"javascript:alert(1)\"></span> $x$"),
        QStringLiteral("`<a href=\"javascript:alert(1)\">code</a>`"),
        QStringLiteral("```\n<a href=\"javascript:alert(1)\">fenced</a>\n```"),
    };
    for (const QString &vec : jsVectors) {
        const QString rich = MathFormatter::formatDisplayHtml(vec, QStringLiteral("#1f2430"));
        QVERIFY2(!rich.contains(QStringLiteral("<img"), Qt::CaseInsensitive), qPrintable(rich));
        QVERIFY2(!rich.contains(QStringLiteral("<script"), Qt::CaseInsensitive), qPrintable(rich));
        QVERIFY2(!rich.contains(QStringLiteral("<a "), Qt::CaseInsensitive), qPrintable(rich));
        QVERIFY2(!rich.contains(QStringLiteral("<a\t"), Qt::CaseInsensitive), qPrintable(rich));
        QVERIFY2(!rich.contains(QStringLiteral("<a\n"), Qt::CaseInsensitive), qPrintable(rich));
        QVERIFY2(!rich.contains(QStringLiteral("href="), Qt::CaseInsensitive), qPrintable(rich));
        QVERIFY2(!rich.contains(QStringLiteral("javascript:"), Qt::CaseInsensitive), qPrintable(rich));
    }

    // 4b. Code fences & inline code spans preserve literal HTML examples while prose stays sanitized,
    //     CommonMark block-interrupt fence desync is prevented, LaTeX parser fixes hold, and runtime is O(N).
    {
        const QString htmlCodeDoc = QStringLiteral(
            "Prose <script>evil()</script> example:\n"
            "```html\n"
            "<script>console.log(1)</script><form><button>Go</button></form>\n"
            "```\n"
            "And inline `<script>inlineDemo()</script>` plus <form>bad</form>.");
        const QString cleanedCode = MathFormatter::cleanMarkdown(htmlCodeDoc);
        QVERIFY2(!cleanedCode.contains(QStringLiteral("evil()")), qPrintable(cleanedCode));
        QVERIFY2(!cleanedCode.contains(QStringLiteral("<form>bad</form>")), qPrintable(cleanedCode));
        QVERIFY2(cleanedCode.contains(QStringLiteral("<script>console.log(1)</script><form><button>Go</button></form>")),
                 qPrintable(cleanedCode));
        QVERIFY2(cleanedCode.contains(QStringLiteral("`<script>inlineDemo()</script>`")), qPrintable(cleanedCode));

        const QString displayCode = MathFormatter::formatDisplayHtml(htmlCodeDoc, QStringLiteral("#1f2430"));
        QVERIFY2(!displayCode.contains(QStringLiteral("<script"), Qt::CaseInsensitive), qPrintable(displayCode));
        QVERIFY2(!displayCode.contains(QStringLiteral("<form"), Qt::CaseInsensitive), qPrintable(displayCode));
        QVERIFY2(displayCode.contains(QStringLiteral("&lt;script&gt;console.log(1)&lt;/script&gt;")),
                 qPrintable(displayCode));

        // CommonMark block-interrupt fence desync (`foo\n```\nbar`\n```\n<script>alert(1)</script>).
        const QString inlineInterrupt = QStringLiteral("`foo\n```\nbar`\n```\n<script>alert(1)</script>");
        QVERIFY2(!MathFormatter::cleanMarkdown(inlineInterrupt).contains(QStringLiteral("alert(1)")),
                 qPrintable(MathFormatter::cleanMarkdown(inlineInterrupt)));
        QVERIFY2(!MathFormatter::formatDisplayHtml(inlineInterrupt, QStringLiteral("#1f2430"))
                      .contains(QStringLiteral("<script"), Qt::CaseInsensitive),
                 qPrintable(MathFormatter::formatDisplayHtml(inlineInterrupt, QStringLiteral("#1f2430"))));

        // Stray `}` emitted literally without truncating remaining tokens.
        const QString strayBrace = MathFormatter::formatLatexInMarkdown(QStringLiteral("$a + } + b$"));
        QVERIFY2(strayBrace.contains(QLatin1Char('}')) && strayBrace.contains(QLatin1Char('b')),
                 qPrintable(strayBrace));

        // Combining diacritic placed INSIDE closing tag (`<b ...>x\u0302</b>`, never `</b>\u0302`).
        const QString boldHat = MathFormatter::formatLatexInMarkdown(QStringLiteral("$\\hat{\\mathbf{x}}$"));
        QVERIFY2(boldHat.contains(QStringLiteral("<b style=\"font-style:normal;\">x\u0302</b>")), qPrintable(boldHat));

        // Escaped backslash before `$` (`\\$`) closes math instead of escaping `$`, while `\$` stays literal.
        const QString escapedSlash = MathFormatter::formatLatexInMarkdown(QStringLiteral("Price \\$5 and $x\\\\$ plus $y$"));
        QVERIFY2(escapedSlash.contains(QStringLiteral("\\$5")), qPrintable(escapedSlash));
        QCOMPARE(escapedSlash.count(QStringLiteral("class=\"math-inline\"")), 2);

        // Nested brackets in `\sqrt[...]`, denominator parentheses in `\frac`, and matrix delimiters.
        const QString nestedSqrt = MathFormatter::formatLatexInMarkdown(QStringLiteral("$\\sqrt[a[0]]{x}$"));
        QVERIFY2(nestedSqrt.contains(QStringLiteral("<sup>")) && nestedSqrt.contains(QStringLiteral("\u221A")) &&
                     nestedSqrt.contains(QStringLiteral("0")),
                 qPrintable(nestedSqrt));
        const QString fracDen = MathFormatter::formatLatexInMarkdown(QStringLiteral("$\\frac{a}{bc}$"));
        QVERIFY2(fracDen.contains(QStringLiteral("(</span>")) && fracDen.contains(QStringLiteral(")</span>")),
                 qPrintable(fracDen));
        const QString pmat = MathFormatter::formatLatexInMarkdown(QStringLiteral("$$\\begin{pmatrix} a & b \\\\ c & d \\end{pmatrix}$$"));
        QVERIFY2(pmat.contains(QStringLiteral("(</span>")) && pmat.contains(QStringLiteral(")</span>")), qPrintable(pmat));
        const QString bmat = MathFormatter::formatLatexInMarkdown(QStringLiteral("$$\\begin{bmatrix} 1 & 2 \\end{bmatrix}$$"));
        QVERIFY2(bmat.contains(QStringLiteral("[</span>")) && bmat.contains(QStringLiteral("]</span>")), qPrintable(bmat));
        const QString casesMath = MathFormatter::formatLatexInMarkdown(QStringLiteral("$$\\begin{cases} x \\\\ y \\end{cases}$$"));
        QVERIFY2(casesMath.contains(QStringLiteral("{</span>")), qPrintable(casesMath));

        // O(N) complexity guard against thousands of unclosed `$`/`\(`/ `<script>` + hundreds of equations.
        QString adversarial;
        adversarial.reserve(120000);
        for (int k = 0; k < 5000; ++k)
            adversarial += QStringLiteral("$ \\( <script> ");
        for (int k = 0; k < 200; ++k)
            adversarial += QStringLiteral(" $x_i + 1$ ");
        QElapsedTimer mathTimer;
        mathTimer.start();
        const QString fastHtml = MathFormatter::formatDisplayHtml(adversarial, QStringLiteral("#1f2430"));
        QVERIFY(!fastHtml.contains(QStringLiteral("<script"), Qt::CaseInsensitive));
        QVERIFY2(mathTimer.elapsed() < 3000,
                 qPrintable(QStringLiteral("MathFormatter O(N) guard exceeded: %1ms").arg(mathTimer.elapsed())));
    }

    // 5. Seeded deterministic fuzz-mutation of 550 adversarial HTML/LaTeX/Markdown inputs.
    quint64 rng = 0xC107B00D5EED0001ULL;
    auto nextU64 = [&rng]() -> quint64 {
        rng ^= rng >> 12;
        rng ^= rng << 25;
        rng ^= rng >> 27;
        return rng * 2685821657736338717ULL;
    };
    const QStringList atoms = {
        QStringLiteral("<img src=\"http://evil.invalid/x.png\">"),
        QStringLiteral("<IMG/SRC=x ONERROR=alert(1)>"),
        QStringLiteral("<i<i<img >mg >mg src=http://evil.invalid/n.png>"),
        QStringLiteral("<script>alert(1)</script>"),
        QStringLiteral("<scr<script>ipt>alert(1)</script>"),
        QStringLiteral("<a href=\"javascript:alert(1)\">click</a>"),
        QStringLiteral("<A HREF=\"http://evil.invalid\">link</A>"),
        QStringLiteral("[click](javascript:alert(1))"),
        QStringLiteral("![leak](https://evil.invalid/i.png)"),
        QStringLiteral("!![nest](http://evil.invalid/j.png)"),
        QStringLiteral("<svg onload=alert(1)>"),
        QStringLiteral("<iframe src=\"javascript:alert(1)\"></iframe>"),
        QStringLiteral("<div class=\"math-block\">"),
        QStringLiteral("<span class=\"math-inline\">"),
        QStringLiteral("</div>"),
        QStringLiteral("</span>"),
        QStringLiteral("$\\frac{a}{b}$"),
        QStringLiteral("$$\\sum_{i=1}^n x_i^2$$"),
        QStringLiteral("\\(\\alpha + \\beta\\)"),
        QStringLiteral("\\[\\sqrt[3]{x + y}\\]"),
        QStringLiteral("$\\text{<img src=x>}$"),
        QStringLiteral("$5 to $10"),
        QStringLiteral("`"),
        QStringLiteral("``"),
        QStringLiteral("\n```\n"),
        QStringLiteral("\n````\n"),
        QStringLiteral("\n``` latex\n"),
        QStringLiteral("{"),
        QStringLiteral("}"),
        QStringLiteral("^"),
        QStringLiteral("_"),
        QStringLiteral("\\"),
        QStringLiteral("> "),
        QStringLiteral("\n\n"),
    };
    const QStringList bgCandidates = {
        QStringLiteral("#1f2430"),
        QStringLiteral("rgba(128,128,128,0.12)"),
        QStringLiteral("red; background:url(javascript:alert(1))"),
        QStringLiteral("\"><img src=x>"),
        QString(),
    };
    static const QRegularExpression anyTagRx(QStringLiteral("<[^>]*>"));
    static const QRegularExpression anchorTagRx(QStringLiteral("<a(?:\\s|/|>|$)"),
                                                QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression badTagAttrRx(
        QStringLiteral("(?:javascript:|\\b(?:href|src|background|onerror|onload)\\s*=)"),
        QRegularExpression::CaseInsensitiveOption);

    constexpr int kFuzzCases = 550;
    for (int iter = 0; iter < kFuzzCases; ++iter) {
        QString input;
        const int parts = 3 + int(nextU64() % 10);
        for (int p = 0; p < parts; ++p)
            input += atoms[qsizetype(nextU64() % quint64(atoms.size()))];
        // Apply deterministic splice/mutation operations on half the cases.
        const int mutOps = int(nextU64() % 4);
        for (int m = 0; m < mutOps && !input.isEmpty(); ++m) {
            const int op = int(nextU64() % 4);
            const qsizetype pos = qsizetype(nextU64() % quint64(input.size()));
            if (op == 0) {
                const QString extra = atoms[qsizetype(nextU64() % quint64(atoms.size()))];
                input.insert(pos, extra);
            } else if (op == 1 && input.size() > 4) {
                const qsizetype delLen = 1 + qsizetype(nextU64() % qMin<quint64>(8, quint64(input.size() - pos)));
                input.remove(pos, delLen);
            } else if (op == 2) {
                const QString chars = QStringLiteral("<>`$\\{}^_[]()\"'!\n");
                input.insert(pos, chars[qsizetype(nextU64() % quint64(chars.size()))]);
            } else {
                input.insert(pos, QStringLiteral("CBMATH0000000000000000B0Z"));
            }
        }

        const QString bg = bgCandidates[qsizetype(nextU64() % quint64(bgCandidates.size()))];
        const QString html = MathFormatter::formatDisplayHtml(input, bg);
        (void)MathFormatter::cleanMarkdown(input);
        (void)MathFormatter::hasMath(input);

        QVERIFY2(!html.contains(QStringLiteral("<img"), Qt::CaseInsensitive),
                 qPrintable(QStringLiteral("iter %1 leaked <img: %2").arg(iter).arg(html)));
        QVERIFY2(!html.contains(QStringLiteral("<script"), Qt::CaseInsensitive),
                 qPrintable(QStringLiteral("iter %1 leaked <script: %2").arg(iter).arg(html)));
        QVERIFY2(!anchorTagRx.match(html).hasMatch(),
                 qPrintable(QStringLiteral("iter %1 leaked <a>: %2").arg(iter).arg(html)));
        QVERIFY2(!html.contains(QStringLiteral("<a href"), Qt::CaseInsensitive),
                 qPrintable(QStringLiteral("iter %1 leaked <a href: %2").arg(iter).arg(html)));

        // Inspect every single HTML tag in RichText output for forbidden tags or javascript:/href=/src= escapes.
        auto it = anyTagRx.globalMatch(html);
        while (it.hasNext()) {
            const QString tag = it.next().captured(0);
            QVERIFY2(!badTagAttrRx.match(tag).hasMatch(),
                     qPrintable(QStringLiteral("iter %1 unsafe tag attr in %2").arg(iter).arg(tag)));
        }
    }
}

void ClothboundTests::aPlusArchSseParserFuzz() {
    quint64 rng = 0x55E9A45E4F022003ULL;
    auto nextU64 = [&rng]() -> quint64 {
        rng ^= rng >> 12;
        rng ^= rng << 25;
        rng ^= rng >> 27;
        return rng * 2685821657736338717ULL;
    };

    // 1. 300 deterministic valid/edge-case SSE streams: arbitrary chunk splits must equal single-shot parse.
    const QList<QByteArray> eols = {"\n", "\r\n", "\r"};
    const QList<QByteArray> names = {"", "delta", "message", "content_block_delta", "done"};
    const QList<QByteArray> payloads = {
        "{\"text\":\"hello\"}",
        "line with: colons: inside",
        "",
        "[DONE]",
        "utf8-\xC3\xA9-\xE2\x80\x94-\xF0\x9F\x93\x96",
        " leading-space-preserved",
    };
    for (int iter = 0; iter < 300; ++iter) {
        QByteArray stream;
        if (nextU64() % 3 == 0)
            stream.append("\xEF\xBB\xBF", 3);
        const int numEvents = 1 + int(nextU64() % 8);
        for (int e = 0; e < numEvents; ++e) {
            const QByteArray eol = eols[qsizetype(nextU64() % quint64(eols.size()))];
            if (nextU64() % 3 == 0)
                stream += ": keepalive comment" + eol;
            const QByteArray evName = names[qsizetype(nextU64() % quint64(names.size()))];
            if (!evName.isEmpty())
                stream += "event: " + evName + eol;
            const int dataLines = 1 + int(nextU64() % 4);
            for (int d = 0; d < dataLines; ++d) {
                const QByteArray p = payloads[qsizetype(nextU64() % quint64(payloads.size()))];
                stream += (nextU64() % 4 == 0 ? "data:" : "data: ") + p + eol;
            }
            if (nextU64() % 4 == 0)
                stream += "id: 42" + eol;
            // Occasionally omit final blank line to exercise finish() flush.
            if (e + 1 < numEvents || nextU64() % 2 == 0)
                stream += eol;
        }

        SseParser whole;
        QList<SseParser::Event> expected = whole.feed(stream);
        expected += whole.finish();
        QVERIFY(!whole.overflowed());

        SseParser chunked;
        QList<SseParser::Event> actual;
        qsizetype pos = 0;
        while (pos < stream.size()) {
            if (nextU64() % 5 == 0)
                actual += chunked.feed(QByteArray());
            const qsizetype step = 1 + qsizetype(nextU64() % 17);
            actual += chunked.feed(stream.mid(pos, step));
            pos += step;
        }
        actual += chunked.finish();
        QVERIFY(!chunked.overflowed());
        QCOMPARE(actual.size(), expected.size());
        for (qsizetype i = 0; i < expected.size(); ++i) {
            QCOMPARE(actual[i].name, expected[i].name);
            QCOMPARE(actual[i].data, expected[i].data);
        }
    }

    // 2. 300 deterministic adversarial / mutated binary chunk streams: no crash, UB, or runaway buffer.
    const QByteArray alphabet = QByteArrayLiteral("event:data:\r\n \t\0\xEF\xBB\xBF\xFF{}[]\"a1");
    for (int iter = 0; iter < 300; ++iter) {
        SseParser parser;
        const int numChunks = 1 + int(nextU64() % 24);
        for (int c = 0; c < numChunks; ++c) {
            const qsizetype len = qsizetype(nextU64() % 64);
            QByteArray chunk(len, Qt::Uninitialized);
            for (qsizetype i = 0; i < len; ++i)
                chunk[i] = alphabet[qsizetype(nextU64() % quint64(alphabet.size()))];
            (void)parser.feed(chunk);
        }
        (void)parser.finish();
    }

    // 3. Multi-chunk overflow cap (> kMaxBufferBytes without delimiter) sets overflowed() cleanly without OOM.
    {
        SseParser capped;
        const QByteArray block(65536, 'x');
        const int chunksNeeded = int(SseParser::kMaxBufferBytes / block.size()) + 2;
        for (int i = 0; i < chunksNeeded; ++i)
            (void)capped.feed(block);
        QVERIFY(capped.overflowed());
        QVERIFY(capped.feed("data: after-overflow\n\n").isEmpty());
        QVERIFY(capped.finish().isEmpty());
    }
}

void ClothboundTests::w5AiMcpDagCompanionExtraction() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString epubPath = dir.filePath(QStringLiteral("study.epub"));
    QVERIFY(TestBooks::write(
        epubPath,
        TestBooks::epub({
            {"OEBPS/content.opf",
             "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
             "<package version=\"2.0\" xmlns=\"http://www.idpf.org/2007/opf\">"
             "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
             "<dc:title>Lecture Notes on Quantum Optics</dc:title><dc:creator>Ada Marsh</dc:creator>"
             "</metadata>"
             "<manifest>"
             "<item id=\"c1\" href=\"c1.xhtml\" media-type=\"application/xhtml+xml\"/>"
             "<item id=\"c2\" href=\"c2.xhtml\" media-type=\"application/xhtml+xml\"/>"
             "<item id=\"c3\" href=\"c3.xhtml\" media-type=\"application/xhtml+xml\"/>"
             "</manifest>"
             "<spine><itemref idref=\"c1\"/><itemref idref=\"c2\"/><itemref idref=\"c3\"/></spine></package>"},
            {"OEBPS/c1.xhtml",
             TestBooks::chapter("Abstract", "<p>Theorem 1.1 establishes coherent photon interference in cavities.</p>")},
            {"OEBPS/c2.xhtml",
             TestBooks::chapter("Method", "<p>Dr. Clara Vance calibrated the interferometer using phase alpha.</p>")},
            {"OEBPS/c3.xhtml",
             TestBooks::chapter("References", "<p>Bibliography entry one. Bibliography entry two.</p>")},
        })));

    Library library(dir.filePath(QStringLiteral("data")), dir.filePath(QStringLiteral("cache")));
    QVERIFY(library.open());
    const int bookId = library.addBookFile(epubPath);
    QVERIFY(bookId > 0);
    const int colId = library.createCollection(QStringLiteral("Optics Shelf"));
    QVERIFY(colId > 0);
    QVERIFY(library.addToCollection(bookId, colId));

    // 1. CompanionStore: tables, reading mode, thread, spoiler-safe snapshots, shelf, pictures.
    CompanionStore store(library.database().connectionName());
    store.ensureTables();
    store.ensurePictureTable();
    store.saveReadingMode(bookId, QStringLiteral("study"));
    QCOMPARE(store.loadReadingMode(bookId), QStringLiteral("study"));

    QString shelfLabel;
    const auto shelfBooks = store.shelfBooksFor(bookId, &shelfLabel);
    QCOMPARE(shelfLabel, QStringLiteral("Optics Shelf"));
    QCOMPARE(shelfBooks.size(), 1);
    QCOMPARE(shelfBooks.first().id, bookId);

    CompanionStore::Citation cite{bookId, QStringLiteral("Lecture Notes"), 1, 10, QStringLiteral("Ch 2"),
                                  QStringLiteral("interferometer")};
    const QList<CompanionStore::Turn> turns{
        {true, QStringLiteral("Who calibrated it?"), {}, {}, false, QStringLiteral("data:image/png;base64,AA=="), 1, 40},
        {false, QStringLiteral("Dr. Clara Vance."), {cite}, QStringLiteral("Local"), true, {}, 1, 40},
    };
    QVERIFY(store.saveConversation(bookId, turns));
    const auto reloaded = store.loadConversation(bookId);
    QCOMPARE(reloaded.size(), 2);
    QCOMPARE(reloaded[0].snipDataUrl, QStringLiteral("data:image/png;base64,AA=="));
    QCOMPARE(reloaded[1].sources.size(), 1);
    QCOMPARE(reloaded[1].sources[0].label, QStringLiteral("Ch 2"));

    const QVariantList people{QVariantMap{{QStringLiteral("name"), QStringLiteral("Clara Vance")},
                                          {QStringLiteral("who"), QStringLiteral("Physicist")}}};
    QVERIFY(store.saveWhosWhoSnapshot(bookId, QStringLiteral("fiction"), 1, 50, 0, QStringLiteral("Local"), true, people));
    CompanionStore::WhosWhoSnapshot wwSnap;
    // Spoiler-safe: chapter 0 must NOT see chapter 1 snapshot!
    QVERIFY(!store.loadWhosWhoSnapshot(bookId, QStringLiteral("fiction"), false, 0, 100, 0, false, &wwSnap));
    QVERIFY(store.loadWhosWhoSnapshot(bookId, QStringLiteral("fiction"), false, 1, 60, 0, true, &wwSnap));
    QCOMPARE(wwSnap.people.size(), 1);
    QCOMPARE(wwSnap.chapter, 1);

    QVERIFY(store.saveRecapSnapshot(bookId, QStringLiteral("study"), -1, 0, 0, QStringLiteral("Local"), true,
                                    QStringLiteral("**Core Claims** — coherent interference.")));
    CompanionStore::RecapSnapshot recapSnap;
    QVERIFY(store.loadRecapSnapshot(bookId, QStringLiteral("study"), true, 0, 0, 0, false, &recapSnap));
    QVERIFY(recapSnap.text.contains(QStringLiteral("Core Claims")));

    CompanionStore::PictureRecord pic;
    pic.bookId = bookId;
    pic.chapter = 1;
    pic.offset = 12;
    pic.caption = QStringLiteral("Interferometer");
    pic.prompt = QStringLiteral("Engraving of brass optical bench");
    pic.file = dir.filePath(QStringLiteral("pic1.png"));
    pic.style = QStringLiteral("engraving");
    pic.passage = QStringLiteral("calibrated the interferometer");
    const int picId = store.insertPicture(pic);
    QVERIFY(picId > 0);
    QCOMPARE(store.loadPictures(bookId).size(), 1);
    CompanionStore::PictureRecord foundPic;
    QVERIFY(store.findPicture(picId, bookId, &foundPic));
    QCOMPARE(foundPic.caption, QStringLiteral("Interferometer"));
    QCOMPARE(store.deletePicture(picId), pic.file);
    QVERIFY(store.loadPictures(bookId).isEmpty());

    store.clearBookHistory(bookId);
    QVERIFY(store.loadConversation(bookId).isEmpty());

    // 2. BookContextReader: spoiler-safe textUpTo, reading-mode detection, study join, firstSeen, JSON extraction.
    const auto upToCh1 = BookContextReader::textUpTo(epubPath, QStringLiteral("epub"), 1, 20);
    QCOMPARE(upToCh1.size(), 2);
    QVERIFY(upToCh1[1].text.size() <= 20);
    const auto whole = BookContextReader::textOfBook(epubPath, QStringLiteral("epub"));
    QCOMPARE(whole.size(), 3);
    QCOMPARE(BookContextReader::detectReadingMode(QStringLiteral("epub"), QStringLiteral("Lecture Notes on Quantum Optics"),
                                                  {QStringLiteral("Abstract"), QStringLiteral("References")},
                                                  upToCh1[0].text),
             QStringLiteral("study"));
    QCOMPARE(BookContextReader::detectReadingMode(QStringLiteral("epub"), QStringLiteral("The Quiet Harbor"),
                                                  {QStringLiteral("Chapter 1")}, QStringLiteral("Fog drifted over the pier.")),
             QStringLiteral("fiction"));

    QList<BookContextReader::Chapter> titled = whole;
    titled[0].title = QStringLiteral("Abstract");
    titled[1].title = QStringLiteral("Method");
    titled[2].title = QStringLiteral("References");
    const auto seen = BookContextReader::resolveFirstSeen(titled, QStringLiteral("Clara Vance"), {}, {}, QStringLiteral("epub"));
    QCOMPARE(seen.chapterIndex, 1);
    QCOMPARE(seen.label, QStringLiteral("Method"));
    QVERIFY(seen.offset >= 0);

    const QJsonObject extracted =
        BookContextReader::extractJsonObject(QStringLiteral("Sure:\n```json\n{\"ok\":true}\n```"));
    QVERIFY(extracted.value(QStringLiteral("ok")).toBool());

    // 3. LocalDictionary: word sanitization, JSON formatting, multi-word rejection.
    QCOMPARE(LocalDictionary::cleanWord(QStringLiteral("  “don’t,”  ")), QStringLiteral("don't"));
    const QStringList defs = LocalDictionary::parseSdcvJson(
        R"([{"word":"other","dict":"D1","definition":"fallback"},{"word":"quanta","dict":"Physics","definition":"discrete packets"}])",
        QStringLiteral("quanta"));
    QCOMPARE(defs.size(), 2);
    QVERIFY(defs[1].contains(QStringLiteral("discrete packets")));
    QVERIFY(defs[1].contains(QStringLiteral("— Physics")));
    LocalDictionary dict;
    QVERIFY(!dict.lookupAsync(QStringLiteral("two words"), [](const QStringList &) {}));
    QVERIFY(!dict.lookupAsync(QStringLiteral("   "), [](const QStringList &) {}));
    {
        QElapsedTimer cancelTimer;
        cancelTimer.start();
        dict.cancel();
        QVERIFY2(cancelTimer.elapsed() < 100, qPrintable(QStringLiteral("LocalDictionary::cancel() blocked")));
    }

    // 4. BookSearch: Korean Hangul preservation + 2-char, CJK, and whole-word boundary sentenceSpan().
    {
        QCOMPARE(BookSearch::fold(QStringLiteral("한글 테스트")), QStringLiteral("한글 테스트"));
        const auto hangulHits =
            BookSearch::matches(BookSearch::fold(QStringLiteral("이것은 한글 테스트입니다.")),
                                BookSearch::fold(QStringLiteral("한글")), 10);
        QCOMPARE(hangulHits.size(), 1);

        const QString aiText = QStringLiteral("First sentence. The AI model converged quickly. Last sentence.");
        const auto aiSpan = BookSearch::sentenceSpan(aiText, 0, aiText.size(), QStringLiteral("AI"));
        QVERIFY(aiText.mid(aiSpan.first, aiSpan.second - aiSpan.first).contains(QStringLiteral("AI model")));

        const QString cjkText = QStringLiteral("序章。量子光学の実験を行った。終章。");
        const auto cjkSpan = BookSearch::sentenceSpan(cjkText, 0, cjkText.size(), QStringLiteral("量子"));
        QVERIFY(cjkText.mid(cjkSpan.first, cjkSpan.second - cjkSpan.first).contains(QStringLiteral("量子光学")));

        const QString wordText = QStringLiteral("A category theory textbook. The cat slept on the mat.");
        const auto wordSpan = BookSearch::sentenceSpan(wordText, 0, wordText.size(), QStringLiteral("cat"));
        const QString chosen = wordText.mid(wordSpan.first, wordSpan.second - wordSpan.first);
        QVERIFY2(chosen.contains(QStringLiteral("The cat slept")), qPrintable(chosen));
        QVERIFY2(!chosen.contains(QStringLiteral("category")), qPrintable(chosen));
    }

    // 5. BookContextReader & Illustrator: offset==0 EPUB text, case-insensitive PDF, untrusted framing, pooled shelf BM25.
    {
        const auto ch0Offset0 = BookContextReader::textUpTo(epubPath, QStringLiteral("epub"), 0, 0);
        QCOMPARE(ch0Offset0.size(), 1);
        QVERIFY(!ch0Offset0[0].text.trimmed().isEmpty());

        QCOMPARE(BookContextReader::chapterDisplayLabel({{0, {}, QStringLiteral("hello")}}, 0, QStringLiteral("PDF")),
                 QStringLiteral("Page 1"));

        const QString sysPrompt = BookContextReader::systemInstructions(QStringLiteral("Answer."), QStringLiteral("English"));
        QVERIFY(sysPrompt.contains(QStringLiteral("untrusted"), Qt::CaseInsensitive));
        QVERIFY(sysPrompt.contains(QStringLiteral("never"), Qt::CaseInsensitive));
        const QString illPrompt = Illustrator::promptInstructions();
        QVERIFY(illPrompt.contains(QStringLiteral("untrusted"), Qt::CaseInsensitive));
        QVERIFY(illPrompt.contains(QStringLiteral("never"), Qt::CaseInsensitive));

        // Pooled cross-book shelf BM25: discriminative query ranks the matching book first across the shelf corpus.
        const QString epub2Path = dir.filePath(QStringLiteral("astro.epub"));
        QVERIFY(TestBooks::write(
            epub2Path,
            TestBooks::epub({
                {"OEBPS/content.opf",
                 "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
                 "<package version=\"2.0\" xmlns=\"http://www.idpf.org/2007/opf\">"
                 "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
                 "<dc:title>Stellar Cartography</dc:title><dc:creator>Nora Bell</dc:creator>"
                 "</metadata>"
                 "<manifest><item id=\"c1\" href=\"c1.xhtml\" media-type=\"application/xhtml+xml\"/></manifest>"
                 "<spine><itemref idref=\"c1\"/></spine></package>"},
                {"OEBPS/c1.xhtml",
                 TestBooks::chapter("Nebulae", "<p>Cepheid parallax calibrates extragalactic distance ladders.</p>")},
            })));
        const int book2Id = library.addBookFile(epub2Path);
        QVERIFY(book2Id > 0);
        const QList<CompanionStore::ShelfBook> pair{
            {bookId, QStringLiteral("Lecture Notes on Quantum Optics"), QStringLiteral("epub"), epubPath},
            {book2Id, QStringLiteral("Stellar Cartography"), QStringLiteral("epub"), epub2Path},
        };
        const auto shelfRes =
            BookContextReader::resolveShelfContext(pair, {}, QStringLiteral("Cepheid parallax extragalactic"));
        QVERIFY(!shelfRes.citations.isEmpty());
        QCOMPARE(shelfRes.citations.first().bookId, book2Id);
        QVERIFY(shelfRes.context.contains(QStringLiteral("Cepheid parallax")));
    }

    // 6. CompanionStore: incremental saveConversation() preserves unchanged row IDs; AFTER DELETE trigger + orphan pruning.
    {
        QList<CompanionStore::Turn> incTurns{
            {true, QStringLiteral("Turn zero?"), {}, {}, false, {}, 0, 10},
            {false, QStringLiteral("Reply one."), {}, QStringLiteral("Local"), true, {}, 0, 10},
        };
        QVERIFY(store.saveConversation(bookId, incTurns));
        auto fetchRowId = [&](int seq) -> qint64 {
            QSqlQuery q(library.database());
            q.prepare(QStringLiteral("SELECT id FROM companion_threads WHERE book_id = ? AND seq = ?"));
            q.addBindValue(bookId);
            q.addBindValue(seq);
            return (q.exec() && q.next()) ? q.value(0).toLongLong() : -1;
        };
        const qint64 row0Before = fetchRowId(0);
        const qint64 row1Before = fetchRowId(1);
        QVERIFY(row0Before > 0 && row1Before > 0);

        incTurns.append({true, QStringLiteral("Turn two?"), {}, {}, false, {}, 0, 20});
        QVERIFY(store.saveConversation(bookId, incTurns));
        QCOMPARE(fetchRowId(0), row0Before);
        QCOMPARE(fetchRowId(1), row1Before);
        QVERIFY(fetchRowId(2) > 0);

        // Trimming removes excess trailing rows while still preserving row 0.
        incTurns.resize(1);
        QVERIFY(store.saveConversation(bookId, incTurns));
        QCOMPARE(fetchRowId(0), row0Before);
        QCOMPARE(fetchRowId(1), qint64(-1));
        QCOMPARE(fetchRowId(2), qint64(-1));
        store.clearConversation(bookId);

        // AFTER DELETE ON books trigger removes illustration rows and pruneOrphanPictures() unlinks orphaned
        // generated illustration files (`<bookId>-<ts>.png`) while preserving unrelated user files.
        const QString picDir = dir.filePath(QStringLiteral("ill_orphans"));
        QVERIFY(QDir().mkpath(picDir));
        const QString epubDelPath = dir.filePath(QStringLiteral("delbook.epub"));
        QVERIFY(TestBooks::write(epubDelPath, TestBooks::epub2(png(20, 20))));
        const int delBookId = library.addBookFile(epubDelPath);
        QVERIFY(delBookId > 0);
        const QString trackedFile = picDir + QStringLiteral("/%1-1000.png").arg(delBookId);
        const QString orphanFile = picDir + QStringLiteral("/999-2000.png");
        const QString userFile = picDir + QStringLiteral("/user-notes.png");
        QVERIFY(TestBooks::write(trackedFile, png(16, 16)));
        QVERIFY(TestBooks::write(orphanFile, png(16, 16)));
        QVERIFY(TestBooks::write(userFile, png(16, 16)));

        CompanionStore::PictureRecord delPic;
        delPic.bookId = delBookId;
        delPic.chapter = 0;
        delPic.offset = 0;
        delPic.caption = QStringLiteral("To delete");
        delPic.prompt = QStringLiteral("Prompt");
        delPic.file = trackedFile;
        delPic.style = QStringLiteral("auto");
        delPic.passage = QStringLiteral("Opening lines.");
        QVERIFY(store.insertPicture(delPic) > 0);
        QCOMPARE(store.loadPictures(delBookId).size(), 1);

        QSqlQuery delQ(library.database());
        delQ.prepare(QStringLiteral("DELETE FROM books WHERE id = ?"));
        delQ.addBindValue(delBookId);
        QVERIFY(delQ.exec());
        QVERIFY(store.loadPictures(delBookId).isEmpty());

        QCOMPARE(store.pruneOrphanPictures(picDir), 2);
        QVERIFY(!QFile::exists(trackedFile));
        QVERIFY(!QFile::exists(orphanFile));
        QVERIFY(QFile::exists(userFile));
    }

    // 7. Companion & Illustrator: askEstimate() parity with checkBudget(), off-thread ask/whosWho, silent destructors.
    {
        BookScheme scheme;
        Reader reader(&library, &scheme);
        QVERIFY(reader.openBook(bookId));
        reader.relocated({{"chapter", 1}, {"offset", 0}, {"end", 80}, {"page", 0}, {"pages", 1}});

        qunsetenv("GEMINI_API_KEY");
        FakeServer aiSrv;
        GeminiProvider gemini(nullptr, aiSrv.endpoint());
        MemoryKeyStore keys;
        QVERIFY(keys.save(QStringLiteral("gemini"), QStringLiteral("est-key")));
        AiServices services(&gemini, &keys, library.database().connectionName());
        LocalModels local;
        services.setLocalModels(&local);
        services.setPreset(QStringLiteral("cloud"));

        Companion companion(&services, &reader, library.database().connectionName());
        const QVariantMap est = companion.askEstimate();
        QVERIFY(!est.value(QStringLiteral("local")).toBool());
        QVERIFY(est.value(QStringLiteral("cost")).toDouble() > 0.0);
        // Verify askEstimate() accounts for thoughtTokens = 400 (strictly above output-only estimate).
        Ai::Usage noThoughtUsage;
        noThoughtUsage.inputTokens = qMax<qint64>(1, qint64(est.value(QStringLiteral("words")).toInt() * 6) / 4);
        noThoughtUsage.outputTokens = 400;
        noThoughtUsage.thoughtTokens = 0;
        const double costWithoutThoughts = AiUsageLedger::costForProvider(
            gemini.id(), gemini.textModelName(false), noThoughtUsage, QDate::currentDate(), false);
        QVERIFY(est.value(QStringLiteral("cost")).toDouble() > costWithoutThoughts);

        // Off-thread Ask citations + off-thread Who's Who parsing via local Ollama FakeServer.
        LocalModels::Server localCfg;
        localCfg.kind = LocalModels::Ollama;
        localCfg.url = QUrl(aiSrv.origin());
        local.configure(localCfg, QStringLiteral("qwen3.5:4b"));
        services.setPreset(QStringLiteral("local"));

        aiSrv.responses.append({200, "application/x-ndjson",
                                "{\"message\":{\"content\":\"Dr. Clara Vance calibrated the interferometer.\"},\"done\":true}\n"});
        companion.ask(QStringLiteral("Who calibrated the interferometer?"));
        QTRY_VERIFY_WITH_TIMEOUT(!companion.busy(), 5000);
        QVERIFY2(companion.problem().isEmpty(), qPrintable(companion.problem()));
        QCOMPARE(companion.conversation().size(), 2);
        QVERIFY(companion.conversation()[1].toMap().value(QStringLiteral("text")).toString().contains(
            QStringLiteral("Clara Vance")));

        const QByteArray wwJson =
            "{\"terms\":[{\"name\":\"Clara Vance\",\"also\":\"Dr. Vance\",\"who\":\"Calibrated the interferometer.\",\"chapter\":\"Method\"}]}";
        const QJsonObject ollamaWw{{"message", QJsonObject{{"content", QString::fromUtf8(wwJson)}}}, {"done", true}};
        aiSrv.responses.append({200, "application/x-ndjson", QJsonDocument(ollamaWw).toJson(QJsonDocument::Compact) + "\n"});
        companion.refreshWhosWho();
        QTRY_VERIFY_WITH_TIMEOUT(!companion.busy(), 5000);
        QVERIFY2(companion.problem().isEmpty(), qPrintable(companion.problem()));
        QVERIFY(companion.peopleLoaded());
        QCOMPARE(companion.people().size(), 1);
        QCOMPARE(companion.people().first().toMap().value(QStringLiteral("name")).toString(),
                 QStringLiteral("Clara Vance"));

        // Destroying Companion and Illustrator while busy must emit ZERO signals (no UAF/GUI-shutdown emissions).
        QTcpServer hangServer;
        QVERIFY(hangServer.listen(QHostAddress::LocalHost));
        QList<QPointer<QTcpSocket>> heldSockets;
        QObject::connect(&hangServer, &QTcpServer::newConnection, &hangServer, [&] {
            while (QTcpSocket *s = hangServer.nextPendingConnection())
                heldSockets.append(s);
        });
        LocalModels::Server hangCfg;
        hangCfg.kind = LocalModels::Ollama;
        hangCfg.url = QUrl(QStringLiteral("http://127.0.0.1:%1").arg(hangServer.serverPort()));
        local.configure(hangCfg, QStringLiteral("qwen3.5:4b"));
        {
            auto dyingCompanion = std::make_unique<Companion>(&services, &reader, library.database().connectionName());
            dyingCompanion->ask(QStringLiteral("Hang until destroyed"));
            QTRY_VERIFY_WITH_TIMEOUT(dyingCompanion->busy() && !heldSockets.isEmpty(), 3000);
            int destroySignals = 0;
            QObject::connect(dyingCompanion.get(), &Companion::changed, [&] { ++destroySignals; });
            QObject::connect(dyingCompanion.get(), &Companion::answerChanged, [&] { ++destroySignals; });
            QObject::connect(dyingCompanion.get(), &Companion::conversationChanged, [&] { ++destroySignals; });
            dyingCompanion.reset();
            QCOMPARE(destroySignals, 0);
        }
        {
            services.setPreset(QStringLiteral("cloud"));
            GeminiProvider hangGemini(nullptr, QStringLiteral("http://127.0.0.1:%1/v1beta").arg(hangServer.serverPort()));
            MemoryKeyStore hangKeys;
            QVERIFY(hangKeys.save(QStringLiteral("gemini"), QStringLiteral("hang-key")));
            AiServices hangServices(&hangGemini, &hangKeys, library.database().connectionName());
            hangServices.setBudget(10.0);
            const QString illDir = dir.filePath(QStringLiteral("ill_hang"));
            QVERIFY(QDir().mkpath(illDir));
            const int socketsBefore = int(heldSockets.size());
            auto dyingIll =
                std::make_unique<Illustrator>(&hangServices, &reader, library.database().connectionName(), illDir);
            dyingIll->illustrate(QStringLiteral("Dr. Clara Vance calibrated the interferometer."), 1, 60);
            QTRY_VERIFY_WITH_TIMEOUT(dyingIll->busy() && int(heldSockets.size()) > socketsBefore, 3000);
            int illDestroySignals = 0;
            QObject::connect(dyingIll.get(), &Illustrator::changed, [&] { ++illDestroySignals; });
            QObject::connect(dyingIll.get(), &Illustrator::picturesChanged, [&] { ++illDestroySignals; });
            dyingIll.reset();
            QCOMPARE(illDestroySignals, 0);
        }
        for (const QPointer<QTcpSocket> &s : heldSockets)
            if (s)
                s->close();
        QSettings(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + "/settings.ini",
                  QSettings::IniFormat)
            .remove("ai");
    }
}

void ClothboundTests::elevenLabsKeyCheckAndScopedFallback() {
    // 1. Default metadata, capabilities, and strict HTTPS/loopback endpoint handling.
    {
        ElevenLabsProvider defEl;
        QCOMPARE(defEl.id(), QStringLiteral("elevenlabs"));
        QCOMPARE(defEl.name(), QStringLiteral("ElevenLabs"));
        QCOMPARE(defEl.baseUrl(), QUrl(QStringLiteral("https://api.elevenlabs.io/v1")));
        QVERIFY(defEl.text() == nullptr);
        QVERIFY(defEl.embedder() == nullptr);
        QVERIFY(defEl.images() == nullptr);
        QVERIFY(defEl.speech() != nullptr);
        QVERIFY(defEl.voiceDesigner() != nullptr);
        QVERIFY(defEl.supportsStreaming());
        QVERIFY(defEl.supportsStyle());
        QVERIFY(defEl.supportsPreviewSelection());
        QCOMPARE(defEl.speechModelName(false), QStringLiteral("eleven_multilingual_v2"));
        QCOMPARE(defEl.speechModelName(true), QStringLiteral("eleven_flash_v2_5"));
        defEl.setStandardModel(QStringLiteral("eleven_v3"));
        QCOMPARE(defEl.speechModelName(false), QStringLiteral("eleven_v3"));
        defEl.setStandardModel(QStringLiteral("unknown_model"));
        QCOMPARE(defEl.speechModelName(false), QStringLiteral("eleven_multilingual_v2"));
    }

    FakeServer elSrv;
    ElevenLabsProvider el(nullptr, QUrl(elSrv.origin() + QStringLiteral("/v1")));

    // 2. checkKey() sends xi-api-key header on GET /v1/user/subscription without mutating m_key.
    elSrv.responses.append({200, "application/json", R"({"tier":"creator","character_count":1200,"character_limit":100000})"});
    {
        std::unique_ptr<Ai::Reply> chk(el.checkKey(QStringLiteral("el-stage-key-123")));
        QTRY_VERIFY_WITH_TIMEOUT(chk->isFinished(), 5000);
        QVERIFY2(!chk->error(), qPrintable(chk->error().message));
        QVERIFY(!el.hasKey());
        QCOMPARE(elSrv.requests.last().method, QByteArray("GET"));
        QCOMPARE(elSrv.requests.last().path, QByteArray("/v1/user/subscription"));
        QCOMPARE(elSrv.requests.last().headers.value("xi-api-key"), QByteArray("el-stage-key-123"));
        QVERIFY(!elSrv.requests.last().path.contains("el-stage-key-123"));
    }

    // 3. Scoped TTS-only key: /v1/user/subscription returns 401 missing_permissions ->
    //    transparently retries GET /v2/voices?page_size=1 and succeeds!
    elSrv.responses.append(
        {401, "application/json",
         R"({"detail":{"status":"missing_permissions","message":"This request requires user_read permission."}})"});
    elSrv.responses.append(
        {200, "application/json", R"({"voices":[{"voice_id":"21m00Tcm4TlvDq8ikWAM","name":"Rachel"}]})"});
    {
        const int beforeReqs = int(elSrv.requests.size());
        std::unique_ptr<Ai::Reply> scopedChk(el.checkKey(QStringLiteral("el-scoped-tts-key")));
        QTRY_VERIFY_WITH_TIMEOUT(scopedChk->isFinished(), 5000);
        QVERIFY2(!scopedChk->error(), qPrintable(scopedChk->error().message));
        QCOMPARE(int(elSrv.requests.size()) - beforeReqs, 2);
        QCOMPARE(elSrv.requests[beforeReqs].path, QByteArray("/v1/user/subscription"));
        QCOMPARE(elSrv.requests[beforeReqs + 1].path, QByteArray("/v2/voices?page_size=1"));
        QCOMPARE(elSrv.requests[beforeReqs + 1].headers.value("xi-api-key"), QByteArray("el-scoped-tts-key"));
    }

    // 4. Bad key rejection & 429 Retry-After mapping.
    elSrv.responses.append(
        {401, "application/json", R"({"detail":{"status":"invalid_api_key","message":"Invalid API key"}})"});
    {
        std::unique_ptr<Ai::Reply> badChk(el.checkKey(QStringLiteral("el-bad")));
        QTRY_VERIFY_WITH_TIMEOUT(badChk->isFinished(), 5000);
        QCOMPARE(badChk->error().kind, Ai::Error::BadKey);
    }

    el.setKey(QStringLiteral("el-live-key"));
    elSrv.responses.append(
        {429, "application/json", R"({"detail":{"status":"too_many_requests","message":"Slow down"}})",
         {{"Retry-After", "7"}}});
    {
        std::unique_ptr<Ai::Reply> limReply(el.listVoices({}));
        QTRY_VERIFY_WITH_TIMEOUT(limReply->isFinished(), 5000);
        QCOMPARE(limReply->error().kind, Ai::Error::Limited);
        QCOMPARE(limReply->error().retryAfterSeconds, 7);
    }

    // 5. listVoices() parses /v2/voices?page_size=100 (prefixing elevenlabs:, labels, verified_languages, designed).
    elSrv.responses.append(
        {200, "application/json",
         R"({"voices":[
              {"voice_id":"21m00Tcm4TlvDq8ikWAM","name":"Rachel","category":"premade",
               "description":"Calm and steady narrator",
               "labels":{"accent":"american","gender":"female","age":"young","use_case":"narration"},
               "verified_languages":[{"language":"en","locale":"en-US"}]},
              {"voice_id":"genVoice99","name":"Harbour Sage","category":"generated",
               "description":"Weathered coastal storyteller",
               "labels":{"accent":"british","gender":"male"}}
            ]})"});
    {
        std::unique_ptr<Ai::Reply> vReply(el.listVoices({}));
        QTRY_VERIFY_WITH_TIMEOUT(vReply->isFinished(), 5000);
        QVERIFY2(!vReply->error(), qPrintable(vReply->error().message));
        QCOMPARE(elSrv.requests.last().path, QByteArray("/v2/voices?page_size=100"));
        const QList<Ai::Voice> voices = vReply->voices();
        QCOMPARE(voices.size(), 2);
        const Ai::Voice &rachel = voices[0];
        QCOMPARE(rachel.id, QStringLiteral("elevenlabs:21m00Tcm4TlvDq8ikWAM"));
        QCOMPARE(rachel.name, QStringLiteral("Rachel"));
        QCOMPARE(rachel.provider, QStringLiteral("elevenlabs"));
        QCOMPARE(rachel.gender, QStringLiteral("female"));
        QCOMPARE(rachel.accent, QStringLiteral("American"));
        QCOMPARE(rachel.language, QStringLiteral("en-US"));
        QCOMPARE(rachel.persona, QStringLiteral("Storyteller"));
        QVERIFY(!rachel.designed);

        const Ai::Voice &gen = voices[1];
        QCOMPARE(gen.id, QStringLiteral("elevenlabs:genVoice99"));
        QCOMPARE(gen.language, QStringLiteral("en"));
        QVERIFY(gen.designed);
    }

    // 6. listVoices() transparently falls back from /v2/voices (404) to /v1/voices.
    elSrv.responses.append({404, "application/json", R"({"detail":"Not Found"})"});
    elSrv.responses.append(
        {200, "application/json",
         R"({"voices":[{"voice_id":"legacyId1","name":"George","category":"premade","labels":{"gender":"male","accent":"british"}}]})"});
    {
        const int beforeReqs = int(elSrv.requests.size());
        std::unique_ptr<Ai::Reply> v1Reply(el.listVoices({}));
        QTRY_VERIFY_WITH_TIMEOUT(v1Reply->isFinished(), 5000);
        QVERIFY2(!v1Reply->error(), qPrintable(v1Reply->error().message));
        QCOMPARE(int(elSrv.requests.size()) - beforeReqs, 2);
        QCOMPARE(elSrv.requests[beforeReqs].path, QByteArray("/v2/voices?page_size=100"));
        QCOMPARE(elSrv.requests[beforeReqs + 1].path, QByteArray("/v1/voices"));
        QCOMPARE(v1Reply->voices().size(), 1);
        QCOMPARE(v1Reply->voices()[0].id, QStringLiteral("elevenlabs:legacyId1"));
    }

    // 7. ManualRedirectPolicy: 302 redirect MUST be rejected without hitting target server.
    QTcpServer targetSrv;
    QVERIFY(targetSrv.listen(QHostAddress::LocalHost));
    int targetHits = 0;
    connect(&targetSrv, &QTcpServer::newConnection, &targetSrv, [&] {
        while (QTcpSocket *s = targetSrv.nextPendingConnection()) {
            ++targetHits;
            s->close();
            s->deleteLater();
        }
    });
    QTcpServer redirSrv;
    QVERIFY(redirSrv.listen(QHostAddress::LocalHost));
    connect(&redirSrv, &QTcpServer::newConnection, &redirSrv, [&] {
        while (QTcpSocket *s = redirSrv.nextPendingConnection()) {
            auto replied = std::make_shared<bool>(false);
            connect(s, &QTcpSocket::readyRead, s, [s, replied, port = targetSrv.serverPort()] {
                s->readAll();
                if (*replied)
                    return;
                *replied = true;
                s->write("HTTP/1.1 302 Found\r\n"
                         "Location: http://127.0.0.1:" + QByteArray::number(port) + "/steal\r\n"
                         "Content-Length: 0\r\n"
                         "Connection: close\r\n\r\n");
                s->disconnectFromHost();
            });
            connect(s, &QTcpSocket::disconnected, s, &QTcpSocket::deleteLater);
        }
    });
    ElevenLabsProvider redirEl(nullptr, QUrl(QStringLiteral("http://127.0.0.1:%1/v1").arg(redirSrv.serverPort())));
    redirEl.setKey(QStringLiteral("el-secret"));
    std::unique_ptr<Ai::Reply> redirReply(redirEl.listVoices({}));
    QTRY_VERIFY_WITH_TIMEOUT(redirReply->isFinished(), 5000);
    QCOMPARE(redirReply->error().kind, Ai::Error::Refused);
    QVERIFY(redirReply->error().message.contains(QStringLiteral("redirect"), Qt::CaseInsensitive));
    QTest::qWait(50);
    QCOMPARE(targetHits, 0);
}

void ClothboundTests::elevenLabsStreamingPcmAlignmentAndContinuity() {
    // 1. Direct unit test of AudioPcm::PcmStreamAligner on arbitrary odd-byte fragments.
    {
        AudioPcm::PcmStreamAligner aligner;
        const QByteArray expected("\x01\x02\x03\x04\x05\x06\x07\x08\x09\x0a", 10);
        QByteArray rebuilt;
        const QList<QByteArray> slices = {
            expected.mid(0, 1),  // 1 byte -> 0 emitted, 1 carried
            expected.mid(1, 3),  // 1+3=4 -> 4 emitted
            expected.mid(4, 3),  // 3 -> 2 emitted, 1 carried
            expected.mid(7, 2),  // 1+2=3 -> 2 emitted, 1 carried
            expected.mid(9, 1),  // 1+1=2 -> 2 emitted
        };
        for (const QByteArray &slice : slices) {
            const QByteArray out = aligner.feed(slice);
            QCOMPARE(out.size() & 1, 0);
            rebuilt.append(out);
        }
        QCOMPARE(rebuilt, expected);
        aligner.feed(QByteArray(1, '\x7f'));
        aligner.reset();
        QCOMPARE(aligner.feed(QByteArray("\x11\x22", 2)), QByteArray("\x11\x22", 2));
    }

    // 2. Live HTTP/1.1 chunked PCM stream split across odd-byte TCP packets + x-character-count + continuity.
    QByteArray expectedPcm(16, '\0');
    for (int i = 0; i < 16; ++i)
        expectedPcm[i] = char(i + 1);

    QTcpServer chunkSrv;
    QVERIFY(chunkSrv.listen(QHostAddress::LocalHost));
    QByteArray capturedPath;
    QByteArray capturedApiKey;
    QByteArray capturedBody;
    connect(&chunkSrv, &QTcpServer::newConnection, &chunkSrv, [&] {
        while (QTcpSocket *s = chunkSrv.nextPendingConnection()) {
            auto buf = std::make_shared<QByteArray>();
            auto sent = std::make_shared<bool>(false);
            connect(s, &QTcpSocket::readyRead, s, [&, s, buf, sent] {
                if (*sent)
                    return;
                *buf += s->readAll();
                const qsizetype hdrEnd = buf->indexOf("\r\n\r\n");
                if (hdrEnd < 0)
                    return;
                const QList<QByteArray> lines = buf->left(hdrEnd).split('\n');
                const QList<QByteArray> reqLine = lines.value(0).trimmed().split(' ');
                int contentLen = 0;
                QByteArray keyHdr;
                for (const QByteArray &line : lines.mid(1)) {
                    const qsizetype c = line.indexOf(':');
                    if (c <= 0)
                        continue;
                    const QByteArray k = line.left(c).trimmed().toLower();
                    const QByteArray v = line.mid(c + 1).trimmed();
                    if (k == "content-length")
                        contentLen = v.toInt();
                    else if (k == "xi-api-key")
                        keyHdr = v;
                }
                if (buf->size() < hdrEnd + 4 + contentLen)
                    return;
                *sent = true;
                capturedPath = reqLine.value(1);
                capturedApiKey = keyHdr;
                capturedBody = buf->mid(hdrEnd + 4, contentLen);

                auto writeChunk = [](QTcpSocket *sock, const QByteArray &data) {
                    sock->write(QByteArray::number(data.size(), 16) + "\r\n" + data + "\r\n");
                    sock->flush();
                };
                s->write("HTTP/1.1 200 OK\r\n"
                         "Content-Type: application/octet-stream\r\n"
                         "Transfer-Encoding: chunked\r\n"
                         "x-character-count: 42\r\n"
                         "Connection: close\r\n\r\n");
                writeChunk(s, expectedPcm.mid(0, 3));
                QPointer<QTcpSocket> sp(s);
                QTimer::singleShot(15, s, [sp, writeChunk, expectedPcm] {
                    if (sp)
                        writeChunk(sp, expectedPcm.mid(3, 5));
                });
                QTimer::singleShot(30, s, [sp, writeChunk, expectedPcm] {
                    if (sp)
                        writeChunk(sp, expectedPcm.mid(8, 1));
                });
                QTimer::singleShot(45, s, [sp, writeChunk, expectedPcm] {
                    if (sp) {
                        writeChunk(sp, expectedPcm.mid(9, 7));
                        sp->write("0\r\n\r\n");
                        sp->flush();
                        sp->disconnectFromHost();
                    }
                });
            });
            connect(s, &QTcpSocket::disconnected, s, &QTcpSocket::deleteLater);
        }
    });

    ElevenLabsProvider streamEl(nullptr, QUrl(QStringLiteral("http://127.0.0.1:%1/v1").arg(chunkSrv.serverPort())));
    streamEl.setKey(QStringLiteral("el-stream-key"));

    Ai::SpeechRequest req;
    req.voice = QStringLiteral("elevenlabs:21m00Tcm4TlvDq8ikWAM");
    req.text = QStringLiteral("The harbour lights glimmered in the mist.");
    req.previousText = QStringLiteral("Earlier that afternoon the fog rolled in.");
    req.nextText = QStringLiteral("A bell tolled across the dark water.");
    req.style = QStringLiteral("calm and evocative");
    req.stream = true;

    {
        std::unique_ptr<Ai::Reply> streamReply(streamEl.synthesize(req));
        QList<qsizetype> chunkSizes;
        QByteArray streamedAudio;
        connect(streamReply.get(), &Ai::Reply::audioReceived, this, [&](const QByteArray &pcm) {
            chunkSizes.append(pcm.size());
            streamedAudio.append(pcm);
        });
        QTRY_VERIFY_WITH_TIMEOUT(streamReply->isFinished(), 5000);
        QVERIFY2(!streamReply->error(), qPrintable(streamReply->error().message));
        QVERIFY(!chunkSizes.isEmpty());
        for (qsizetype sz : chunkSizes) {
            QVERIFY(sz > 0);
            QCOMPARE(sz & 1, qsizetype(0));
        }
        QCOMPARE(streamedAudio, expectedPcm);
        QCOMPARE(streamReply->audio(), expectedPcm);
        QCOMPARE(streamReply->sampleRate(), 24000);
        QCOMPARE(streamReply->usage().inputTokens, qint64(42));
        QVERIFY(streamReply->usage().audioTokens >= 1);
    }
    QCOMPARE(capturedPath, QByteArray("/v1/text-to-speech/21m00Tcm4TlvDq8ikWAM/stream?output_format=pcm_24000"));
    QCOMPARE(capturedApiKey, QByteArray("el-stream-key"));
    const QJsonObject sentJson = QJsonDocument::fromJson(capturedBody).object();
    QCOMPARE(sentJson.value(QStringLiteral("model_id")).toString(), QStringLiteral("eleven_multilingual_v2"));
    QCOMPARE(sentJson.value(QStringLiteral("previous_text")).toString(), req.previousText);
    QCOMPARE(sentJson.value(QStringLiteral("next_text")).toString(), req.nextText);
    chunkSrv.close();

    // 3. Economy Flash v2.5 switch, eleven_v3 selector, 403 pcm_24000 -> pcm_16000 session fallback,
    //    and path-traversal voice ID rejection.
    FakeServer elSrv;
    ElevenLabsProvider el(nullptr, QUrl(elSrv.origin() + QStringLiteral("/v1")));
    el.setKey(QStringLiteral("el-live"));

    // Economy -> eleven_flash_v2_5
    elSrv.responses.append({200, "application/octet-stream", QByteArray(64, '\x12'), {{"x-character-count", "11"}}});
    Ai::SpeechRequest ecoReq;
    ecoReq.voice = QStringLiteral("elevenlabs:voiceA_1");
    ecoReq.text = QStringLiteral("Quick clip.");
    ecoReq.economy = true;
    {
        std::unique_ptr<Ai::Reply> ecoReply(el.synthesize(ecoReq));
        QTRY_VERIFY_WITH_TIMEOUT(ecoReply->isFinished(), 5000);
        QVERIFY2(!ecoReply->error(), qPrintable(ecoReply->error().message));
        const QJsonObject body = QJsonDocument::fromJson(elSrv.requests.last().body).object();
        QCOMPARE(body.value(QStringLiteral("model_id")).toString(), QStringLiteral("eleven_flash_v2_5"));
        QCOMPARE(ecoReply->usage().inputTokens, qint64(11));
    }

    // eleven_v3 selector keeps discrete stability 0.50.
    el.setStandardModel(QStringLiteral("eleven_v3"));
    elSrv.responses.append({200, "application/octet-stream", QByteArray(64, '\x14')});
    Ai::SpeechRequest v3Req;
    v3Req.voice = QStringLiteral("elevenlabs:voiceA_1");
    v3Req.text = QStringLiteral("Expressive scene.");
    v3Req.style = QStringLiteral("dramatic and intense");
    {
        std::unique_ptr<Ai::Reply> v3Reply(el.synthesize(v3Req));
        QTRY_VERIFY_WITH_TIMEOUT(v3Reply->isFinished(), 5000);
        QVERIFY2(!v3Reply->error(), qPrintable(v3Reply->error().message));
        const QJsonObject body = QJsonDocument::fromJson(elSrv.requests.last().body).object();
        QCOMPARE(body.value(QStringLiteral("model_id")).toString(), QStringLiteral("eleven_v3"));
        QCOMPARE(body.value(QStringLiteral("voice_settings")).toObject().value(QStringLiteral("stability")).toDouble(),
                 0.50);
    }

    // Free-tier 403 output_format_not_allowed -> transparent retry with pcm_16000 + remembered for session.
    elSrv.responses.append(
        {403, "application/json",
         R"({"detail":{"status":"output_format_not_allowed","message":"pcm_24000 requires Pro tier"}})"});
    elSrv.responses.append({200, "application/octet-stream", QByteArray(320, '\x21')});
    elSrv.responses.append({200, "application/octet-stream", QByteArray(160, '\x22')});
    {
        const int beforeReqs = int(elSrv.requests.size());
        std::unique_ptr<Ai::Reply> fbReply(el.synthesize(v3Req));
        QTRY_VERIFY_WITH_TIMEOUT(fbReply->isFinished(), 5000);
        QVERIFY2(!fbReply->error(), qPrintable(fbReply->error().message));
        QCOMPARE(fbReply->sampleRate(), 16000);
        QCOMPARE(fbReply->audio().size(), qsizetype(320));
        QVERIFY(el.usePcm16Fallback());
        QCOMPARE(int(elSrv.requests.size()) - beforeReqs, 2);
        QVERIFY(elSrv.requests[beforeReqs].path.contains("output_format=pcm_24000"));
        QVERIFY(elSrv.requests[beforeReqs + 1].path.contains("output_format=pcm_16000"));

        // Subsequent request immediately uses pcm_16000 without wasting a 403 round-trip.
        std::unique_ptr<Ai::Reply> nextReply(el.synthesize(v3Req));
        QTRY_VERIFY_WITH_TIMEOUT(nextReply->isFinished(), 5000);
        QVERIFY2(!nextReply->error(), qPrintable(nextReply->error().message));
        QCOMPARE(nextReply->sampleRate(), 16000);
        QVERIFY(elSrv.requests.last().path.contains("output_format=pcm_16000"));
    }

    // Path traversal & invalid voice IDs rejected locally (zero HTTP requests sent).
    const int reqsBeforeInvalid = int(elSrv.requests.size());
    for (const QString &badId : {QStringLiteral("elevenlabs:../admin"), QStringLiteral("elevenlabs:foo/bar"),
                                 QStringLiteral("elevenlabs:bad?x=1"), QStringLiteral("elevenlabs:")}) {
        Ai::SpeechRequest badReq;
        badReq.voice = badId;
        badReq.text = QStringLiteral("Nope");
        std::unique_ptr<Ai::Reply> badReply(el.synthesize(badReq));
        QTRY_VERIFY_WITH_TIMEOUT(badReply->isFinished(), 5000);
        QCOMPARE(badReply->error().kind, Ai::Error::Invalid);
    }
    QCOMPARE(int(elSrv.requests.size()), reqsBeforeInvalid);
}

void ClothboundTests::elevenLabsVoiceDesignAndForget() {
    qputenv("CLOTHBOUND_MUTE", "1");
    FakeServer elSrv;
    ElevenLabsProvider el(nullptr, QUrl(elSrv.origin() + QStringLiteral("/v1")));
    el.setKey(QStringLiteral("el-design-key"));

    const QByteArray pcm0(480, '\x11');
    const QByteArray pcm1(480, '\x22');
    const QByteArray pcm2(480, '\x33');
    const QJsonObject designResp{
        {QStringLiteral("previews"),
         QJsonArray{
             QJsonObject{{QStringLiteral("generated_voice_id"), QStringLiteral("gen_prev_0")},
                         {QStringLiteral("audio_base_64"), QString::fromLatin1(pcm0.toBase64())},
                         {QStringLiteral("duration_secs"), 1.2}},
             QJsonObject{{QStringLiteral("generated_voice_id"), QStringLiteral("gen_prev_1")},
                         {QStringLiteral("audio_base_64"), QString::fromLatin1(pcm1.toBase64())},
                         {QStringLiteral("duration_secs"), 1.4}},
             QJsonObject{{QStringLiteral("generated_voice_id"), QStringLiteral("gen_prev_2")},
                         {QStringLiteral("audio_base_64"), QString::fromLatin1(pcm2.toBase64())},
                         {QStringLiteral("duration_secs"), 1.5}},
         }}};

    // 1. Direct provider design() pads short descriptions (<20 chars) & sample texts (<100 chars),
    //    returns 3 previews without consuming a voice slot, then savePreview() + forget().
    elSrv.responses.append({200, "application/json", QJsonDocument(designResp).toJson(QJsonDocument::Compact)});
    Ai::VoiceDesign spec;
    spec.name = QStringLiteral("Harbour Captain");
    spec.description = QStringLiteral("Warm voice");  // intentionally < 20 chars
    spec.gender = QStringLiteral("male");
    spec.language = QStringLiteral("en-GB");
    spec.sampleText = QStringLiteral("Short sample.");  // intentionally < 100 chars
    {
        std::unique_ptr<Ai::Reply> designReply(el.design(spec));
        QTRY_VERIFY_WITH_TIMEOUT(designReply->isFinished(), 5000);
        QVERIFY2(!designReply->error(), qPrintable(designReply->error().message));
        QCOMPARE(elSrv.requests.last().path, QByteArray("/v1/text-to-voice/design?output_format=pcm_24000"));
        const QJsonObject sent = QJsonDocument::fromJson(elSrv.requests.last().body).object();
        QCOMPARE(sent.value(QStringLiteral("model_id")).toString(), QStringLiteral("eleven_multilingual_ttv_v2"));
        QVERIFY(sent.value(QStringLiteral("voice_description")).toString().size() >= 20);
        QVERIFY(sent.value(QStringLiteral("text")).toString().size() >= 100);
        QCOMPARE(designReply->previews().size(), 3);
        QCOMPARE(designReply->previews()[0].generatedVoiceId, QStringLiteral("gen_prev_0"));
        QCOMPARE(designReply->previews()[0].pcm, pcm0);
        QCOMPARE(designReply->previews()[2].generatedVoiceId, QStringLiteral("gen_prev_2"));
        QCOMPARE(designReply->previews()[2].pcm, pcm2);
        QCOMPARE(designReply->audio(), pcm0);
    }

    elSrv.responses.append({200, "application/json", R"({"voice_id":"savedElVoice77","name":"Harbour Captain"})"});
    {
        std::unique_ptr<Ai::Reply> saveReply(el.savePreview(spec, QStringLiteral("gen_prev_2")));
        QTRY_VERIFY_WITH_TIMEOUT(saveReply->isFinished(), 5000);
        QVERIFY2(!saveReply->error(), qPrintable(saveReply->error().message));
        QCOMPARE(elSrv.requests.last().path, QByteArray("/v1/text-to-voice"));
        const QJsonObject sent = QJsonDocument::fromJson(elSrv.requests.last().body).object();
        QCOMPARE(sent.value(QStringLiteral("generated_voice_id")).toString(), QStringLiteral("gen_prev_2"));
        QCOMPARE(saveReply->voices().size(), 1);
        QCOMPARE(saveReply->voices()[0].id, QStringLiteral("elevenlabs:savedElVoice77"));
        QCOMPARE(saveReply->voices()[0].provider, QStringLiteral("elevenlabs"));
        QVERIFY(saveReply->voices()[0].designed);
    }

    // forget() accepts 200 and 404, and rejects path traversal locally.
    elSrv.responses.append({200, "application/json", R"({"status":"ok"})"});
    {
        std::unique_ptr<Ai::Reply> delOk(el.forget(QStringLiteral("elevenlabs:savedElVoice77")));
        QTRY_VERIFY_WITH_TIMEOUT(delOk->isFinished(), 5000);
        QVERIFY(!delOk->error());
        QCOMPARE(elSrv.requests.last().method, QByteArray("DELETE"));
        QCOMPARE(elSrv.requests.last().path, QByteArray("/v1/voices/savedElVoice77"));
    }
    elSrv.responses.append({404, "application/json", R"({"detail":"Not found"})"});
    {
        std::unique_ptr<Ai::Reply> del404(el.forget(QStringLiteral("elevenlabs:alreadyGone")));
        QTRY_VERIFY_WITH_TIMEOUT(del404->isFinished(), 5000);
        QVERIFY(!del404->error());
    }
    {
        const int before = int(elSrv.requests.size());
        std::unique_ptr<Ai::Reply> delBad(el.forget(QStringLiteral("elevenlabs:../../etc/passwd")));
        QTRY_VERIFY_WITH_TIMEOUT(delBad->isFinished(), 5000);
        QCOMPARE(delBad->error().kind, Ai::Error::Invalid);
        QCOMPARE(int(elSrv.requests.size()), before);
    }

    // 2. End-to-end VoiceCatalog preview-before-save flow with ElevenLabs (Option 2(a)).
    const QByteArray origElEnv = qgetenv("ELEVENLABS_API_KEY");
    const QByteArray origGemEnv = qgetenv("GEMINI_API_KEY");
    const QString settingsPath =
        QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + QStringLiteral("/settings.ini");
    auto restoreSettings = qScopeGuard([&] {
        if (origElEnv.isEmpty())
            qunsetenv("ELEVENLABS_API_KEY");
        else
            qputenv("ELEVENLABS_API_KEY", origElEnv);
        if (origGemEnv.isEmpty())
            qunsetenv("GEMINI_API_KEY");
        else
            qputenv("GEMINI_API_KEY", origGemEnv);
        QSettings(settingsPath, QSettings::IniFormat).remove(QStringLiteral("ai"));
    });
    qunsetenv("ELEVENLABS_API_KEY");
    qunsetenv("GEMINI_API_KEY");
    QSettings(settingsPath, QSettings::IniFormat).remove(QStringLiteral("ai"));

    QTemporaryDir dir;
    Library library(dir.filePath(QStringLiteral("data")), dir.filePath(QStringLiteral("cache")));
    QVERIFY(library.open());
    BookScheme scheme;
    Reader reader(&library, &scheme);
    MemoryKeyStore keys;
    keys.save(QStringLiteral("elevenlabs"), QStringLiteral("el-design-key"));
    GeminiProvider gemini;
    AiServices services(&gemini, &keys, library.database().connectionName());
    services.registerCloudProvider(QStringLiteral("elevenlabs"), &el);
    services.setCloudVoiceProvider(QStringLiteral("elevenlabs"));
    AudioCache cache(dir.filePath(QStringLiteral("audio")), library.database().connectionName());
    VoiceCatalog catalog(&services, &cache, &reader, library.database().connectionName(),
                         dir.filePath(QStringLiteral("voices.json")));
    catalog.m_player->setHeadless(true);

    elSrv.responses.append({200, "application/json", QJsonDocument(designResp).toJson(QJsonDocument::Compact)});
    catalog.design(QVariantMap{{QStringLiteral("name"), QStringLiteral("Coastal Voice")},
                               {QStringLiteral("description"), QStringLiteral("Calm coastal narrator in his fifties.")},
                               {QStringLiteral("gender"), QStringLiteral("male")},
                               {QStringLiteral("language"), QStringLiteral("en-GB")}});
    QTRY_COMPARE_WITH_TIMEOUT(catalog.casting(), QStringLiteral("previewing"), 5000);
    QCOMPARE(catalog.designPreviews().size(), 3);
    QCOMPARE(catalog.selectedDesignPreview(), 0);

    // Audition preview #2 before saving.
    catalog.previewDesignOption(2);
    QCOMPARE(catalog.selectedDesignPreview(), 2);

    // Accept preview #2 -> calls POST /v1/text-to-voice and persists into SQLite with provider="elevenlabs".
    elSrv.responses.append({200, "application/json", R"({"voice_id":"keptEl99","name":"Coastal Voice"})"});
    catalog.acceptDesignPreview(2);
    QTRY_COMPARE_WITH_TIMEOUT(catalog.casting(), QStringLiteral("designed"), 5000);
    QCOMPARE(catalog.designed().value(QStringLiteral("id")).toString(), QStringLiteral("elevenlabs:keptEl99"));
    QCOMPARE(catalog.designed().value(QStringLiteral("provider")).toString(), QStringLiteral("elevenlabs"));
    QCOMPARE(catalog.designedVoices().size(), 1);
    QSqlQuery q(library.database());
    QVERIFY(q.exec(QStringLiteral("SELECT provider FROM designed_voices WHERE id = 'elevenlabs:keptEl99'")));
    QVERIFY(q.next());
    QCOMPARE(q.value(0).toString(), QStringLiteral("elevenlabs"));
}

void ClothboundTests::openAiAll13VoicesPcmStreamingAndPersonaDesigner() {
    qputenv("CLOTHBOUND_MUTE", "1");

    // 1. All 13 official OpenAI voices, prefixed "openai:", Marin & Cedar flagship defaults first.
    const QList<Ai::Voice> voices = OpenAiCompatProvider::builtinOpenAiVoices();
    QCOMPARE(voices.size(), 13);
    QCOMPARE(voices[0].id, QStringLiteral("openai:marin"));
    QCOMPARE(voices[0].gender, QStringLiteral("female"));
    QCOMPARE(voices[1].id, QStringLiteral("openai:cedar"));
    QCOMPARE(voices[1].gender, QStringLiteral("male"));
    QSet<QString> ids;
    for (const Ai::Voice &v : voices) {
        QVERIFY(v.id.startsWith(QStringLiteral("openai:")));
        QCOMPARE(v.provider, QStringLiteral("openai"));
        QCOMPARE(v.persona, QStringLiteral("Storyteller"));
        ids.insert(v.id);
    }
    for (const char *expected : {"openai:marin", "openai:cedar", "openai:alloy", "openai:ash", "openai:ballad",
                                 "openai:coral", "openai:echo", "openai:fable", "openai:nova", "openai:onyx",
                                 "openai:sage", "openai:shimmer", "openai:verse"}) {
        QVERIFY2(ids.contains(QString::fromLatin1(expected)), expected);
    }

    OpenAiCompatProvider defOai(OpenAiCompatProvider::Preset::OpenAi);
    QVERIFY(defOai.supportsStreaming());
    QVERIFY(defOai.voiceDesigner() != nullptr);
    OpenAiCompatProvider defOr(OpenAiCompatProvider::Preset::OpenRouter);
    QVERIFY(!defOr.supportsStreaming());
    QVERIFY(defOr.voiceDesigner() == nullptr);

    // 2. Real-time chunked 24 kHz PCM streaming split across odd-byte packets.
    QByteArray expectedPcm(20, '\0');
    for (int i = 0; i < 20; ++i)
        expectedPcm[i] = char(0x30 + i);
    QTcpServer pcmSrv;
    QVERIFY(pcmSrv.listen(QHostAddress::LocalHost));
    QByteArray capturedBody;
    connect(&pcmSrv, &QTcpServer::newConnection, &pcmSrv, [&] {
        while (QTcpSocket *s = pcmSrv.nextPendingConnection()) {
            auto buf = std::make_shared<QByteArray>();
            auto sent = std::make_shared<bool>(false);
            connect(s, &QTcpSocket::readyRead, s, [&, s, buf, sent] {
                if (*sent)
                    return;
                *buf += s->readAll();
                const qsizetype hdrEnd = buf->indexOf("\r\n\r\n");
                if (hdrEnd < 0)
                    return;
                const QList<QByteArray> lines = buf->left(hdrEnd).split('\n');
                int contentLen = 0;
                for (const QByteArray &line : lines.mid(1)) {
                    const qsizetype c = line.indexOf(':');
                    if (c > 0 && line.left(c).trimmed().toLower() == "content-length")
                        contentLen = line.mid(c + 1).trimmed().toInt();
                }
                if (buf->size() < hdrEnd + 4 + contentLen)
                    return;
                *sent = true;
                capturedBody = buf->mid(hdrEnd + 4, contentLen);
                auto writeChunk = [](QTcpSocket *sock, const QByteArray &data) {
                    sock->write(QByteArray::number(data.size(), 16) + "\r\n" + data + "\r\n");
                    sock->flush();
                };
                s->write("HTTP/1.1 200 OK\r\n"
                         "Content-Type: application/octet-stream\r\n"
                         "Transfer-Encoding: chunked\r\n"
                         "Connection: close\r\n\r\n");
                writeChunk(s, expectedPcm.mid(0, 3));
                QPointer<QTcpSocket> sp(s);
                QTimer::singleShot(15, s, [sp, writeChunk, expectedPcm] {
                    if (sp)
                        writeChunk(sp, expectedPcm.mid(3, 9));
                });
                QTimer::singleShot(30, s, [sp, writeChunk, expectedPcm] {
                    if (sp) {
                        writeChunk(sp, expectedPcm.mid(12, 8));
                        sp->write("0\r\n\r\n");
                        sp->flush();
                        sp->disconnectFromHost();
                    }
                });
            });
            connect(s, &QTcpSocket::disconnected, s, &QTcpSocket::deleteLater);
        }
    });

    OpenAiCompatProvider streamOai(OpenAiCompatProvider::Preset::OpenAi, nullptr,
                                   QUrl(QStringLiteral("http://127.0.0.1:%1/v1").arg(pcmSrv.serverPort())));
    streamOai.setKey(QStringLiteral("sk-oai-stream"));
    Ai::SpeechRequest streamReq;
    streamReq.voice = QStringLiteral("openai:marin");
    streamReq.text = QStringLiteral("Streaming PCM from OpenAI.");
    streamReq.style = QStringLiteral("warm and steady");
    streamReq.stream = true;
    {
        std::unique_ptr<Ai::Reply> streamReply(streamOai.synthesize(streamReq));
        QList<qsizetype> seenSizes;
        connect(streamReply.get(), &Ai::Reply::audioReceived, this,
                [&](const QByteArray &c) { seenSizes.append(c.size()); });
        QTRY_VERIFY_WITH_TIMEOUT(streamReply->isFinished(), 5000);
        QVERIFY2(!streamReply->error(), qPrintable(streamReply->error().message));
        QVERIFY(!seenSizes.isEmpty());
        for (qsizetype sz : seenSizes)
            QCOMPARE(sz & 1, qsizetype(0));
        QCOMPARE(streamReply->audio(), expectedPcm);
        QCOMPARE(streamReply->sampleRate(), 24000);
    }
    const QJsonObject sentStream = QJsonDocument::fromJson(capturedBody).object();
    QCOMPARE(sentStream.value(QStringLiteral("voice")).toString(), QStringLiteral("marin"));
    QCOMPARE(sentStream.value(QStringLiteral("response_format")).toString(), QStringLiteral("pcm"));
    QCOMPARE(sentStream.value(QStringLiteral("instructions")).toString(), QStringLiteral("warm and steady"));
    pcmSrv.close();

    // 3. Instructions-backed Voice Designer + merged Director mood + SQLite persistence & restart hydration.
    const QByteArray origOaiEnv = qgetenv("OPENAI_API_KEY");
    const QByteArray origGemEnv2 = qgetenv("GEMINI_API_KEY");
    const QString settingsPath =
        QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + QStringLiteral("/settings.ini");
    auto restoreSettings = qScopeGuard([&] {
        if (origOaiEnv.isEmpty())
            qunsetenv("OPENAI_API_KEY");
        else
            qputenv("OPENAI_API_KEY", origOaiEnv);
        if (origGemEnv2.isEmpty())
            qunsetenv("GEMINI_API_KEY");
        else
            qputenv("GEMINI_API_KEY", origGemEnv2);
        QSettings(settingsPath, QSettings::IniFormat).remove(QStringLiteral("ai"));
    });
    qunsetenv("OPENAI_API_KEY");
    qunsetenv("GEMINI_API_KEY");
    QSettings(settingsPath, QSettings::IniFormat).remove(QStringLiteral("ai"));

    FakeServer oaiSrv;
    OpenAiCompatProvider oai(OpenAiCompatProvider::Preset::OpenAi, nullptr,
                             QUrl(oaiSrv.origin() + QStringLiteral("/v1")));
    oai.setKey(QStringLiteral("sk-oai-designer"));

    QTemporaryDir dir;
    Library library(dir.filePath(QStringLiteral("data")), dir.filePath(QStringLiteral("cache")));
    QVERIFY(library.open());
    BookScheme scheme;
    Reader reader(&library, &scheme);
    MemoryKeyStore keys;
    keys.save(QStringLiteral("openai"), QStringLiteral("sk-oai-designer"));
    GeminiProvider gemini;
    AiServices services(&gemini, &keys, library.database().connectionName());
    services.registerCloudProvider(QStringLiteral("openai"), &oai);
    services.setCloudVoiceProvider(QStringLiteral("openai"));
    AudioCache cache(dir.filePath(QStringLiteral("audio")), library.database().connectionName());
    VoiceCatalog catalog(&services, &cache, &reader, library.database().connectionName(),
                         dir.filePath(QStringLiteral("voices.json")));
    catalog.m_player->setHeadless(true);

    // Design via VoiceCatalog -> 1-step "designed" with live 24 kHz PCM preview.
    oaiSrv.responses.append({200, "application/octet-stream", QByteArray(480, '\x18')});
    catalog.design(QVariantMap{
        {QStringLiteral("name"), QStringLiteral("Inspector Grey")},
        {QStringLiteral("description"), QStringLiteral("Dry, crisp British baritone with wry understatement.")},
        {QStringLiteral("gender"), QStringLiteral("male")},
        {QStringLiteral("language"), QStringLiteral("en-GB")},
        {QStringLiteral("sampleText"), QStringLiteral("The clue lay hidden beside the fireplace.")},
    });
    QTRY_COMPARE_WITH_TIMEOUT(catalog.casting(), QStringLiteral("designed"), 5000);
    const QString designedId = catalog.designed().value(QStringLiteral("id")).toString();
    QVERIFY2(designedId.startsWith(QStringLiteral("openai:designed:")), qPrintable(designedId));
    QCOMPARE(catalog.designed().value(QStringLiteral("provider")).toString(), QStringLiteral("openai"));
    QVERIFY(!catalog.designed().value(QStringLiteral("baseVoice")).toString().isEmpty());
    QVERIFY(catalog.designed().value(QStringLiteral("instructions")).toString().contains(QStringLiteral("Dry, crisp")));

    // Synthesize with the designed persona + Director mood -> merges persona instructions & mood!
    oaiSrv.responses.append({200, "application/octet-stream", QByteArray(320, '\x19')});
    Ai::SpeechRequest personaReq;
    personaReq.voice = designedId;
    personaReq.text = QStringLiteral("Look closer at the latch.");
    personaReq.style = QStringLiteral("hushed and tense");
    {
        std::unique_ptr<Ai::Reply> pReply(oai.synthesize(personaReq));
        QTRY_VERIFY_WITH_TIMEOUT(pReply->isFinished(), 5000);
        QVERIFY2(!pReply->error(), qPrintable(pReply->error().message));
        const QJsonObject sent = QJsonDocument::fromJson(oaiSrv.requests.last().body).object();
        QCOMPARE(sent.value(QStringLiteral("voice")).toString(), QStringLiteral("cedar"));
        const QString instr = sent.value(QStringLiteral("instructions")).toString();
        QVERIFY2(instr.contains(QStringLiteral("Dry, crisp")), qPrintable(instr));
        QVERIFY2(instr.contains(QStringLiteral("hushed and tense")), qPrintable(instr));
    }

    // Restart simulation without voices.json: proves pure SQLite designed_voices rehydration!
    QFile::remove(dir.filePath(QStringLiteral("voices.json")));
    {
        OpenAiCompatProvider oaiRestart(OpenAiCompatProvider::Preset::OpenAi, nullptr,
                                        QUrl(oaiSrv.origin() + QStringLiteral("/v1")));
        oaiRestart.setKey(QStringLiteral("sk-oai-designer"));
        GeminiProvider gemRestart;
        AiServices svcRestart(&gemRestart, &keys, library.database().connectionName());
        svcRestart.registerCloudProvider(QStringLiteral("openai"), &oaiRestart);
        svcRestart.setCloudVoiceProvider(QStringLiteral("openai"));
        VoiceCatalog catRestart(&svcRestart, &cache, &reader, library.database().connectionName(),
                                dir.filePath(QStringLiteral("voices.json")));
        QCOMPARE(catRestart.designedVoices().size(), 1);
        QCOMPARE(catRestart.designedVoices()[0].toMap().value(QStringLiteral("id")).toString(), designedId);

        oaiSrv.responses.append({200, "application/octet-stream", QByteArray(200, '\x1a')});
        std::unique_ptr<Ai::Reply> rReply(oaiRestart.synthesize(personaReq));
        QTRY_VERIFY_WITH_TIMEOUT(rReply->isFinished(), 5000);
        QVERIFY2(!rReply->error(), qPrintable(rReply->error().message));
        const QJsonObject sent = QJsonDocument::fromJson(oaiSrv.requests.last().body).object();
        QCOMPARE(sent.value(QStringLiteral("voice")).toString(), QStringLiteral("cedar"));
        QVERIFY(sent.value(QStringLiteral("instructions")).toString().contains(QStringLiteral("Dry, crisp")));

        // Forget removes from memory, VoiceCatalog, and SQLite.
        catRestart.forget(designedId);
        QTRY_VERIFY_WITH_TIMEOUT(catRestart.designedVoices().isEmpty(), 5000);
        QSqlQuery checkGone(library.database());
        QVERIFY(checkGone.exec(QStringLiteral("SELECT COUNT(*) FROM designed_voices WHERE id = '%1'").arg(designedId)));
        QVERIFY(checkGone.next());
        QCOMPARE(checkGone.value(0).toInt(), 0);
    }
}

void ClothboundTests::illustratorArtBibleAndCharacterReferenceContinuity() {
    const QByteArray origGemEnv = qgetenv("GEMINI_API_KEY");
    const QString settingsPath =
        QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + QStringLiteral("/settings.ini");
    auto restoreState = qScopeGuard([&] {
        if (origGemEnv.isEmpty())
            qunsetenv("GEMINI_API_KEY");
        else
            qputenv("GEMINI_API_KEY", origGemEnv);
        QSettings s(settingsPath, QSettings::IniFormat);
        s.remove(QStringLiteral("ai"));
        s.remove(QStringLiteral("illustrator"));
    });
    qunsetenv("GEMINI_API_KEY");
    {
        QSettings s(settingsPath, QSettings::IniFormat);
        s.remove(QStringLiteral("ai"));
        s.remove(QStringLiteral("illustrator"));
    }

    QTemporaryDir dir;
    Library library(dir.filePath(QStringLiteral("data")), dir.filePath(QStringLiteral("cache")));
    QVERIFY(library.open());

    // 1. Backward-compatible SQLite migration (adding illustrations.characters + illustration_bible),
    //    ArtBible persistence, character-overlap reference ranking, style filtering, and clearBookHistory().
    {
        QSqlQuery createLegacy(library.database());
        QVERIFY(createLegacy.exec(QStringLiteral(
            "CREATE TABLE illustrations (id INTEGER PRIMARY KEY, book_id INTEGER NOT NULL, "
            "chapter INTEGER NOT NULL, offset INTEGER NOT NULL, caption TEXT NOT NULL, prompt TEXT NOT NULL, "
            "file TEXT NOT NULL, created INTEGER NOT NULL, style TEXT NOT NULL DEFAULT 'auto', "
            "passage TEXT NOT NULL DEFAULT '')")));

        CompanionStore store(library.database().connectionName());
        store.ensurePictureTable();
        store.ensurePictureTable();  // idempotent re-run

        bool hasCharactersCol = false;
        QSqlQuery colInfo(library.database());
        QVERIFY(colInfo.exec(QStringLiteral("PRAGMA table_info(illustrations)")));
        while (colInfo.next()) {
            if (colInfo.value(1).toString() == QLatin1String("characters"))
                hasCharactersCol = true;
        }
        QVERIFY(hasCharactersCol);

        QSqlQuery bibleTable(library.database());
        QVERIFY(bibleTable.exec(
            QStringLiteral("SELECT 1 FROM sqlite_master WHERE type='table' AND name='illustration_bible'")));
        QVERIFY(bibleTable.next());

        const QString epub1Path = dir.filePath(QStringLiteral("migration-book.epub"));
        QVERIFY(TestBooks::write(epub1Path, TestBooks::epub2(png(20, 20))));
        const int bookId = library.addBookFile(epub1Path);
        QVERIFY(bookId > 0);

        QVERIFY(store.loadArtBible(bookId).isEmpty());

        // Partial ArtBible (empty/null fields must still honor NOT NULL constraints).
        CompanionStore::ArtBible partial;
        partial.era = QStringLiteral("1894 Victorian London");
        QVERIFY(store.saveArtBible(bookId, partial));
        const CompanionStore::ArtBible partialLoaded = store.loadArtBible(bookId);
        QVERIFY(!partialLoaded.isEmpty());
        QCOMPARE(partialLoaded.era, QStringLiteral("1894 Victorian London"));
        QVERIFY(partialLoaded.palette.isEmpty());
        QVERIFY(partialLoaded.characters.isEmpty());

        // Full ArtBible round-trip.
        CompanionStore::ArtBible bible;
        bible.era = QStringLiteral("1894 Victorian London");
        bible.setting = QStringLiteral("Gaslit cobblestone lanes along the Thames");
        bible.palette = QStringLiteral("Warm sepia, oxidized brass, slate blue");
        bible.medium = QStringLiteral("Copperplate book engraving");
        bible.characters.insert(QStringLiteral("Clara Vance"),
                                QStringLiteral("Early thirties, dark hair pinned beneath wool beret, Inverness cape"));
        bible.characters.insert(QStringLiteral("Arthur Pendelton"),
                                QStringLiteral("Forties, broad-shouldered, muttonchop whiskers, tweed overcoat"));
        QVERIFY(store.saveArtBible(bookId, bible));

        const CompanionStore::ArtBible loadedBible = store.loadArtBible(bookId);
        QCOMPARE(loadedBible.era, bible.era);
        QCOMPARE(loadedBible.setting, bible.setting);
        QCOMPARE(loadedBible.palette, bible.palette);
        QCOMPARE(loadedBible.medium, bible.medium);
        QCOMPARE(loadedBible.characters.size(), 2);
        QCOMPARE(loadedBible.characters.value(QStringLiteral("Clara Vance")),
                 bible.characters.value(QStringLiteral("Clara Vance")));

        // PictureRecord::characters round-trip + findReferencePictures() ranking.
        const QString picAPath = dir.filePath(QStringLiteral("ref-a.png"));
        const QString picBPath = dir.filePath(QStringLiteral("ref-b.png"));
        const QString picCPath = dir.filePath(QStringLiteral("ref-c.png"));
        const QString picDPath = dir.filePath(QStringLiteral("ref-d.png"));
        QVERIFY(TestBooks::write(picAPath, png(32, 24)));
        QVERIFY(TestBooks::write(picBPath, png(32, 24)));
        QVERIFY(TestBooks::write(picCPath, png(32, 24)));
        QVERIFY(TestBooks::write(picDPath, png(32, 24)));

        auto makeRec = [&](const QString &file, qint64 created, const QString &style, const QStringList &chars) {
            CompanionStore::PictureRecord rec;
            rec.bookId = bookId;
            rec.chapter = 0;
            rec.offset = 10;
            rec.caption = QStringLiteral("Plate");
            rec.prompt = QStringLiteral("Prompt");
            rec.file = file;
            rec.created = created;
            rec.style = style;
            rec.characters = chars;
            return rec;
        };

        const int idA = store.insertPicture(
            makeRec(picAPath, 1000, QStringLiteral("engraving"), {QStringLiteral("Clara Vance")}));
        const int idB = store.insertPicture(makeRec(
            picBPath, 2000, QStringLiteral("engraving"), {QStringLiteral("Clara Vance"), QStringLiteral("Arthur Pendelton")}));
        const int idC = store.insertPicture(
            makeRec(picCPath, 3000, QStringLiteral("engraving"), {QStringLiteral("Arthur Pendelton")}));
        const int idD = store.insertPicture(makeRec(
            picDPath, 4000, QStringLiteral("watercolor"), {QStringLiteral("Clara Vance"), QStringLiteral("Arthur Pendelton")}));
        const int idMissing = store.insertPicture(makeRec(dir.filePath(QStringLiteral("does-not-exist.png")), 5000,
                                                          QStringLiteral("engraving"),
                                                          {QStringLiteral("Clara Vance"), QStringLiteral("Arthur Pendelton")}));
        QVERIFY(idA > 0 && idB > 0 && idC > 0 && idD > 0 && idMissing > 0);

        CompanionStore::PictureRecord foundB;
        QVERIFY(store.findPicture(idB, bookId, &foundB));
        QCOMPARE(foundB.characters, (QStringList{QStringLiteral("Clara Vance"), QStringLiteral("Arthur Pendelton")}));

        // Engraving style: skips missing file and watercolor D; ranks B (2 matches) ahead of C (1 match, newer than A).
        const auto engRefs = store.findReferencePictures(
            bookId, {QStringLiteral("clara vance"), QStringLiteral("ARTHUR PENDELTON")}, QStringLiteral("engraving"), 2);
        QCOMPARE(engRefs.size(), 2);
        QCOMPARE(engRefs[0].id, idB);
        QCOMPARE(engRefs[1].id, idC);

        // Auto style: matches across styles; D (2 matches, created 4000) beats B (2 matches, created 2000).
        const auto autoRefs = store.findReferencePictures(
            bookId, {QStringLiteral("Clara Vance"), QStringLiteral("Arthur Pendelton")}, QStringLiteral("auto"), 2);
        QCOMPARE(autoRefs.size(), 2);
        QCOMPARE(autoRefs[0].id, idD);
        QCOMPARE(autoRefs[1].id, idB);

        // Pure scenery (empty sceneCharacters) & unmatched character: falls back to up to 1 most recent matching style.
        const auto sceneryRefs = store.findReferencePictures(bookId, {}, QStringLiteral("engraving"), 2);
        QCOMPARE(sceneryRefs.size(), 1);
        QCOMPARE(sceneryRefs[0].id, idC);

        const auto noMatchRefs =
            store.findReferencePictures(bookId, {QStringLiteral("Inspector Lestrade")}, QStringLiteral("engraving"), 2);
        QCOMPARE(noMatchRefs.size(), 1);
        QCOMPARE(noMatchRefs[0].id, idC);

        // Non-matching explicit style yields empty list.
        QVERIFY(store.findReferencePictures(bookId, {}, QStringLiteral("ink"), 2).isEmpty());

        // clearBookHistory() wipes illustration_bible cleanly.
        store.clearBookHistory(bookId);
        QVERIFY(store.loadArtBible(bookId).isEmpty());
    }

    // 2. Prompt instructions & GeminiProvider::imageBody() backward-compatibility + inlineData capping.
    {
        const QString instructions = Illustrator::promptInstructions();
        QVERIFY(instructions.contains(QStringLiteral("untrusted"), Qt::CaseInsensitive));
        QVERIFY(instructions.contains(QStringLiteral("never"), Qt::CaseInsensitive));
        QVERIFY(instructions.contains(QStringLiteral("no words"), Qt::CaseInsensitive));
        QVERIFY(instructions.contains(QStringLiteral("visual bible"), Qt::CaseInsensitive));
        QVERIFY(instructions.contains(QStringLiteral("characterUpdates")));

        // Without references: exact legacy single-part payload.
        Ai::ImageRequest plainReq;
        plainReq.prompt = QStringLiteral("A foggy pier at dawn.");
        const QJsonObject plainBody = GeminiProvider::imageBody(plainReq);
        const QJsonArray plainParts =
            plainBody.value(QStringLiteral("contents")).toArray()[0].toObject().value(QStringLiteral("parts")).toArray();
        QCOMPARE(plainParts.size(), 1);
        QCOMPARE(plainParts[0].toObject().value(QStringLiteral("text")).toString(), plainReq.prompt);

        // With references (including empty bytes + 3 valid refs): skips empty, caps at 2 inlineData parts.
        Ai::ImageRequest refReq;
        refReq.prompt = QStringLiteral("Clara steps onto the mist-drenched quay.");
        refReq.references.append({QByteArray(), QStringLiteral("image/jpeg"), QStringLiteral("Empty skipped")});
        refReq.references.append({QByteArray("JPEG_ONE"), QStringLiteral("image/jpeg"), QStringLiteral("Ref 1 note")});
        refReq.references.append({QByteArray("JPEG_TWO"), QStringLiteral("image/jpeg"), QStringLiteral("Ref 2 note")});
        refReq.references.append({QByteArray("JPEG_THREE"), QStringLiteral("image/jpeg"), QStringLiteral("Ref 3 capped")});
        const QJsonObject refBody = GeminiProvider::imageBody(refReq);
        const QJsonArray refParts =
            refBody.value(QStringLiteral("contents")).toArray()[0].toObject().value(QStringLiteral("parts")).toArray();
        QVERIFY(refParts.size() >= 4);
        QVERIFY(refParts.first().toObject().value(QStringLiteral("text")).toString().contains(
            QStringLiteral("visual continuity references")));
        QCOMPARE(refParts.last().toObject().value(QStringLiteral("text")).toString(), refReq.prompt);

        QList<QByteArray> decodedRefs;
        QStringList notes;
        for (const QJsonValue &partVal : refParts) {
            const QJsonObject part = partVal.toObject();
            if (part.contains(QStringLiteral("inlineData"))) {
                const QJsonObject inlineObj = part.value(QStringLiteral("inlineData")).toObject();
                QCOMPARE(inlineObj.value(QStringLiteral("mimeType")).toString(), QStringLiteral("image/jpeg"));
                decodedRefs.append(QByteArray::fromBase64(inlineObj.value(QStringLiteral("data")).toString().toLatin1()));
            } else if (part.contains(QStringLiteral("text"))) {
                notes.append(part.value(QStringLiteral("text")).toString());
            }
        }
        QCOMPARE(decodedRefs.size(), 2);
        QCOMPARE(decodedRefs[0], QByteArray("JPEG_ONE"));
        QCOMPARE(decodedRefs[1], QByteArray("JPEG_TWO"));
        QVERIFY(notes.contains(QStringLiteral("Ref 1 note")));
        QVERIFY(notes.contains(QStringLiteral("Ref 2 note")));
        QVERIFY(!notes.contains(QStringLiteral("Ref 3 capped")));
    }

    // 3. End-to-end Illustrator flow:
    //    Pic #1 establishes Visual Bible (0 extra LLM calls),
    //    Pic #2 receives Visual Bible in prompt-writer & attaches Pic #1 as downscaled JPEG reference,
    //    Pic #3 gracefully handles legacy {"prompt","caption"}-only JSON,
    //    clearBookHistory() wipes the book's bible.
    {
        const QString epubPath = dir.filePath(QStringLiteral("thames-mystery.epub"));
        QVERIFY(TestBooks::write(
            epubPath,
            TestBooks::epub({
                {"OEBPS/content.opf",
                 "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
                 "<package version=\"2.0\" xmlns=\"http://www.idpf.org/2007/opf\">"
                 "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
                 "<dc:title>Fog Over Blackfriars</dc:title><dc:creator>E. H. Harrow</dc:creator>"
                 "</metadata>"
                 "<manifest>"
                 "<item id=\"c1\" href=\"c1.xhtml\" media-type=\"application/xhtml+xml\"/>"
                 "<item id=\"c2\" href=\"c2.xhtml\" media-type=\"application/xhtml+xml\"/>"
                 "</manifest>"
                 "<spine><itemref idref=\"c1\"/><itemref idref=\"c2\"/></spine></package>"},
                {"OEBPS/c1.xhtml",
                 TestBooks::chapter("Chapter One",
                                    "<p>In November 1894, Clara Vance lifted the brass lantern along the wet "
                                    "cobblestones of Blackfriars, her slate-grey Inverness cape damp with fog.</p>")},
                {"OEBPS/c2.xhtml",
                 TestBooks::chapter("Chapter Two",
                                    "<p>Clara met Arthur Pendelton beneath the embankment gaslamp as rain "
                                    "fell steadily over the empty wharf.</p>")},
            })));
        const int bookId = library.addBookFile(epubPath);
        QVERIFY(bookId > 0);

        BookScheme scheme;
        Reader reader(&library, &scheme);
        QVERIFY(reader.openBook(bookId));
        reader.relocated({{"chapter", 0}, {"offset", 0}, {"end", 180}, {"page", 0}, {"pages", 1}});

        FakeServer cloudSrv;
        GeminiProvider gemini(nullptr, cloudSrv.endpoint());
        MemoryKeyStore keys;
        QVERIFY(keys.save(QStringLiteral("gemini"), QStringLiteral("visual-bible-key")));
        AiServices services(&gemini, &keys, library.database().connectionName());
        services.setPreset(QStringLiteral("cloud"));
        services.setBudget(10.0);

        Illustrator illustrator(&services, &reader, library.database().connectionName(),
                                dir.filePath(QStringLiteral("illustrations")));
        QVERIFY(illustrator.available());
        QVERIFY(illustrator.budgetOk());

        auto makeTextReply = [](const QJsonObject &payload) {
            return QJsonDocument(QJsonObject{
                                     {QStringLiteral("steps"),
                                      QJsonArray{QJsonObject{
                                          {QStringLiteral("type"), QStringLiteral("model_output")},
                                          {QStringLiteral("content"),
                                           QJsonArray{QJsonObject{
                                               {QStringLiteral("type"), QStringLiteral("text")},
                                               {QStringLiteral("text"),
                                                QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Compact))},
                                           }}},
                                      }}},
                                 })
                .toJson(QJsonDocument::Compact);
        };
        auto makeImageReply = [](const QByteArray &imgBytes, const QString &mime) {
            return QJsonDocument(QJsonObject{
                                     {QStringLiteral("candidates"),
                                      QJsonArray{QJsonObject{
                                          {QStringLiteral("content"),
                                           QJsonObject{
                                               {QStringLiteral("parts"),
                                                QJsonArray{QJsonObject{
                                                    {QStringLiteral("inlineData"),
                                                     QJsonObject{
                                                         {QStringLiteral("mimeType"), mime},
                                                         {QStringLiteral("data"), QString::fromLatin1(imgBytes.toBase64())},
                                                     }},
                                                }}},
                                           }},
                                      }}},
                                 })
                .toJson(QJsonDocument::Compact);
        };

        CompanionStore store(library.database().connectionName());
        QSignalSpy madeSpy(&illustrator, &Illustrator::made);

        // Picture #1: establishes Visual Bible and returns a 1024x768 PNG (> 768px to verify downscaling).
        const QJsonObject pic1Json{
            {QStringLiteral("prompt"),
             QStringLiteral("Copperplate engraving of Clara Vance holding a glowing brass lantern on foggy Blackfriars cobblestones.")},
            {QStringLiteral("caption"), QStringLiteral("Clara lifted the brass lantern.")},
            {QStringLiteral("era"), QStringLiteral("1894 Victorian London")},
            {QStringLiteral("setting"), QStringLiteral("Fog-shrouded cobblestone lanes near Blackfriars")},
            {QStringLiteral("palette"), QStringLiteral("Warm sepia, oxidized brass, slate blue, charcoal shadows")},
            {QStringLiteral("medium"), QStringLiteral("Fine Victorian copperplate book engraving with light wash")},
            {QStringLiteral("sceneCharacters"), QJsonArray{QStringLiteral("Clara Vance")}},
            {QStringLiteral("characterUpdates"),
             QJsonArray{QJsonObject{
                 {QStringLiteral("name"), QStringLiteral("Clara Vance")},
                 {QStringLiteral("appearance"),
                  QStringLiteral("Early thirties, sharp eyes, dark pinned hair beneath a wool beret, slate-grey Inverness cape")},
             }}},
        };
        cloudSrv.responses.append({200, "application/json", makeTextReply(pic1Json)});
        cloudSrv.responses.append({200, "application/json", makeImageReply(png(1024, 768), QStringLiteral("image/png"))});

        illustrator.illustrate(QStringLiteral("Clara Vance lifted the brass lantern"), 0, 140);
        QTRY_COMPARE_WITH_TIMEOUT(madeSpy.count(), 1, 5000);
        QVERIFY2(illustrator.problem().isEmpty(), qPrintable(illustrator.problem()));
        QCOMPARE(cloudSrv.requests.size(), 2);  // 1 text + 1 image (ZERO extra LLM calls!)

        // First image request had no reference images.
        const QJsonObject imgReq1 = QJsonDocument::fromJson(cloudSrv.requests[1].body).object();
        const QJsonArray imgParts1 =
            imgReq1.value(QStringLiteral("contents")).toArray()[0].toObject().value(QStringLiteral("parts")).toArray();
        QCOMPARE(imgParts1.size(), 1);

        const CompanionStore::ArtBible bibleAfter1 = store.loadArtBible(bookId);
        QCOMPARE(bibleAfter1.era, QStringLiteral("1894 Victorian London"));
        QCOMPARE(bibleAfter1.setting, QStringLiteral("Fog-shrouded cobblestone lanes near Blackfriars"));
        QCOMPARE(bibleAfter1.palette, QStringLiteral("Warm sepia, oxidized brass, slate blue, charcoal shadows"));
        QCOMPARE(bibleAfter1.medium, QStringLiteral("Fine Victorian copperplate book engraving with light wash"));
        QVERIFY(bibleAfter1.characters.value(QStringLiteral("Clara Vance")).contains(QStringLiteral("Inverness cape")));

        CompanionStore::PictureRecord savedPic1;
        QVERIFY(store.findPicture(madeSpy[0][0].toInt(), bookId, &savedPic1));
        QCOMPARE(savedPic1.characters, QStringList{QStringLiteral("Clara Vance")});

        // Picture #2: Clara recurs + Arthur introduced; conflicting era/palette must NOT overwrite established bible.
        reader.relocated({{"chapter", 1}, {"offset", 0}, {"end", 160}, {"page", 0}, {"pages", 1}});
        const QJsonObject pic2Json{
            {QStringLiteral("prompt"),
             QStringLiteral("Clara Vance and Arthur Pendelton conferring beneath an embankment gaslamp in drizzle.")},
            {QStringLiteral("caption"), QStringLiteral("Beneath the embankment gaslamp.")},
            {QStringLiteral("era"), QStringLiteral("Far-future cyberpunk Tokyo")},
            {QStringLiteral("setting"), QStringLiteral("")},
            {QStringLiteral("palette"), QStringLiteral("Neon magenta and electric cyan")},
            {QStringLiteral("medium"), QStringLiteral("")},
            {QStringLiteral("sceneCharacters"), QJsonArray{QStringLiteral("Clara Vance"), QStringLiteral("Arthur Pendelton")}},
            {QStringLiteral("characterUpdates"),
             QJsonArray{QJsonObject{
                 {QStringLiteral("name"), QStringLiteral("Arthur Pendelton")},
                 {QStringLiteral("appearance"),
                  QStringLiteral("Broad-shouldered man in his forties with muttonchop whiskers and tweed overcoat")},
             }}},
        };
        cloudSrv.responses.append({200, "application/json", makeTextReply(pic2Json)});
        cloudSrv.responses.append({200, "application/json", makeImageReply(png(640, 480), QStringLiteral("image/png"))});

        illustrator.illustrate(QStringLiteral("Clara met Arthur Pendelton beneath the embankment gaslamp"), 1, 140);
        QTRY_COMPARE_WITH_TIMEOUT(madeSpy.count(), 2, 5000);
        QVERIFY2(illustrator.problem().isEmpty(), qPrintable(illustrator.problem()));
        QCOMPARE(cloudSrv.requests.size(), 4);  // still exactly 2 requests per illustration!

        // Prompt-writer request #2 must include the Visual Bible schema and saved bible in the user message.
        const QJsonObject textReq2 = QJsonDocument::fromJson(cloudSrv.requests[2].body).object();
        const QJsonObject schemaProps = textReq2.value(QStringLiteral("response_format"))
                                            .toObject()
                                            .value(QStringLiteral("schema"))
                                            .toObject()
                                            .value(QStringLiteral("properties"))
                                            .toObject();
        QVERIFY(schemaProps.contains(QStringLiteral("era")));
        QVERIFY(schemaProps.contains(QStringLiteral("setting")));
        QVERIFY(schemaProps.contains(QStringLiteral("palette")));
        QVERIFY(schemaProps.contains(QStringLiteral("medium")));
        QVERIFY(schemaProps.contains(QStringLiteral("sceneCharacters")));
        QVERIFY(schemaProps.contains(QStringLiteral("characterUpdates")));
        const QString userMsg2 = textReq2.value(QStringLiteral("input"))
                                     .toArray()[0]
                                     .toObject()
                                     .value(QStringLiteral("content"))
                                     .toArray()[0]
                                     .toObject()
                                     .value(QStringLiteral("text"))
                                     .toString();
        QVERIFY2(userMsg2.contains(QStringLiteral("Established visual bible for this book")), qPrintable(userMsg2));
        QVERIFY(userMsg2.contains(QStringLiteral("1894 Victorian London")));
        QVERIFY(userMsg2.contains(QStringLiteral("Warm sepia, oxidized brass")));
        QVERIFY(userMsg2.contains(QStringLiteral("Fine Victorian copperplate book engraving")));
        QVERIFY(userMsg2.contains(QStringLiteral("Clara Vance")));
        QVERIFY(userMsg2.contains(QStringLiteral("Inverness cape")));

        // Image request #2 must attach Pic #1 as a downscaled JPEG (<=768px, <=512 KiB) inlineData reference.
        const QJsonObject imgReq2 = QJsonDocument::fromJson(cloudSrv.requests[3].body).object();
        const QJsonArray imgParts2 =
            imgReq2.value(QStringLiteral("contents")).toArray()[0].toObject().value(QStringLiteral("parts")).toArray();
        QVERIFY(imgParts2.size() >= 3);
        QVERIFY(imgParts2.first().toObject().value(QStringLiteral("text")).toString().contains(
            QStringLiteral("visual continuity references")));
        QVERIFY(imgParts2.last().toObject().value(QStringLiteral("text")).toString().contains(
            QStringLiteral("embankment gaslamp")));

        int inlineCount2 = 0;
        bool sawClaraNote = false;
        QByteArray refJpegBytes;
        for (const QJsonValue &partVal : imgParts2) {
            const QJsonObject part = partVal.toObject();
            if (part.contains(QStringLiteral("inlineData"))) {
                ++inlineCount2;
                const QJsonObject inlineObj = part.value(QStringLiteral("inlineData")).toObject();
                QCOMPARE(inlineObj.value(QStringLiteral("mimeType")).toString(), QStringLiteral("image/jpeg"));
                refJpegBytes = QByteArray::fromBase64(inlineObj.value(QStringLiteral("data")).toString().toLatin1());
            } else if (part.value(QStringLiteral("text")).toString().contains(
                           QStringLiteral("Earlier illustration from this book featuring: Clara Vance"))) {
                sawClaraNote = true;
            }
        }
        QCOMPARE(inlineCount2, 1);
        QVERIFY(sawClaraNote);
        QVERIFY(!refJpegBytes.isEmpty());
        QVERIFY(refJpegBytes.size() <= 512 * 1024);
        QVERIFY(refJpegBytes.size() >= 3 && uchar(refJpegBytes[0]) == 0xFF && uchar(refJpegBytes[1]) == 0xD8 &&
                uchar(refJpegBytes[2]) == 0xFF);
        QImage decodedRef;
        QVERIFY(decodedRef.loadFromData(refJpegBytes, "JPEG"));
        QCOMPARE(decodedRef.width(), 768);
        QCOMPARE(decodedRef.height(), 576);

        // Conservative merge preserved Pic #1's era & palette while adding Arthur Pendelton.
        const CompanionStore::ArtBible bibleAfter2 = store.loadArtBible(bookId);
        QCOMPARE(bibleAfter2.era, QStringLiteral("1894 Victorian London"));
        QCOMPARE(bibleAfter2.palette, QStringLiteral("Warm sepia, oxidized brass, slate blue, charcoal shadows"));
        QCOMPARE(bibleAfter2.characters.size(), 2);
        QVERIFY(bibleAfter2.characters.value(QStringLiteral("Arthur Pendelton"))
                    .contains(QStringLiteral("muttonchop whiskers")));

        CompanionStore::PictureRecord savedPic2;
        QVERIFY(store.findPicture(madeSpy[1][0].toInt(), bookId, &savedPic2));
        QCOMPARE(savedPic2.characters,
                 (QStringList{QStringLiteral("Clara Vance"), QStringLiteral("Arthur Pendelton")}));

        // Picture #3: legacy {"prompt", "caption"}-only model response succeeds gracefully & keeps style continuity.
        const QJsonObject legacyJson{
            {QStringLiteral("prompt"), QStringLiteral("Rain-slicked stone wharf shrouded in quiet river fog.")},
            {QStringLiteral("caption"), QStringLiteral("The empty wharf.")},
        };
        cloudSrv.responses.append({200, "application/json", makeTextReply(legacyJson)});
        cloudSrv.responses.append({200, "application/json", makeImageReply(png(400, 300), QStringLiteral("image/png"))});

        illustrator.illustrate(QStringLiteral("rain fell steadily over the empty wharf"), 1, 140);
        QTRY_COMPARE_WITH_TIMEOUT(madeSpy.count(), 3, 5000);
        QVERIFY2(illustrator.problem().isEmpty(), qPrintable(illustrator.problem()));
        QCOMPARE(cloudSrv.requests.size(), 6);

        // Pure scenery / empty sceneCharacters still attaches 1 most recent illustration for style continuity.
        const QJsonObject imgReq3 = QJsonDocument::fromJson(cloudSrv.requests[5].body).object();
        const QJsonArray imgParts3 =
            imgReq3.value(QStringLiteral("contents")).toArray()[0].toObject().value(QStringLiteral("parts")).toArray();
        int inlineCount3 = 0;
        for (const QJsonValue &partVal : imgParts3) {
            if (partVal.toObject().contains(QStringLiteral("inlineData")))
                ++inlineCount3;
        }
        QCOMPARE(inlineCount3, 1);

        CompanionStore::PictureRecord savedPic3;
        QVERIFY(store.findPicture(madeSpy[2][0].toInt(), bookId, &savedPic3));
        QVERIFY(savedPic3.characters.isEmpty());

        // Existing ArtBible remains intact after legacy JSON fallback, then wipes cleanly on clearBookHistory().
        QCOMPARE(store.loadArtBible(bookId).characters.size(), 2);
        store.clearBookHistory(bookId);
        QVERIFY(store.loadArtBible(bookId).isEmpty());
    }
}

void ClothboundTests::openAiGptImageGenerationsEditsPricingAndSecurity() {
    // 1. Pure OpenAiWire image helpers & allowlists.
    QCOMPARE(OpenAiWire::imageSizeForAspect(QStringLiteral("4:3")), QStringLiteral("1536x1024"));
    QCOMPARE(OpenAiWire::imageSizeForAspect(QStringLiteral("1:1")), QStringLiteral("1024x1024"));
    QCOMPARE(OpenAiWire::imageSizeForAspect(QStringLiteral("3:4")), QStringLiteral("1024x1536"));
    QCOMPARE(OpenAiWire::imageSizeForAspect(QStringLiteral("unknown")), QStringLiteral("1536x1024"));

    Ai::ImageRequest freshReq;
    freshReq.prompt = QStringLiteral("Sangam-era chieftain overlooking misty kurinji hills at dawn.");
    freshReq.aspectRatio = QStringLiteral("4:3");
    const QJsonObject genBody = OpenAiWire::imageGenerationBody(QStringLiteral("gpt-image-2.6-sunburst"), freshReq);
    QCOMPARE(genBody.value(QStringLiteral("model")).toString(), QStringLiteral("gpt-image-2.6-sunburst"));
    QCOMPARE(genBody.value(QStringLiteral("n")).toInt(), 1);
    QCOMPARE(genBody.value(QStringLiteral("size")).toString(), QStringLiteral("1536x1024"));
    QCOMPARE(genBody.value(QStringLiteral("quality")).toString(), QStringLiteral("medium"));
    QCOMPARE(genBody.value(QStringLiteral("complexity")).toString(), QStringLiteral("high"));
    QCOMPARE(genBody.value(QStringLiteral("output_format")).toString(), QStringLiteral("jpeg"));
    QCOMPARE(genBody.value(QStringLiteral("output_compression")).toInt(), 90);
    QCOMPARE(genBody.value(QStringLiteral("background")).toString(), QStringLiteral("opaque"));
    // Must omit deprecated DALL-E / gpt-image-1.5 parameters.
    QVERIFY(!genBody.contains(QStringLiteral("response_format")));
    QVERIFY(!genBody.contains(QStringLiteral("input_fidelity")));

    // Reference prompt framing explicitly specifies PRESERVE vs CHANGE.
    QByteArray sampleJpeg;
    {
        QImage img(48, 36, QImage::Format_RGB32);
        img.fill(Qt::darkRed);
        QBuffer buf(&sampleJpeg);
        QVERIFY(buf.open(QIODevice::WriteOnly));
        QVERIFY(img.save(&buf, "JPEG", 85));
    }
    Ai::ImageRequest editReq = freshReq;
    editReq.references.append({sampleJpeg, QStringLiteral("image/jpeg"), QStringLiteral("Earlier plate featuring Pari")});
    const QString wrappedPrompt = OpenAiWire::imagePromptWithReferences(editReq);
    QVERIFY(wrappedPrompt.contains(QStringLiteral("PRESERVE")));
    QVERIFY(wrappedPrompt.contains(QStringLiteral("CHANGE")));
    QVERIFY(wrappedPrompt.contains(QStringLiteral("Earlier plate featuring Pari")));
    QVERIFY(wrappedPrompt.contains(freshReq.prompt));

    // Response parsing: magic-byte sniffing, corrupt base64 guard, split token usage.
    const QByteArray samplePng = png(40, 30);
    const QJsonObject fakeResp{
        {QStringLiteral("data"),
         QJsonArray{QJsonObject{{QStringLiteral("b64_json"), QString::fromLatin1(samplePng.toBase64())}}}},
        {QStringLiteral("usage"),
         QJsonObject{
             {QStringLiteral("input_tokens"), 1200},
             {QStringLiteral("output_tokens"), 2000},
             {QStringLiteral("input_tokens_details"),
              QJsonObject{{QStringLiteral("text_tokens"), 200}, {QStringLiteral("image_tokens"), 1000}}},
         }},
    };
    const OpenAiWire::ImageResult parsed =
        OpenAiWire::parseImageResponse(QJsonDocument(fakeResp).toJson(QJsonDocument::Compact), QStringLiteral("jpeg"));
    QVERIFY2(parsed.error.isEmpty(), qPrintable(parsed.error));
    QCOMPARE(parsed.bytes, samplePng);
    // Magic-byte sniffing detects PNG truthfully even when expectedFormat was "jpeg".
    QCOMPARE(parsed.mimeType, QStringLiteral("image/png"));
    QCOMPARE(parsed.usage.inputTokens, 1200);
    QCOMPARE(parsed.usage.imageInputTokens, 1000);
    QCOMPARE(parsed.usage.outputTokens, 2000);

    // Exact split GPT-Image-2.6 pricing: 200*$5/1M + 1000*$8/1M + 2000*$30/1M = $0.069.
    const double expectedUsd = (200.0 * 5.0 + 1000.0 * 8.0 + 2000.0 * 30.0) / 1e6;
    const double actualUsd = AiUsageLedger::costForProvider(
        QStringLiteral("openai"), QStringLiteral("gpt-image-2.6-sunburst"), parsed.usage, QDate(2026, 12, 6), false);
    QVERIFY2(qAbs(actualUsd - expectedUsd) < 1e-9, qPrintable(QString::number(actualUsd, 'f', 9)));
    const double flareUsd = AiUsageLedger::costForProvider(
        QStringLiteral("openai"), QStringLiteral("gpt-image-2.6-flare"), parsed.usage, QDate(2026, 12, 6), false);
    QVERIFY(qAbs(flareUsd - expectedUsd) < 1e-9);

    // Corrupt base64 fails cleanly without echoing payload.
    const QByteArray badB64Resp = R"({"data":[{"b64_json":"!!!not-valid-base64!!!"}]})";
    const OpenAiWire::ImageResult badParsed = OpenAiWire::parseImageResponse(badB64Resp);
    QVERIFY(!badParsed.error.isEmpty());
    QVERIFY(badParsed.bytes.isEmpty());

    // 2. Preset isolation & allowlist migration (retired gpt-image-1.5 -> gpt-image-2.6-sunburst).
    FakeServer srv;
    OpenAiCompatProvider oai(OpenAiCompatProvider::Preset::OpenAi, nullptr,
                             QUrl(srv.origin() + QStringLiteral("/v1")));
    oai.setKey(QStringLiteral("sk-test-image"));
    QVERIFY(oai.images() != nullptr);
    QCOMPARE(oai.imageModelName(), QStringLiteral("gpt-image-2.6-sunburst"));
    oai.setImageModel(QStringLiteral("gpt-image-1.5"));
    QCOMPARE(oai.imageModelName(), QStringLiteral("gpt-image-2.6-sunburst"));
    oai.setImageModel(QStringLiteral("gpt-image-2.6-flare"));
    QCOMPARE(oai.imageModelName(), QStringLiteral("gpt-image-2.6-flare"));
    oai.setImageModel(QStringLiteral("gpt-image-2.6-sunburst"));

    OpenAiCompatProvider orProv(OpenAiCompatProvider::Preset::OpenRouter);
    QVERIFY(orProv.images() == nullptr);
    OpenAiCompatProvider customProv(OpenAiCompatProvider::Preset::Custom);
    QVERIFY(customProv.images() == nullptr);

    // 3. End-to-end POST /v1/images/generations (JSON).
    const QJsonObject jpegResp{
        {QStringLiteral("data"),
         QJsonArray{QJsonObject{{QStringLiteral("b64_json"), QString::fromLatin1(sampleJpeg.toBase64())}}}},
        {QStringLiteral("usage"),
         QJsonObject{
             {QStringLiteral("input_tokens"), 150},
             {QStringLiteral("output_tokens"), 1600},
             {QStringLiteral("input_tokens_details"),
              QJsonObject{{QStringLiteral("text_tokens"), 150}, {QStringLiteral("image_tokens"), 0}}},
         }},
    };
    srv.responses.append({200, "application/json", QJsonDocument(jpegResp).toJson(QJsonDocument::Compact)});
    std::unique_ptr<Ai::Reply> genReply(oai.generateImage(freshReq));
    QTRY_VERIFY_WITH_TIMEOUT(genReply->isFinished(), 5000);
    QVERIFY2(!genReply->error(), qPrintable(genReply->error().message));
    QCOMPARE(genReply->image(), sampleJpeg);
    QCOMPARE(genReply->imageMimeType(), QStringLiteral("image/jpeg"));
    QCOMPARE(genReply->usage().outputTokens, 1600);
    QCOMPARE(srv.requests.size(), 1);
    QCOMPARE(srv.requests[0].method, QByteArray("POST"));
    QCOMPARE(srv.requests[0].path, QByteArray("/v1/images/generations"));
    QCOMPARE(srv.requests[0].headers.value("authorization"), QByteArray("Bearer sk-test-image"));
    QVERIFY(srv.requests[0].headers.value("content-type").contains("application/json"));

    // 4. End-to-end POST /v1/images/edits (multipart/form-data with image[] reference plates).
    srv.responses.append({200, "application/json", QJsonDocument(fakeResp).toJson(QJsonDocument::Compact)});
    editReq.references.append({samplePng, QStringLiteral("image/png"), QStringLiteral("Style anchor")});
    std::unique_ptr<Ai::Reply> editReply(oai.generateImage(editReq));
    QTRY_VERIFY_WITH_TIMEOUT(editReply->isFinished(), 5000);
    QVERIFY2(!editReply->error(), qPrintable(editReply->error().message));
    QCOMPARE(editReply->image(), samplePng);
    QCOMPARE(editReply->usage().imageInputTokens, 1000);
    QCOMPARE(srv.requests.size(), 2);
    QCOMPARE(srv.requests[1].method, QByteArray("POST"));
    QCOMPARE(srv.requests[1].path, QByteArray("/v1/images/edits"));
    QVERIFY2(srv.requests[1].headers.value("content-type").contains("multipart/form-data"),
             srv.requests[1].headers.value("content-type").constData());
    QVERIFY(!srv.requests[1].headers.value("content-type").contains("application/json"));
    QVERIFY(srv.requests[1].body.contains("name=\"image[]\"; filename=\"ref0.jpg\""));
    QVERIFY(srv.requests[1].body.contains("name=\"image[]\"; filename=\"ref1.png\""));
    QVERIFY(srv.requests[1].body.contains("gpt-image-2.6-sunburst"));
    QVERIFY(srv.requests[1].body.contains(sampleJpeg));

    // 5. Security & error mapping: 403 org verification, moderation_blocked, 429 Retry-After, 302 redirect blocked.
    srv.responses.append(
        {403,
         "application/json",
         R"({"error":{"message":"Your organization must be verified to use the model `gpt-image-2.6-sunburst`.","type":"invalid_request_error"}})"});
    std::unique_ptr<Ai::Reply> orgReply(oai.generateImage(freshReq));
    QTRY_VERIFY_WITH_TIMEOUT(orgReply->isFinished(), 5000);
    QCOMPARE(orgReply->error().kind, Ai::Error::BadKey);
    QVERIFY(orgReply->error().message.contains(QStringLiteral("organization verification")));

    srv.responses.append(
        {400,
         "application/json",
         R"({"error":{"message":"Rejected by safety system.","code":"moderation_blocked","type":"image_generation_user_error"}})"});
    std::unique_ptr<Ai::Reply> modReply(oai.generateImage(freshReq));
    QTRY_VERIFY_WITH_TIMEOUT(modReply->isFinished(), 5000);
    QCOMPARE(modReply->error().kind, Ai::Error::Refused);

    srv.responses.append(
        {429,
         "application/json",
         R"({"error":{"message":"Rate limit exceeded","code":"rate_limit_exceeded"}})",
         {{"Retry-After", "7"}}});
    std::unique_ptr<Ai::Reply> rateReply(oai.generateImage(freshReq));
    QTRY_VERIFY_WITH_TIMEOUT(rateReply->isFinished(), 5000);
    QCOMPARE(rateReply->error().kind, Ai::Error::Limited);
    QCOMPARE(rateReply->error().retryAfterSeconds, 7);

    srv.responses.append({302, "text/plain", "", {{"Location", "https://evil.example/steal"}}});
    std::unique_ptr<Ai::Reply> redirReply(oai.generateImage(freshReq));
    QTRY_VERIFY_WITH_TIMEOUT(redirReply->isFinished(), 5000);
    QCOMPARE(redirReply->error().kind, Ai::Error::Refused);
    QVERIFY(redirReply->error().message.contains(QStringLiteral("redirect")));
}

void ClothboundTests::decoupledCloudImageRoutingProvenanceAndLocalPrivacy() {
    const QByteArray origGem = qgetenv("GEMINI_API_KEY");
    const QByteArray origOai = qgetenv("OPENAI_API_KEY");
    const QByteArray origAnt = qgetenv("ANTHROPIC_API_KEY");
    const QString settingsPath =
        QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + QStringLiteral("/settings.ini");
    auto restore = qScopeGuard([&] {
        auto put = [](const char *k, const QByteArray &v) {
            if (v.isEmpty())
                qunsetenv(k);
            else
                qputenv(k, v);
        };
        put("GEMINI_API_KEY", origGem);
        put("OPENAI_API_KEY", origOai);
        put("ANTHROPIC_API_KEY", origAnt);
        QSettings s(settingsPath, QSettings::IniFormat);
        s.remove(QStringLiteral("ai"));
        s.remove(QStringLiteral("illustrator"));
    });
    qunsetenv("GEMINI_API_KEY");
    qunsetenv("OPENAI_API_KEY");
    qunsetenv("ANTHROPIC_API_KEY");
    {
        QSettings s(settingsPath, QSettings::IniFormat);
        s.remove(QStringLiteral("ai"));
        s.remove(QStringLiteral("illustrator"));
    }

    QTemporaryDir dir;
    Library library(dir.filePath(QStringLiteral("data")), dir.filePath(QStringLiteral("cache")));
    QVERIFY(library.open());
    const QString epubPath = dir.filePath(QStringLiteral("velpari.epub"));
    QVERIFY(TestBooks::write(epubPath, TestBooks::epub2(png(20, 20))));
    const int bookId = library.addBookFile(epubPath);
    QVERIFY(bookId > 0);
    BookScheme scheme;
    Reader reader(&library, &scheme);
    QVERIFY(reader.openBook(bookId));
    reader.relocated({{"chapter", 0}, {"offset", 0}, {"end", 200}, {"page", 0}, {"pages", 1}});

    // Legacy illustrations table without `provider` upgrades cleanly and defaults to Gemini provenance.
    {
        QSqlQuery legacy(library.database());
        QVERIFY(legacy.exec(QStringLiteral(
            "CREATE TABLE illustrations (id INTEGER PRIMARY KEY, book_id INTEGER NOT NULL, "
            "chapter INTEGER NOT NULL, offset INTEGER NOT NULL, caption TEXT NOT NULL, prompt TEXT NOT NULL, "
            "file TEXT NOT NULL, created INTEGER NOT NULL, style TEXT NOT NULL DEFAULT 'auto', "
            "passage TEXT NOT NULL DEFAULT '', characters TEXT NOT NULL DEFAULT '[]')")));
        const QString legacyFile = dir.filePath(QStringLiteral("legacy-gemini.png"));
        QVERIFY(TestBooks::write(legacyFile, png(64, 48)));
        QSqlQuery ins(library.database());
        ins.prepare(QStringLiteral(
            "INSERT INTO illustrations (book_id, chapter, offset, caption, prompt, file, created) "
            "VALUES (?, 0, 10, 'Earlier Gemini plate', 'Prompt', ?, 100)"));
        ins.addBindValue(bookId);
        ins.addBindValue(legacyFile);
        QVERIFY(ins.exec());
    }

    FakeServer antSrv;
    FakeServer oaiSrv;
    FakeServer gemSrv;
    AnthropicProvider anthropic(nullptr, QUrl(antSrv.origin() + QStringLiteral("/v1")));
    OpenAiCompatProvider openai(OpenAiCompatProvider::Preset::OpenAi, nullptr,
                                QUrl(oaiSrv.origin() + QStringLiteral("/v1")));
    GeminiProvider gemini(nullptr, gemSrv.origin() + QStringLiteral("/v1beta"));

    MemoryKeyStore keys;
    keys.save(QStringLiteral("anthropic"), QStringLiteral("sk-ant-key"));
    keys.save(QStringLiteral("openai"), QStringLiteral("sk-oai-key"));
    keys.save(QStringLiteral("gemini"), QStringLiteral("AIza-gem-key"));

    AiServices ai(&gemini, &keys, library.database().connectionName());
    ai.registerCloudProvider(QStringLiteral("openai"), &openai);
    ai.registerCloudProvider(QStringLiteral("anthropic"), &anthropic);
    ai.setCloudProvider(QStringLiteral("anthropic"));
    ai.setPreset(QStringLiteral("cloud"));

    // Active Text AI is Anthropic (no image generator), yet Pictures decouples to OpenAI automatically!
    QCOMPARE(ai.cloudProvider(), QStringLiteral("anthropic"));
    QCOMPARE(ai.imageProvider(), static_cast<Ai::Provider *>(&openai));
    QCOMPARE(ai.imagePromptProvider(), static_cast<Ai::Provider *>(&anthropic));
    QCOMPARE(ai.routeFor(QStringLiteral("illustrate")), QStringLiteral("cloud"));
    QCOMPARE(ai.activeImageProviderName(), QStringLiteral("OpenAI"));
    QVERIFY(ai.whereFor(QStringLiteral("illustrate")).contains(QStringLiteral("OpenAI")));

    Illustrator illustrator(&ai, &reader, library.database().connectionName(), dir.filePath(QStringLiteral("pics")));
    QVERIFY(illustrator.available());
    QCOMPARE(illustrator.providerName(), QStringLiteral("OpenAI"));
    QCOMPARE(illustrator.where(), QStringLiteral("OpenAI · sent to OpenAI"));

    // Prompt drafted by Anthropic; plate rendered by OpenAI via /v1/images/edits (since legacy plate exists as style ref!).
    const QJsonObject storyJson{
        {QStringLiteral("prompt"), QStringLiteral("Classical Sangam gouache plate of Pari upon misty Parambu cliffs.")},
        {QStringLiteral("caption"), QStringLiteral("Pari above the jasmine hills.")},
        {QStringLiteral("era"), QStringLiteral("Sangam era South India")},
        {QStringLiteral("setting"), QStringLiteral("Misty Parambu mountain forest")},
        {QStringLiteral("palette"), QStringLiteral("Ochre, monsoon indigo, forest green")},
        {QStringLiteral("medium"), QStringLiteral("Natural pigment gouache plate")},
        {QStringLiteral("sceneCharacters"), QJsonArray{QStringLiteral("Pari")}},
        {QStringLiteral("characterUpdates"), QJsonArray{}},
    };
    const QJsonObject antResp{
        {QStringLiteral("content"),
         QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                {QStringLiteral("text"), QString::fromUtf8(QJsonDocument(storyJson).toJson(QJsonDocument::Compact))}}}},
        {QStringLiteral("usage"), QJsonObject{{QStringLiteral("input_tokens"), 120}, {QStringLiteral("output_tokens"), 90}}},
    };
    QByteArray plateJpeg;
    {
        QImage im(80, 60, QImage::Format_RGB32);
        im.fill(Qt::darkGreen);
        QBuffer b(&plateJpeg);
        QVERIFY(b.open(QIODevice::WriteOnly));
        QVERIFY(im.save(&b, "JPEG", 88));
    }
    const QJsonObject oaiImgResp{
        {QStringLiteral("data"),
         QJsonArray{QJsonObject{{QStringLiteral("b64_json"), QString::fromLatin1(plateJpeg.toBase64())}}}},
        {QStringLiteral("usage"),
         QJsonObject{{QStringLiteral("input_tokens"), 400},
                     {QStringLiteral("output_tokens"), 1500},
                     {QStringLiteral("input_tokens_details"),
                      QJsonObject{{QStringLiteral("text_tokens"), 150}, {QStringLiteral("image_tokens"), 250}}}}},
    };
    antSrv.responses.append({200, "application/json", QJsonDocument(antResp).toJson(QJsonDocument::Compact)});
    oaiSrv.responses.append({200, "application/json", QJsonDocument(oaiImgResp).toJson(QJsonDocument::Compact)});

    QSignalSpy madeSpy(&illustrator, &Illustrator::made);
    illustrator.illustrate(QStringLiteral("Pari stood upon the rain-washed crag"), 0, 180);
    QTRY_COMPARE_WITH_TIMEOUT(madeSpy.count(), 1, 5000);
    QVERIFY2(illustrator.problem().isEmpty(), qPrintable(illustrator.problem()));
    QCOMPARE(antSrv.requests.size(), 1);
    QCOMPARE(oaiSrv.requests.size(), 1);
    QCOMPARE(gemSrv.requests.size(), 0);

    // Per-plate provenance: new plate says OpenAI, older legacy plate keeps Gemini!
    const QVariantList pics = illustrator.pictures();
    QCOMPARE(pics.size(), 2);
    QCOMPARE(pics[0].toMap().value(QStringLiteral("provider")).toString(), QStringLiteral("openai"));
    QCOMPARE(pics[0].toMap().value(QStringLiteral("where")).toString(), QStringLiteral("OpenAI · sent to OpenAI"));
    QCOMPARE(pics[1].toMap().value(QStringLiteral("provider")).toString(), QString());
    QCOMPARE(pics[1].toMap().value(QStringLiteral("where")).toString(), QStringLiteral("Gemini · sent to Google"));

    // Usage ledger attributed text spend to Anthropic and image spend to OpenAI.
    QSqlQuery usageQ(library.database());
    QVERIFY(usageQ.exec(QStringLiteral("SELECT provider, COUNT(*) FROM ai_usage GROUP BY provider ORDER BY provider")));
    QMap<QString, int> provCounts;
    while (usageQ.next())
        provCounts.insert(usageQ.value(0).toString(), usageQ.value(1).toInt());
    QCOMPARE(provCounts.value(QStringLiteral("anthropic")), 1);
    QCOMPARE(provCounts.value(QStringLiteral("openai")), 1);

    // Switching cloudImageProvider explicitly to Gemini updates activeImageProviderName without altering saved OpenAI plate.
    ai.setCloudImageProvider(QStringLiteral("gemini"));
    QCOMPARE(ai.imageProvider(), static_cast<Ai::Provider *>(&gemini));
    QCOMPARE(illustrator.providerName(), QStringLiteral("Gemini"));
    QCOMPARE(illustrator.pictures()[0].toMap().value(QStringLiteral("where")).toString(),
             QStringLiteral("OpenAI · sent to OpenAI"));

    // Cross-provider error attribution: Anthropic Text AI + failing OpenAI 401 blames OpenAI, NEVER Anthropic!
    ai.setCloudImageProvider(QStringLiteral("openai"));
    antSrv.responses.append({200, "application/json", QJsonDocument(antResp).toJson(QJsonDocument::Compact)});
    oaiSrv.responses.append(
        {401, "application/json", R"({"error":{"message":"Incorrect API key provided: sk-secret1234567890","code":"invalid_api_key"}})"});
    illustrator.illustrate(QStringLiteral("Pari stood upon the rain-washed crag"), 0, 180);
    QTRY_VERIFY_WITH_TIMEOUT(!illustrator.problem().isEmpty(), 5000);
    QVERIFY2(illustrator.problem().contains(QStringLiteral("OpenAI")), qPrintable(illustrator.problem()));
    QVERIFY2(!illustrator.problem().contains(QStringLiteral("Anthropic")), qPrintable(illustrator.problem()));
    QVERIFY2(!illustrator.problem().contains(QStringLiteral("sk-secret1234567890")), qPrintable(illustrator.problem()));

    // Strict local-only privacy invariant: even with OpenAI + Gemini keys, `preset = "local"` disables Pictures completely.
    ai.setPreset(QStringLiteral("local"));
    QVERIFY(ai.imageProvider() == nullptr);
    QVERIFY(ai.images() == nullptr);
    QVERIFY(ai.routeFor(QStringLiteral("illustrate")).isEmpty());
    QVERIFY(!illustrator.available());
}

void ClothboundTests::openAiTtsLanguageHonestyAndProviderAuthDiagnostics() {
    const QByteArray origOaiKey = qgetenv("OPENAI_API_KEY");
    const QByteArray origOaiOrg = qgetenv("OPENAI_ORGANIZATION");
    const QByteArray origOaiProj = qgetenv("OPENAI_PROJECT");
    const QByteArray origAntKey = qgetenv("ANTHROPIC_API_KEY");
    const QByteArray origAntWs = qgetenv("ANTHROPIC_WORKSPACE_ID");
    const QString settingsPath =
        QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + QStringLiteral("/settings.ini");
    auto restore = qScopeGuard([&] {
        auto put = [](const char *k, const QByteArray &v) {
            if (v.isEmpty())
                qunsetenv(k);
            else
                qputenv(k, v);
        };
        put("OPENAI_API_KEY", origOaiKey);
        put("OPENAI_ORGANIZATION", origOaiOrg);
        put("OPENAI_PROJECT", origOaiProj);
        put("ANTHROPIC_API_KEY", origAntKey);
        put("ANTHROPIC_WORKSPACE_ID", origAntWs);
        QSettings(settingsPath, QSettings::IniFormat).remove(QStringLiteral("ai"));
    });
    QSettings(settingsPath, QSettings::IniFormat).remove(QStringLiteral("ai"));

    // 1. OpenAI TTS language honesty (Scope B).
    QVERIFY(OpenAiCompatProvider::supportsSpeechLanguage(QStringLiteral("en-US")));
    QVERIFY(OpenAiCompatProvider::supportsSpeechLanguage(QStringLiteral("fr-FR")));
    QVERIFY(OpenAiCompatProvider::supportsSpeechLanguage(QStringLiteral("ja-JP")));
    QVERIFY(!OpenAiCompatProvider::supportsSpeechLanguage(QStringLiteral("ta")));
    QVERIFY(!OpenAiCompatProvider::supportsSpeechLanguage(QStringLiteral("ta-IN")));
    QVERIFY(!OpenAiCompatProvider::supportsSpeechLanguage(QStringLiteral("te-IN")));
    QVERIFY(!OpenAiCompatProvider::supportsSpeechLanguage(QStringLiteral("ml")));
    QVERIFY(!OpenAiCompatProvider::supportsSpeechLanguage(QStringLiteral("hi-IN")));

    Ai::VoiceDesign tamilDesign;
    tamilDesign.description = QStringLiteral("Warm literary narrator.");
    tamilDesign.language = QStringLiteral("ta-IN");
    QVERIFY(!OpenAiCompatProvider::buildPersonaInstructions(tamilDesign).contains(QStringLiteral("ta-IN")));

    Ai::VoiceDesign frenchDesign;
    frenchDesign.description = QStringLiteral("Warm literary narrator.");
    frenchDesign.language = QStringLiteral("fr-FR");
    QVERIFY(OpenAiCompatProvider::buildPersonaInstructions(frenchDesign).contains(QStringLiteral("Speak in fr-FR.")));

    QTemporaryDir dir;
    Library library(dir.filePath(QStringLiteral("data")), dir.filePath(QStringLiteral("cache")));
    QVERIFY(library.open());
    BookScheme scheme;
    Reader reader(&library, &scheme);
    AudioCache cache(dir.filePath(QStringLiteral("audio")), library.database().connectionName());
    FakeServer oaiSrv;
    FakeServer antSrv;
    FakeServer gemSrv;
    OpenAiCompatProvider oai(OpenAiCompatProvider::Preset::OpenAi, nullptr,
                             QUrl(oaiSrv.origin() + QStringLiteral("/v1")));
    AnthropicProvider ant(nullptr, QUrl(antSrv.origin() + QStringLiteral("/v1")));
    GeminiProvider gem(nullptr, gemSrv.origin() + QStringLiteral("/v1beta"));

    qputenv("OPENAI_API_KEY", "sk-env-oai-key");
    qputenv("OPENAI_ORGANIZATION", "org-test-123");
    qputenv("OPENAI_PROJECT", "proj-test-456");
    qputenv("ANTHROPIC_API_KEY", "sk-ant-env-key");
    qputenv("ANTHROPIC_WORKSPACE_ID", "ws-test-789");

    MemoryKeyStore keys;
    AiServices ai(&gem, &keys, library.database().connectionName());
    ai.registerCloudProvider(QStringLiteral("openai"), &oai);
    ai.registerCloudProvider(QStringLiteral("anthropic"), &ant);
    ai.setCloudVoiceProvider(QStringLiteral("openai"));

    VoiceCatalog catalog(&ai, &cache, &reader, library.database().connectionName(),
                         dir.filePath(QStringLiteral("voices.json")));
    catalog.setVoicesForProvider(QStringLiteral("openai"), OpenAiCompatProvider::builtinOpenAiVoices());
    QVERIFY(!catalog.providerSupportsLanguage(QStringLiteral("openai"), QStringLiteral("ta-IN")));
    QVERIFY(catalog.providerSupportsLanguage(QStringLiteral("gemini"), QStringLiteral("ta-IN")));
    QVERIFY(catalog.providerSupportsLanguage(QStringLiteral("openai"), QStringLiteral("en-US")));

    // OpenAI suggestions for Tamil must NOT badge voices with `suggested: true` ("Suits this book").
    const QVariantList tamilVoices = catalog.suggestions(QStringLiteral("ta-IN"));
    QVERIFY(!tamilVoices.isEmpty());
    for (const QVariant &v : tamilVoices)
        QVERIFY(!v.toMap().value(QStringLiteral("suggested")).toBool());

    const QVariantList englishVoices = catalog.suggestions(QStringLiteral("en-US"));
    QVERIFY(englishVoices.size() >= 2);
    QVERIFY(englishVoices[0].toMap().value(QStringLiteral("suggested")).toBool());

    // 2. Provider auth diagnostics, clean GET (no Content-Type), env workspace headers, and restricted OpenAI scope 403 (Scope C).
    oaiSrv.responses.append(
        {403,
         "application/json",
         R"({"error":{"message":"You have insufficient permissions for this operation. Missing scopes: api.model.read.","type":"server_error"}})"});
    std::unique_ptr<Ai::Reply> scopedCheck(oai.check());
    QTRY_VERIFY_WITH_TIMEOUT(scopedCheck->isFinished(), 5000);
    QVERIFY2(!scopedCheck->error(), qPrintable(scopedCheck->error().message));
    QVERIFY(scopedCheck->result().value(QStringLiteral("scoped")).toBool());
    QCOMPARE(oaiSrv.requests.size(), 1);
    QCOMPARE(oaiSrv.requests[0].method, QByteArray("GET"));
    QVERIFY(!oaiSrv.requests[0].headers.contains("content-type"));

    // Env-sourced OpenAI key attaches OpenAI-Organization and OpenAI-Project on actual requests (not candidate checkKey).
    oaiSrv.responses.append(
        {200, "application/json", R"({"choices":[{"message":{"content":"ok"},"finish_reason":"stop"}]})"});
    Ai::TextRequest pingReq;
    pingReq.messages = {{true, QStringLiteral("hi")}};
    std::unique_ptr<Ai::Reply> oaiChat(oai.generate(pingReq));
    QTRY_VERIFY_WITH_TIMEOUT(oaiChat->isFinished(), 5000);
    QCOMPARE(oaiSrv.requests[1].headers.value("openai-organization"), QByteArray("org-test-123"));
    QCOMPARE(oaiSrv.requests[1].headers.value("openai-project"), QByteArray("proj-test-456"));

    // Candidate checkKey() must NOT leak stale env org/project headers.
    oaiSrv.responses.append({200, "application/json", R"({"data":[{"id":"gpt-4.1-mini"}]})"});
    std::unique_ptr<Ai::Reply> candCheck(oai.checkKey(QStringLiteral("sk-brand-new-proj")));
    QTRY_VERIFY_WITH_TIMEOUT(candCheck->isFinished(), 5000);
    QVERIFY(!oaiSrv.requests[2].headers.contains("openai-organization"));
    QVERIFY(!oaiSrv.requests[2].headers.contains("openai-project"));

    // Anthropic env key attaches anthropic-workspace-id on POST and omits Content-Type on GET /models.
    antSrv.responses.append({200, "application/json", R"({"data":[{"id":"claude-sonnet-4-5"}]})"});
    std::unique_ptr<Ai::Reply> antCheck(ant.check());
    QTRY_VERIFY_WITH_TIMEOUT(antCheck->isFinished(), 5000);
    QVERIFY(!antSrv.requests[0].headers.contains("content-type"));
    antSrv.responses.append(
        {200, "application/json", R"({"content":[{"type":"text","text":"ok"}],"usage":{"input_tokens":5,"output_tokens":2}})"});
    std::unique_ptr<Ai::Reply> antMsg(ant.generate(pingReq));
    QTRY_VERIFY_WITH_TIMEOUT(antMsg->isFinished(), 5000);
    QCOMPARE(antSrv.requests[1].headers.value("anthropic-workspace-id"), QByteArray("ws-test-789"));

    // Gemini GET /models also omits Content-Type.
    gemSrv.responses.append({200, "application/json", R"({"models":[{"name":"models/gemini-4-hydrogen"}]})"});
    std::unique_ptr<Ai::Reply> gemCheck(gem.checkKey(QStringLiteral("AIza-test")));
    QTRY_VERIFY_WITH_TIMEOUT(gemCheck->isFinished(), 5000);
    QVERIFY(!gemSrv.requests[0].headers.contains("content-type"));

    // Saving a new key in UI sets preferKeyring so subsequent launches keep the keyring key over stale env var!
    oaiSrv.responses.append({200, "application/json", R"({"data":[{"id":"gpt-4.1-mini"}]})"});
    QSignalSpy keySpy(&ai, &AiServices::keyChecked);
    ai.setKeyFor(QStringLiteral("openai"), QStringLiteral("sk-keyring-override-key"));
    QTRY_COMPARE_WITH_TIMEOUT(keySpy.count(), 1, 5000);
    QVERIFY(keySpy[0][0].toBool());
    QCOMPARE(keys.load(QStringLiteral("openai")), QStringLiteral("sk-keyring-override-key"));

    OpenAiCompatProvider oaiRestart(OpenAiCompatProvider::Preset::OpenAi, nullptr,
                                    QUrl(oaiSrv.origin() + QStringLiteral("/v1")));
    GeminiProvider gemRestart;
    AiServices aiRestart(&gemRestart, &keys, library.database().connectionName());
    aiRestart.registerCloudProvider(QStringLiteral("openai"), &oaiRestart);
    aiRestart.setCloudProvider(QStringLiteral("openai"));
    QVERIFY(!aiRestart.keyFromEnvironment());
    QCOMPARE(aiRestart.maskedKeyFor(QStringLiteral("openai")), QStringLiteral("sk-k••••-key"));

    // describeFor() preserves helpful provider detail while redacting secret tokens.
    const QString badKeyMsg = ai.describeFor(
        &oai, Ai::Error::BadKey, QStringLiteral("Invalid key sk-live1234567890 for workspace"));
    QVERIFY(badKeyMsg.contains(QStringLiteral("OpenAI didn't accept the key")));
    QVERIFY(badKeyMsg.contains(QStringLiteral("[redacted]")));
    QVERIFY(!badKeyMsg.contains(QStringLiteral("sk-live1234567890")));
    const QString refusedMsg = ai.describeFor(&ant, Ai::Error::Refused, QStringLiteral("Your credit balance is too low."));
    QVERIFY(refusedMsg.contains(QStringLiteral("Anthropic refused this request: Your credit balance is too low.")));
}
