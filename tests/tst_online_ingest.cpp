#include "formats/epubbook.h"
#include "formats/ziparchive.h"
#include "library/library.h"
#include "online/articleextractor.h"
#include "online/epubwriter.h"
#include "online/urlguard.h"
#include "online/webimporter.h"
#include "testbooks.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHostAddress>
#include <QImage>
#include <QPointer>
#include <QScopeGuard>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QXmlStreamReader>
#include <memory>
#include <zlib.h>

namespace {
// Minimal valid 1x1 PNG image (67 bytes).
QByteArray samplePng() {
    static const QByteArray png = QByteArray::fromBase64(
        "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg==");
    return png;
}

// Local HTTP test server supporting custom status codes, extra headers (e.g. Location),
// and chunked/streaming oversized payloads without Content-Length.
class LocalHttpServer {
public:
    struct Reply {
        int status = 200;
        QByteArray contentType = "text/html; charset=utf-8";
        QList<QPair<QByteArray, QByteArray>> headers;
        QByteArray body;
        bool omitContentLength = false;
    };

    LocalHttpServer() {
        m_server.listen(QHostAddress::LocalHost);
        QPointer<QTcpServer> guard(&m_server);
        QObject::connect(&m_server, &QTcpServer::newConnection, &m_server, [this, guard] {
            while (QTcpSocket *socket = m_server.nextPendingConnection()) {
                auto buf = std::make_shared<QByteArray>();
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, guard, socket, buf] {
                    if (!guard)
                        return;
                    *buf += socket->readAll();
                    const qsizetype end = buf->indexOf("\r\n\r\n");
                    if (end < 0)
                        return;
                    const QList<QByteArray> lines = buf->left(end).split('\n');
                    const QList<QByteArray> first = lines.value(0).trimmed().split(' ');
                    const QByteArray path = first.value(1);
                    requestedPaths.append(path);
                    for (const QByteArray &line : lines.mid(1)) {
                        const qsizetype colon = line.indexOf(':');
                        if (colon > 0 && line.left(colon).trimmed().compare("host", Qt::CaseInsensitive) == 0)
                            requestedHosts.append(line.mid(colon + 1).trimmed());
                    }

                    Reply rep{404, "text/plain", {}, "Not Found", false};
                    if (routes.contains(path))
                        rep = routes.value(path);

                    QByteArray raw = "HTTP/1.1 " + QByteArray::number(rep.status) + " OK\r\n";
                    if (!rep.contentType.isEmpty())
                        raw += "Content-Type: " + rep.contentType + "\r\n";
                    bool hasTransferEncoding = false;
                    for (const auto &[k, v] : rep.headers) {
                        if (k.compare("Transfer-Encoding", Qt::CaseInsensitive) == 0)
                            hasTransferEncoding = true;
                        raw += k + ": " + v + "\r\n";
                    }
                    if (!rep.omitContentLength && !hasTransferEncoding)
                        raw += "Content-Length: " + QByteArray::number(rep.body.size()) + "\r\n";
                    raw += "Connection: close\r\n\r\n";
                    raw += rep.body;
                    socket->write(raw);
                    socket->disconnectFromHost();
                });
                QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
    }

    ~LocalHttpServer() { m_server.close(); }

    quint16 port() const { return m_server.serverPort(); }
    QString origin() const { return QStringLiteral("http://127.0.0.1:%1").arg(m_server.serverPort()); }

    QMap<QByteArray, Reply> routes;
    QList<QByteArray> requestedPaths;
    QList<QByteArray> requestedHosts;

private:
    QTcpServer m_server;
};

bool isWellFormedXml(const QByteArray &xmlBytes, QString *errOut = nullptr) {
    QXmlStreamReader reader(xmlBytes);
    while (!reader.atEnd())
        reader.readNext();
    if (reader.hasError()) {
        if (errOut)
            *errOut = reader.errorString();
        return false;
    }
    return true;
}
}  // namespace

class TestOnlineIngest : public QObject {
    Q_OBJECT

private slots:
    void urlGuardRejectsUnsafeSchemes();
    void urlGuardBlocksPrivateAddresses();
    void urlGuardAllowsLocalWhenEnabled();
    void epubWriterRoundTrip();
    void articleExtractorCleanAndSanitize();
    void articleExtractorScoresProseContainer();
    void webImporterParsingHelpers();
    void webImporterEndToEndArticleWithImage();
    void webImporterEndToEndDirectEpub();
    void webImporterEndToEndPdfWithRedirect();
    void webImporterEndToEndArxiv();
    void webImporterRejectsForbiddenRedirect();
    void webImporterRejectsExcessiveRedirects();
    void webImporterRejectsOversizedPayload();
    void urlGuardBlocksTrailingDotIpLiterals();
    void pinnedFetchPreventsDnsRebindingAndRedirectSsrf();
    void pinnedFetchHandlesChunkedAndGzip();
    void webImporterProtectsAgainstCanonicalUrlOverwrite();
    void svgSanitizationRejectsUnsafePayloads();
    void xmlDtdRejectedInArxivAtom();
    void articleExtractorDeepDomLinearMetrics();
    void arxivCollisionDisambiguationAndImageBatchLifetime();
    void urlGuardBlocksImdsUnconditionallyAndEnforcesIpv6Allowlist();
    void pinnedFetchDeferredStartNoLeakMultiMemberGzipAndHardening();
    void svgSanitizationAndEpubWriterHardening();
    void articleExtractorDeepNestingLinearAndXhtmlValidity();
};

void TestOnlineIngest::urlGuardRejectsUnsafeSchemes() {
    QString reason;
    const QStringList blocked = {
        QStringLiteral("file:///etc/passwd"),
        QStringLiteral("ftp://example.com/book.epub"),
        QStringLiteral("javascript:alert(1)"),
        QStringLiteral("data:text/html,<h1>hi</h1>"),
        QStringLiteral("clothbound://book/chapter.xhtml"),
        QStringLiteral("gopher://example.com/"),
        QStringLiteral(""),
        QStringLiteral("not-a-url"),
        QStringLiteral("http:///missing-host"),
    };

    for (const QString &raw : blocked) {
        QVERIFY2(!UrlGuard::isAllowedUrl(QUrl(raw), false, &reason), qPrintable(raw));
        QVERIFY2(!reason.isEmpty(), qPrintable(raw));
        QVERIFY2(!UrlGuard::isAllowedUrl(QUrl(raw), true, &reason), qPrintable(raw));
    }
}

void TestOnlineIngest::urlGuardBlocksPrivateAddresses() {
    // Direct QHostAddress checks
    const QStringList privateIps = {
        QStringLiteral("0.0.0.0"),
        QStringLiteral("10.0.0.1"),
        QStringLiteral("100.64.0.1"),
        QStringLiteral("100.127.255.254"),
        QStringLiteral("127.0.0.1"),
        QStringLiteral("127.255.255.254"),
        QStringLiteral("169.254.169.254"),
        QStringLiteral("172.16.0.1"),
        QStringLiteral("172.31.255.254"),
        QStringLiteral("192.168.1.1"),
        QStringLiteral("224.0.0.1"),
        QStringLiteral("255.255.255.255"),
        QStringLiteral("::"),
        QStringLiteral("::1"),
        QStringLiteral("fc00::1"),
        QStringLiteral("fd12:3456:789a::1"),
        QStringLiteral("fe80::1"),
        QStringLiteral("ff02::1"),
        QStringLiteral("::ffff:127.0.0.1"),
        QStringLiteral("::ffff:169.254.169.254"),
        QStringLiteral("::ffff:10.0.0.5"),
        QStringLiteral("::ffff:192.168.0.10"),
        QStringLiteral("::ffff:100.64.1.1"),
        QStringLiteral("64:ff9b::127.0.0.1"),
        QStringLiteral("2002:7f00:0001::1"),
    };
    for (const QString &ip : privateIps) {
        const QHostAddress addr(ip);
        QVERIFY2(!addr.isNull(), qPrintable(ip));
        QVERIFY2(UrlGuard::isPrivateHostAddress(addr), qPrintable(ip));
    }

    // Public IPs must NOT be classified as private
    const QStringList publicIps = {
        QStringLiteral("1.1.1.1"),
        QStringLiteral("8.8.8.8"),
        QStringLiteral("93.184.216.34"),
        QStringLiteral("2606:4700:4700::1111"),
        QStringLiteral("2001:4860:4860::8888"),
        QStringLiteral("::ffff:93.184.216.34"),
    };
    for (const QString &ip : publicIps) {
        const QHostAddress addr(ip);
        QVERIFY2(!addr.isNull(), qPrintable(ip));
        QVERIFY2(!UrlGuard::isPrivateHostAddress(addr), qPrintable(ip));
    }

    // URL-level blocks when allowLocalNetwork == false
    QString reason;
    const QStringList blockedUrls = {
        QStringLiteral("http://127.0.0.1/secret"),
        QStringLiteral("http://localhost/secret"),
        QStringLiteral("http://localhost./secret"),
        QStringLiteral("http://api.localhost/secret"),
        QStringLiteral("http://printer.local/status"),
        QStringLiteral("http://169.254.169.254/latest/meta-data/"),
        QStringLiteral("http://10.0.0.1/admin"),
        QStringLiteral("http://172.16.5.4/internal"),
        QStringLiteral("http://192.168.1.50/router"),
        QStringLiteral("http://100.64.0.10/cgnat"),
        QStringLiteral("http://0.0.0.0/"),
        QStringLiteral("http://[::1]/"),
        QStringLiteral("http://[fc00::1]/"),
        QStringLiteral("http://[fe80::1]/"),
        QStringLiteral("http://[::ffff:127.0.0.1]/"),
        QStringLiteral("http://[::ffff:169.254.169.254]/"),
        QStringLiteral("http://2130706433/"),      // decimal 127.0.0.1
        QStringLiteral("http://0x7f000001/"),      // hex 127.0.0.1
        QStringLiteral("http://0177.0.0.1/"),      // octal 127.0.0.1
        QStringLiteral("https://user:pass@example.com/book.epub"),
    };
    for (const QString &raw : blockedUrls) {
        QVERIFY2(!UrlGuard::isAllowedUrl(QUrl(raw), false, &reason), qPrintable(raw));
        QVERIFY2(!reason.isEmpty(), qPrintable(raw));
    }

    // Public URLs allowed
    QVERIFY(UrlGuard::isAllowedUrl(QUrl(QStringLiteral("https://example.com/essays/craft")), false, &reason));
    QVERIFY(UrlGuard::isAllowedUrl(QUrl(QStringLiteral("https://93.184.216.34/doc.pdf")), false, &reason));
    QVERIFY(UrlGuard::isAllowedUrl(QUrl(QStringLiteral("https://[2606:4700:4700::1111]/")), false, &reason));

    // validateResolvedHost rejects localhost even when resolving
    QVERIFY(!UrlGuard::validateResolvedHost(QUrl(QStringLiteral("http://localhost/")), false, &reason));
}

void TestOnlineIngest::urlGuardAllowsLocalWhenEnabled() {
    QString reason;
    QVERIFY(UrlGuard::isAllowedUrl(QUrl(QStringLiteral("http://127.0.0.1:8080/article")), true, &reason));
    QVERIFY(UrlGuard::isAllowedUrl(QUrl(QStringLiteral("http://localhost:9000/book.epub")), true, &reason));
    QVERIFY(UrlGuard::isAllowedUrl(QUrl(QStringLiteral("http://[::1]:8080/test")), true, &reason));
    QVERIFY(UrlGuard::isAllowedUrl(QUrl(QStringLiteral("http://user:pass@127.0.0.1:8080/opds")), true, &reason));
    QVERIFY(UrlGuard::validateResolvedHost(QUrl(QStringLiteral("http://127.0.0.1:8080/test")), true, &reason));
}

void TestOnlineIngest::epubWriterRoundTrip() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString outPath = dir.filePath(QStringLiteral("essay.epub"));

    EpubArticle article;
    article.title = QStringLiteral("On Calm Typography & Paper");
    article.author = QStringLiteral("Ada Lovelace");
    article.publisher = QStringLiteral("Analytical Journal");
    article.publishedDate = QStringLiteral("2026-04-12");
    article.language = QStringLiteral("en-GB");
    article.sourceUrl = QStringLiteral("https://example.com/essays/calm-typography");
    article.description = QStringLiteral("Why quiet margins make long-form reading enduring.");
    article.subjects = {QStringLiteral("Typography"), QStringLiteral("Design")};
    article.readingMinutes = 4;
    article.headings = {
        {QStringLiteral("sec-1"), QStringLiteral("Margins & Rhythm"), 2},
        {QStringLiteral("sec-2"), QStringLiteral("Optical Scale"), 2},
    };
    article.bodyXhtml = QStringLiteral(
        "<h2 id=\"sec-1\">Margins &amp; Rhythm</h2>\n"
        "<p>Reading online should feel like opening a clothbound volume.</p>\n"
        "<figure><img src=\"images/img-001.png\" alt=\"Specimen\"/><figcaption>Type specimen</figcaption></figure>\n"
        "<h2 id=\"sec-2\">Optical Scale</h2>\n"
        "<blockquote><p>Good typography is invisible.</p></blockquote>\n");
    article.images = {{QStringLiteral("images/img-001.png"), QStringLiteral("image/png"), samplePng()}};

    QString err;
    QVERIFY2(EpubWriter::writeArticle(outPath, article, &err), qPrintable(err));

    // Verify EPUB OCF 3.3 byte-level ZIP layout: mimetype first, stored (method 0), 0 extra bytes.
    QFile rawFile(outPath);
    QVERIFY(rawFile.open(QIODevice::ReadOnly));
    const QByteArray raw = rawFile.readAll();
    QVERIFY(raw.size() > 60);
    QCOMPARE(raw.left(4), QByteArray("PK\x03\x04", 4));
    const quint16 method = quint16(quint8(raw[8]) | (quint8(raw[9]) << 8));
    const quint16 nameLen = quint16(quint8(raw[26]) | (quint8(raw[27]) << 8));
    const quint16 extraLen = quint16(quint8(raw[28]) | (quint8(raw[29]) << 8));
    QCOMPARE(method, quint16(0));
    QCOMPARE(nameLen, quint16(8));
    QCOMPARE(extraLen, quint16(0));
    QCOMPARE(raw.mid(30, 8), QByteArrayLiteral("mimetype"));
    QCOMPARE(raw.mid(38, 20), QByteArrayLiteral("application/epub+zip"));

    // Verify ZipArchive parsing
    ZipArchive zip(outPath);
    QVERIFY2(zip.open(), qPrintable(zip.errorString()));
    QCOMPARE(zip.names().first(), QStringLiteral("mimetype"));
    QCOMPARE(zip.read(QStringLiteral("mimetype")), QByteArrayLiteral("application/epub+zip"));

    const QByteArray opfBytes = zip.read(QStringLiteral("OEBPS/content.opf"));
    QVERIFY(opfBytes.contains("<dc:source>https://example.com/essays/calm-typography</dc:source>"));
    QVERIFY(opfBytes.contains("dcterms:modified"));
    QString xmlErr;
    QVERIFY2(isWellFormedXml(opfBytes, &xmlErr), qPrintable(xmlErr));
    QVERIFY2(isWellFormedXml(zip.read(QStringLiteral("OEBPS/nav.xhtml")), &xmlErr), qPrintable(xmlErr));
    QVERIFY2(isWellFormedXml(zip.read(QStringLiteral("OEBPS/toc.ncx")), &xmlErr), qPrintable(xmlErr));
    QVERIFY2(isWellFormedXml(zip.read(QStringLiteral("OEBPS/article.xhtml")), &xmlErr), qPrintable(xmlErr));
    QVERIFY2(isWellFormedXml(zip.read(QStringLiteral("OEBPS/cover.svg")), &xmlErr), qPrintable(xmlErr));

    // Verify full round-trip through Clothbound's EpubBook
    EpubBook book(outPath);
    QVERIFY2(book.open(), qPrintable(book.errorString()));
    QVERIFY(book.errorString().isEmpty());
    QCOMPARE(book.version(), QStringLiteral("3.0"));
    QCOMPARE(book.metadata().title, QStringLiteral("On Calm Typography & Paper"));
    QCOMPARE(book.metadata().authors, QStringList{QStringLiteral("Ada Lovelace")});
    QCOMPARE(book.metadata().publisher, QStringLiteral("Analytical Journal"));
    QCOMPARE(book.metadata().date, QStringLiteral("2026-04-12"));
    QCOMPARE(book.metadata().language, QStringLiteral("en-GB"));
    QCOMPARE(book.metadata().description, QStringLiteral("Why quiet margins make long-form reading enduring."));
    QVERIFY(book.metadata().subjects.contains(QStringLiteral("Clothbound Article")));
    QVERIFY(book.metadata().subjects.contains(QStringLiteral("Typography")));
    QVERIFY(book.metadata().subjects.contains(QStringLiteral("Design")));

    QCOMPARE(book.spine().size(), 1);
    QCOMPARE(book.spine().first().path, QStringLiteral("OEBPS/article.xhtml"));
    QCOMPARE(book.toc().size(), 3);
    QCOMPARE(book.toc()[0].title, QStringLiteral("On Calm Typography & Paper"));
    QCOMPARE(book.toc()[1].title, QStringLiteral("Margins & Rhythm"));
    QCOMPARE(book.toc()[1].fragment, QStringLiteral("sec-1"));
    QCOMPARE(book.toc()[2].title, QStringLiteral("Optical Scale"));
    QCOMPARE(book.toc()[2].fragment, QStringLiteral("sec-2"));

    QCOMPARE(book.coverPath(), QStringLiteral("OEBPS/cover.svg"));
    QString coverType;
    const QByteArray coverBytes = book.coverImage(&coverType);
    QCOMPARE(coverType, QStringLiteral("image/svg+xml"));
    QVERIFY(coverBytes.contains("<svg"));

    QString imgType;
    const QByteArray imgBytes = book.resource(QStringLiteral("OEBPS/images/img-001.png"), &imgType);
    QCOMPARE(imgType, QStringLiteral("image/png"));
    QCOMPARE(imgBytes, samplePng());

    const QString text = book.chapterText(0);
    QVERIFY(text.contains(QStringLiteral("clothbound volume")));
    QVERIFY(text.contains(QStringLiteral("Good typography is invisible.")));
}

void TestOnlineIngest::articleExtractorCleanAndSanitize() {
    const QByteArray html = R"HTML(<!doctype html>
<html lang="en-US">
<head>
  <meta charset="utf-8">
  <title>The Architecture of Calm Reading | Quiet Press</title>
  <meta property="og:title" content="The Architecture of Calm Reading | Quiet Press">
  <meta property="og:site_name" content="Quiet Press">
  <meta property="article:published_time" content="2026-02-19T09:30:00Z">
  <meta name="description" content="Designing distraction-free reading tools.">
  <meta property="og:image" content="/assets/lead.jpg">
  <link rel="canonical" href="https://quietpress.example/essays/calm-reading">
  <script type="application/ld+json">
  {
    "@context": "https://schema.org",
    "@type": "Article",
    "headline": "The Architecture of Calm Reading",
    "author": { "@type": "Person", "name": "Grace Hopper" }
  }
  </script>
  <style>.hero { color: red; }</style>
</head>
<body>
  <nav class="top-nav"><h1>Quiet Press Logo</h1><a href="/home">Home</a><a href="/about">About</a></nav>
  <div class="cookie-banner">We use cookies to track everything. <button>Accept</button></div>
  <div class="layout">
    <aside class="sidebar"><h3>Trending</h3><p>Click here for 10 tricks.</p></aside>
    <article class="essay-body">
      <h1>The Architecture of Calm Reading</h1>
      <p onclick="alert('xss')" onmouseover="evil()">Reading deeply requires silence, steady margins, and typography that gets out of the way of thought. Every ornament removed returns attention to the sentence.</p>
      <h2 id="orig-sec">Why Offline Matters</h2>
      <p>Links rot and pages shift, yet an <a href="/guides/epub" onclick="track()">EPUB archive</a> preserves the essay intact, whereas <a href="javascript:alert(1)">unsafe scripts</a> must never survive sanitization.</p>
      <figure>
        <img src="../media/diagram.png" alt="Reading flow &amp; margins" onerror="steal()"/>
        <figcaption>Figure 1: Reading flow.</figcaption>
      </figure>
      <img src="https://tracker.example/1x1.gif" width="1" height="1" alt=""/>
      <img src="data:image/svg+xml,<svg onload=alert(1)></svg>" alt="bad"/>
      <blockquote><p>Simplicity is prerequisite for reliability.</p></blockquote>
      <pre><code>if (a &lt; b &amp;&amp; b &gt; 0) { return a; }</code></pre>
      <div class="share-bar"><a href="https://social.example/share">Share on Social</a></div>
      <div id="comments" class="comment-section"><p>First! Great post!</p></div>
    </article>
  </div>
  <footer>Copyright 2026 Quiet Press</footer>
  <script>window.pwned = true;</script>
</body>
</html>)HTML";

    const QUrl pageUrl(QStringLiteral("https://quietpress.example/essays/calm-reading?ref=hn"));
    const ExtractedArticle art = ArticleExtractor::extract(html, pageUrl);

    QCOMPARE(art.title, QStringLiteral("The Architecture of Calm Reading"));
    QCOMPARE(art.author, QStringLiteral("Grace Hopper"));
    QCOMPARE(art.siteName, QStringLiteral("Quiet Press"));
    QCOMPARE(art.publishedDate, QStringLiteral("2026-02-19T09:30:00Z"));
    QCOMPARE(art.description, QStringLiteral("Designing distraction-free reading tools."));
    QCOMPARE(art.canonicalUrl, QUrl(QStringLiteral("https://quietpress.example/essays/calm-reading")));
    QCOMPARE(art.language, QStringLiteral("en-US"));
    QCOMPARE(art.leadImageUrl, QUrl(QStringLiteral("https://quietpress.example/assets/lead.jpg")));
    QVERIFY(art.wordCount >= 40);
    QCOMPARE(art.readingMinutes, 1);

    // Non-content stripped
    QVERIFY(!art.bodyXhtml.contains(QStringLiteral("We use cookies")));
    QVERIFY(!art.bodyXhtml.contains(QStringLiteral("Trending")));
    QVERIFY(!art.bodyXhtml.contains(QStringLiteral("Share on Social")));
    QVERIFY(!art.bodyXhtml.contains(QStringLiteral("First! Great post!")));
    QVERIFY(!art.bodyXhtml.contains(QStringLiteral("Copyright 2026")));
    QVERIFY(!art.bodyXhtml.contains(QStringLiteral("window.pwned")));
    QVERIFY(!art.bodyXhtml.contains(QStringLiteral("onclick")));
    QVERIFY(!art.bodyXhtml.contains(QStringLiteral("onmouseover")));
    QVERIFY(!art.bodyXhtml.contains(QStringLiteral("onerror")));
    QVERIFY(!art.bodyXhtml.contains(QStringLiteral("javascript:")));
    QVERIFY(!art.bodyXhtml.contains(QStringLiteral("data:image")));
    QVERIFY(!art.bodyXhtml.contains(QStringLiteral("1x1.gif")));

    // Real article content preserved & links/images resolved
    QVERIFY(art.bodyXhtml.contains(QStringLiteral("https://quietpress.example/guides/epub")));
    QVERIFY(art.bodyXhtml.contains(QStringLiteral("unsafe scripts")));
    QVERIFY(art.bodyXhtml.contains(QStringLiteral("<blockquote>")));
    QVERIFY(art.bodyXhtml.contains(QStringLiteral("<pre><code>")));
    QVERIFY(art.bodyXhtml.contains(QStringLiteral("images/img-001.png")));

    QCOMPARE(art.images.size(), 1);
    QCOMPARE(art.images.first().sourceUrl, QUrl(QStringLiteral("https://quietpress.example/media/diagram.png")));
    QCOMPARE(art.images.first().localPath, QStringLiteral("images/img-001.png"));

    QCOMPARE(art.headings.size(), 1);
    QCOMPARE(art.headings.first().title, QStringLiteral("Why Offline Matters"));
    QCOMPARE(art.headings.first().id, QStringLiteral("sec-1"));

    // Strictly well-formed XML
    QString xmlErr;
    const QByteArray wrapped = ("<root>" + art.bodyXhtml + "</root>").toUtf8();
    QVERIFY2(isWellFormedXml(wrapped, &xmlErr), qPrintable(xmlErr + "\n" + art.bodyXhtml));

    // finalizeImages rewrites bundled images and drops missing ones cleanly
    const QString rewritten = ArticleExtractor::finalizeImages(
        art.bodyXhtml, {{QStringLiteral("images/img-001.png"), QStringLiteral("images/img-001.webp")}});
    QVERIFY(rewritten.contains(QStringLiteral("images/img-001.webp")));
    const QString dropped = ArticleExtractor::finalizeImages(art.bodyXhtml, {});
    QVERIFY(!dropped.contains(QStringLiteral("<img")));
    QVERIFY(!dropped.contains(QStringLiteral("<figure>")));
    QVERIFY2(isWellFormedXml(("<root>" + dropped + "</root>").toUtf8(), &xmlErr), qPrintable(xmlErr));
}

void TestOnlineIngest::articleExtractorScoresProseContainer() {
    // No <article> or <main> tag: scoring must select the dense prose div over a link-heavy menu div.
    const QByteArray html = R"HTML(<!doctype html>
<html><head><title>Long-Form Craft - Field Notes</title></head>
<body>
  <div class="links-directory">
    <p><a href="/1">Link One</a> <a href="/2">Link Two</a> <a href="/3">Link Three</a> <a href="/4">Link Four</a></p>
    <p><a href="/5">Link Five</a> <a href="/6">Link Six</a> <a href="/7">Link Seven</a> <a href="/8">Link Eight</a></p>
    <p><a href="/9">Link Nine</a> <a href="/10">Link Ten</a> <a href="/11">Link Eleven</a> <a href="/12">Link Twelve</a></p>
  </div>
  <div class="post-content">
    <p>Good tools reward quiet persistence, careful measurement, and honest materials that age gracefully with daily use.</p>
    <p>When a reader opens a long essay, the page should settle immediately into an unhurried rhythm of line length, spacing, and contrast.</p>
    <p>By stripping away banners, popups, and link farms, the original voice of the writer returns to center stage.</p>
  </div>
</body></html>)HTML";

    const ExtractedArticle art = ArticleExtractor::extract(html, QUrl(QStringLiteral("https://fieldnotes.example/craft")));
    QCOMPARE(art.title, QStringLiteral("Long-Form Craft"));
    QVERIFY(art.bodyXhtml.contains(QStringLiteral("quiet persistence")));
    QVERIFY(art.bodyXhtml.contains(QStringLiteral("unhurried rhythm")));
    QVERIFY(!art.bodyXhtml.contains(QStringLiteral("Link Eleven")));
}

void TestOnlineIngest::webImporterParsingHelpers() {
    // arXiv ID parsing
    QCOMPARE(WebImporter::parseArxivId(QStringLiteral("https://arxiv.org/abs/2301.07041v2")),
             QStringLiteral("2301.07041v2"));
    QCOMPARE(WebImporter::parseArxivId(QStringLiteral("https://arxiv.org/pdf/2301.07041.pdf")),
             QStringLiteral("2301.07041"));
    QCOMPARE(WebImporter::parseArxivId(QStringLiteral("https://arxiv.org/html/2301.07041")),
             QStringLiteral("2301.07041"));
    QCOMPARE(WebImporter::parseArxivId(QStringLiteral("arxiv:2301.07041")), QStringLiteral("2301.07041"));
    QCOMPARE(WebImporter::parseArxivId(QStringLiteral("arXiv:hep-th/9901001")), QStringLiteral("hep-th/9901001"));
    QCOMPARE(WebImporter::parseArxivId(QStringLiteral("https://arxiv.org/abs/hep-th/9901001")),
             QStringLiteral("hep-th/9901001"));
    QCOMPARE(WebImporter::parseArxivId(QStringLiteral("https://arxiv.org/abs/math.GT/0309136v1")),
             QStringLiteral("math.GT/0309136v1"));
    // Popular arXiv mirrors & viewers (alphaXiv, Hugging Face Papers, ar5iv, papers.cool)
    QCOMPARE(WebImporter::parseArxivId(QStringLiteral("https://www.alphaxiv.org/pdf/2609.15818")),
             QStringLiteral("2609.15818"));
    QCOMPARE(WebImporter::parseArxivId(QStringLiteral("https://alphaxiv.org/overview/2609.15818v1")),
             QStringLiteral("2609.15818v1"));
    QCOMPARE(WebImporter::parseArxivId(QStringLiteral("https://huggingface.co/papers/2609.15818")),
             QStringLiteral("2609.15818"));
    QCOMPARE(WebImporter::parseArxivId(QStringLiteral("https://ar5iv.org/html/2301.07041")),
             QStringLiteral("2301.07041"));
    QCOMPARE(WebImporter::detectUrlKind(QStringLiteral("https://www.alphaxiv.org/pdf/2609.15818")),
             QStringLiteral("arxiv"));
    QVERIFY(WebImporter::parseArxivId(QStringLiteral("https://example.com/abs/2301.07041")).isEmpty());
    QVERIFY(WebImporter::parseArxivId(QStringLiteral("not an arxiv id")).isEmpty());

    // Highwire / Google Scholar citation_* HTML meta tag parsing
    const QByteArray citeHtml =
        R"HTML(<head><meta name="citation_title" content="Atria Dawn: Agentic Research" />
<meta name="citation_author" content="Guo, Honglin" />
<meta name="citation_date" content="2026/09/14" />
<meta name="citation_pdf_url" content="https://arxiv.org/pdf/2609.15818" />
<meta name="citation_arxiv_id" content="2609.15818" />
<meta name="citation_abstract" content="A study of agentic workflows." /></head>)HTML";
    const QVariantMap citeMeta = WebImporter::parseCitationMetaHtml(citeHtml);
    QCOMPARE(citeMeta.value(QStringLiteral("title")).toString(), QStringLiteral("Atria Dawn: Agentic Research"));
    QCOMPARE(citeMeta.value(QStringLiteral("firstAuthor")).toString(), QStringLiteral("Honglin Guo"));
    QCOMPARE(citeMeta.value(QStringLiteral("year")).toInt(), 2026);
    QCOMPARE(citeMeta.value(QStringLiteral("arxivId")).toString(), QStringLiteral("2609.15818"));
    QCOMPARE(citeMeta.value(QStringLiteral("pdfUrl")).toString(), QStringLiteral("https://arxiv.org/pdf/2609.15818"));

    // URL kind detection
    QCOMPARE(WebImporter::detectUrlKind(QStringLiteral("https://arxiv.org/abs/2301.07041")), QStringLiteral("arxiv"));
    QCOMPARE(WebImporter::detectUrlKind(QStringLiteral("arxiv:2301.07041v2")), QStringLiteral("arxiv"));
    QCOMPARE(WebImporter::detectUrlKind(QStringLiteral("https://example.org/books/odyssey.epub")),
             QStringLiteral("epub"));
    QCOMPARE(WebImporter::detectUrlKind(QStringLiteral("https://example.org/papers/report.PDF?dl=1")),
             QStringLiteral("pdf"));
    QCOMPARE(WebImporter::detectUrlKind(QStringLiteral("https://example.org/essays/reading")),
             QStringLiteral("article"));
    QCOMPARE(WebImporter::detectUrlKind(QStringLiteral("file:///tmp/a.epub")), QString());
    QCOMPARE(WebImporter::detectUrlKind(QStringLiteral("ftp://example.org/a.pdf")), QString());
    QCOMPARE(WebImporter::detectUrlKind(QStringLiteral("javascript:alert(1)")), QString());
    QCOMPARE(WebImporter::detectUrlKind(QStringLiteral("plain text")), QString());

    // arXiv Atom XML parsing
    const QByteArray atomXml = R"XML(<?xml version="1.0" encoding="UTF-8"?>
<feed xmlns="http://www.w3.org/2005/Atom">
  <entry>
    <id>http://arxiv.org/abs/2301.07041v2</id>
    <updated>2023-02-01T12:00:00Z</updated>
    <published>2023-01-17T18:00:00Z</published>
    <title>Calm Typography
      in Digital Systems</title>
    <summary>  We investigate long-form digital reading comfort
      across high-DPI displays.  </summary>
    <author><name>Ada Lovelace</name></author>
    <author><name>Charles Babbage</name></author>
    <link href="http://arxiv.org/abs/2301.07041v2" rel="alternate" type="text/html"/>
    <link title="pdf" href="http://arxiv.org/pdf/2301.07041v2" rel="related" type="application/pdf"/>
    <category term="cs.HC" scheme="http://arxiv.org/schemas/atom"/>
  </entry>
</feed>)XML";

    const QVariantMap meta = WebImporter::parseArxivAtom(atomXml);
    QCOMPARE(meta.value(QStringLiteral("title")).toString(), QStringLiteral("Calm Typography in Digital Systems"));
    QCOMPARE(meta.value(QStringLiteral("firstAuthor")).toString(), QStringLiteral("Ada Lovelace"));
    QCOMPARE(meta.value(QStringLiteral("authors")).toStringList(),
             (QStringList{QStringLiteral("Ada Lovelace"), QStringLiteral("Charles Babbage")}));
    QCOMPARE(meta.value(QStringLiteral("abstract")).toString(),
             QStringLiteral("We investigate long-form digital reading comfort across high-DPI displays."));
    QCOMPARE(meta.value(QStringLiteral("year")).toInt(), 2023);
    QCOMPARE(meta.value(QStringLiteral("categories")).toStringList(), QStringList{QStringLiteral("cs.HC")});
    QVERIFY(WebImporter::parseArxivAtom(QByteArrayLiteral("<not-xml")).isEmpty());
}

void TestOnlineIngest::webImporterEndToEndArticleWithImage() {
    LocalHttpServer server;
    const QString origin = server.origin();
    const QByteArray articleHtml =
        QByteArrayLiteral(
            "<!doctype html><html lang=\"en\"><head>"
            "<meta property=\"og:title\" content=\"Notes on Bookbinding\">"
            "<meta name=\"author\" content=\"William Morris\">"
            "<meta property=\"og:site_name\" content=\"Kelmscott Notes\">"
            "<link rel=\"canonical\" href=\"") +
        origin.toUtf8() +
        QByteArrayLiteral(
            "/essays/bookbinding\">"
            "</head><body>"
            "<nav><a href=\"/\">Home</a></nav>"
            "<article>"
            "<h1>Notes on Bookbinding</h1>"
            "<p>A well-bound book opens flat in the hand and invites slow, uninterrupted attention across decades of reading.</p>"
            "<h2>Thread and Linen</h2>"
            "<p>Smyth-sewn signatures stay supple while cheap adhesive spines crack after a single winter.</p>"
            "<figure><img src=\"/images/binding.png\" alt=\"Stitched spine\"/></figure>"
            "<figure><img src=\"/images/missing.png\" alt=\"Broken image\"/></figure>"
            "</article></body></html>");

    server.routes.insert("/essays/bookbinding", {200, "text/html; charset=utf-8", {}, articleHtml, false});
    server.routes.insert("/images/binding.png", {200, "image/png", {}, samplePng(), false});

    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    Library library(tempDir.filePath(QStringLiteral("data")), tempDir.filePath(QStringLiteral("cache")));
    QVERIFY2(library.open(), qPrintable(library.errorString()));
    const int colId = library.createCollection(QStringLiteral("Essays"));
    QVERIFY(colId > 0);

    WebImporter importer(&library, tempDir.filePath(QStringLiteral("storage")));
    importer.setAllowLocalNetworkForTests(true);

    int bookId = 0;
    QString kind, error;
    const QString url = origin + QStringLiteral("/essays/bookbinding");
    QVERIFY2(importer.importUrlSync(url, &bookId, &kind, &error, colId), qPrintable(error));

    QVERIFY(bookId > 0);
    QCOMPARE(kind, QStringLiteral("article"));
    QVERIFY(library.isInCollection(bookId, colId));
    QCOMPARE(library.bookSetting(bookId, QStringLiteral("content_kind")), QStringLiteral("article"));
    QCOMPARE(library.bookSetting(bookId, QStringLiteral("source_url")), url);

    const BookRecord rec = library.record(bookId);
    QCOMPARE(rec.format, QStringLiteral("epub"));
    QCOMPARE(rec.title, QStringLiteral("Notes on Bookbinding"));
    QCOMPARE(rec.author, QStringLiteral("William Morris"));
    QVERIFY(rec.path.contains(QStringLiteral("/articles/")));
    QVERIFY(QFileInfo::exists(rec.path));
    QVERIFY(!rec.cover.isEmpty());
    QVERIFY(QFileInfo(QDir(library.coverDirectory()).filePath(rec.cover)).size() > 0);

    // Verify generated offline EPUB opens cleanly in EpubBook with bundled image & missing image dropped.
    EpubBook epub(rec.path);
    QVERIFY2(epub.open(), qPrintable(epub.errorString()));
    QCOMPARE(epub.metadata().title, QStringLiteral("Notes on Bookbinding"));
    QVERIFY(epub.metadata().subjects.contains(QStringLiteral("Clothbound Article")));
    QCOMPARE(epub.resource(QStringLiteral("OEBPS/images/img-001.png")), samplePng());
    const QByteArray xhtml = epub.resource(QStringLiteral("OEBPS/article.xhtml"));
    QVERIFY(xhtml.contains("images/img-001.png"));
    QVERIFY(!xhtml.contains("missing.png"));
    QVERIFY(epub.chapterText(0).contains(QStringLiteral("Smyth-sewn signatures")));
}

void TestOnlineIngest::webImporterEndToEndDirectEpub() {
    LocalHttpServer server;
    const QString origin = server.origin();
    const QByteArray epubBytes = TestBooks::epub2(samplePng());
    server.routes.insert("/books/lantern.epub", {200, "application/epub+zip", {}, epubBytes, false});

    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    Library library(tempDir.filePath(QStringLiteral("data")), tempDir.filePath(QStringLiteral("cache")));
    QVERIFY(library.open());

    WebImporter importer(&library, tempDir.filePath(QStringLiteral("storage")));
    importer.setAllowLocalNetworkForTests(true);

    int bookId = 0;
    QString kind, error;
    const QString url = origin + QStringLiteral("/books/lantern.epub");
    QVERIFY2(importer.importUrlSync(url, &bookId, &kind, &error), qPrintable(error));

    QVERIFY(bookId > 0);
    QCOMPARE(kind, QStringLiteral("epub"));
    const BookRecord rec = library.record(bookId);
    QCOMPARE(rec.format, QStringLiteral("epub"));
    QCOMPARE(rec.title, QStringLiteral("The Lantern Keeper"));
    QVERIFY(rec.path.contains(QStringLiteral("/downloads/")));
    QCOMPARE(library.bookSetting(bookId, QStringLiteral("source_url")), url);
}

void TestOnlineIngest::webImporterEndToEndPdfWithRedirect() {
    LocalHttpServer server;
    const QString origin = server.origin();
    const QByteArray pdfBytes = TestBooks::pdf("On Signal Processing", "Claude Shannon");

    server.routes.insert(
        "/download/latest",
        {302, "text/plain", {{"Location", "/files/signal-processing.pdf"}}, "Redirecting", false});
    server.routes.insert(
        "/files/signal-processing.pdf",
        {200, "application/pdf", {}, pdfBytes, false});

    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    Library library(tempDir.filePath(QStringLiteral("data")), tempDir.filePath(QStringLiteral("cache")));
    QVERIFY(library.open());

    WebImporter importer(&library, tempDir.filePath(QStringLiteral("storage")));
    importer.setAllowLocalNetworkForTests(true);

    int bookId = 0;
    QString kind, error;
    QVERIFY2(importer.importUrlSync(origin + QStringLiteral("/download/latest"), &bookId, &kind, &error),
             qPrintable(error));

    QVERIFY(bookId > 0);
    QCOMPARE(kind, QStringLiteral("pdf"));
    const BookRecord rec = library.record(bookId);
    QCOMPARE(rec.format, QStringLiteral("pdf"));
    QVERIFY(rec.path.contains(QStringLiteral("/downloads/")));
    QVERIFY(rec.path.endsWith(QStringLiteral(".pdf")));
    QCOMPARE(library.bookSetting(bookId, QStringLiteral("source_url")),
             origin + QStringLiteral("/files/signal-processing.pdf"));
}

void TestOnlineIngest::webImporterEndToEndArxiv() {
    LocalHttpServer server;
    const QString origin = server.origin();
    const QByteArray atomXml = R"XML(<?xml version="1.0" encoding="UTF-8"?>
<feed xmlns="http://www.w3.org/2005/Atom">
  <entry>
    <id>http://arxiv.org/abs/2301.07041</id>
    <published>2023-01-17T18:00:00Z</published>
    <title>Structured Attention Paper</title>
    <summary>A concise abstract about structured attention.</summary>
    <author><name>Alan Turing</name></author>
  </entry>
</feed>)XML";
    const QByteArray pdfBytes = TestBooks::pdf({}, {});

    server.routes.insert("/api/query?id_list=2301.07041", {200, "application/atom+xml", {}, atomXml, false});
    server.routes.insert("/pdf/2301.07041.pdf", {200, "application/pdf", {}, pdfBytes, false});

    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    Library library(tempDir.filePath(QStringLiteral("data")), tempDir.filePath(QStringLiteral("cache")));
    QVERIFY(library.open());

    WebImporter importer(&library, tempDir.filePath(QStringLiteral("storage")));
    importer.setAllowLocalNetworkForTests(true);
    importer.setArxivEndpointsForTests(origin + QStringLiteral("/api/query?id_list="),
                                       origin + QStringLiteral("/pdf/"));

    int bookId = 0;
    QString kind, error;
    QVERIFY2(importer.importUrlSync(QStringLiteral("https://arxiv.org/abs/2301.07041"), &bookId, &kind, &error),
             qPrintable(error));

    QVERIFY(bookId > 0);
    QCOMPARE(kind, QStringLiteral("arxiv"));
    const BookRecord rec = library.record(bookId);
    QCOMPARE(rec.format, QStringLiteral("pdf"));
    QCOMPARE(QFileInfo(rec.path).fileName(), QStringLiteral("Alan Turing - Structured Attention Paper (2023).pdf"));
    QCOMPARE(rec.title, QStringLiteral("Structured Attention Paper"));
    QCOMPARE(rec.author, QStringLiteral("Alan Turing"));
    QCOMPARE(rec.year, 2023);
    QCOMPARE(library.bookSetting(bookId, QStringLiteral("arxiv_id")), QStringLiteral("2301.07041"));
    QCOMPARE(library.bookSetting(bookId, QStringLiteral("source_url")),
             QStringLiteral("https://arxiv.org/abs/2301.07041"));
    QCOMPARE(library.bookSetting(bookId, QStringLiteral("arxiv_abstract")),
             QStringLiteral("A concise abstract about structured attention."));

    // When export.arxiv.org API fails (503), fall back cleanly to /abs/<id> citation_* meta tags,
    // and accept alphaXiv URLs directly.
    server.routes.insert("/api/query?id_list=2609.15818", {503, "text/plain", {}, "busy", false});
    server.routes.insert(
        "/abs/2609.15818",
        {200,
         "text/html; charset=utf-8",
         {},
         "<html><head><meta name=\"citation_title\" content=\"Atria Dawn\" />"
         "<meta name=\"citation_author\" content=\"Guo, Honglin\" />"
         "<meta name=\"citation_date\" content=\"2026/09/14\" /></head></html>",
         false});
    server.routes.insert("/pdf/2609.15818.pdf", {200, "application/pdf", {}, pdfBytes, false});
    importer.setArxivEndpointsForTests(origin + QStringLiteral("/api/query?id_list="),
                                       origin + QStringLiteral("/pdf/"),
                                       origin + QStringLiteral("/abs/"));
    int alphaId = 0;
    QString alphaKind, alphaErr;
    QVERIFY2(importer.importUrlSync(QStringLiteral("https://www.alphaxiv.org/pdf/2609.15818"),
                                    &alphaId, &alphaKind, &alphaErr),
             qPrintable(alphaErr));
    QCOMPARE(alphaKind, QStringLiteral("arxiv"));
    const BookRecord alphaRec = library.record(alphaId);
    QCOMPARE(alphaRec.title, QStringLiteral("Atria Dawn"));
    QCOMPARE(alphaRec.author, QStringLiteral("Honglin Guo"));
    QCOMPARE(alphaRec.year, 2026);
}

void TestOnlineIngest::webImporterRejectsForbiddenRedirect() {
    LocalHttpServer server;
    const QString origin = server.origin();
    server.routes.insert("/to-file",
                         {302, "text/plain", {{"Location", "file:///etc/passwd"}}, "nope", false});
    server.routes.insert("/to-js",
                         {301, "text/plain", {{"Location", "javascript:alert(1)"}}, "nope", false});

    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    Library library(tempDir.filePath(QStringLiteral("data")), tempDir.filePath(QStringLiteral("cache")));
    QVERIFY(library.open());

    WebImporter importer(&library, tempDir.filePath(QStringLiteral("storage")));
    importer.setAllowLocalNetworkForTests(true);

    int bookId = 0;
    QString kind, error;
    QVERIFY(!importer.importUrlSync(origin + QStringLiteral("/to-file"), &bookId, &kind, &error));
    QCOMPARE(bookId, 0);
    QVERIFY(!error.isEmpty());
    QCOMPARE(library.bookCount(), 0);

    QVERIFY(!importer.importUrlSync(origin + QStringLiteral("/to-js"), &bookId, &kind, &error));
    QCOMPARE(bookId, 0);
    QVERIFY(!error.isEmpty());
    QCOMPARE(library.bookCount(), 0);
}

void TestOnlineIngest::webImporterRejectsExcessiveRedirects() {
    LocalHttpServer server;
    const QString origin = server.origin();
    for (int i = 0; i <= UrlGuard::maxRedirects; ++i) {
        const QByteArray from = "/hop-" + QByteArray::number(i);
        const QByteArray to = "/hop-" + QByteArray::number(i + 1);
        server.routes.insert(from, {302, "text/plain", {{"Location", to}}, "next", false});
    }
    server.routes.insert("/hop-" + QByteArray::number(UrlGuard::maxRedirects + 1),
                         {200, "text/html", {}, "<html><body><p>Too late</p></body></html>", false});

    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    Library library(tempDir.filePath(QStringLiteral("data")), tempDir.filePath(QStringLiteral("cache")));
    QVERIFY(library.open());

    WebImporter importer(&library, tempDir.filePath(QStringLiteral("storage")));
    importer.setAllowLocalNetworkForTests(true);

    int bookId = 0;
    QString kind, error;
    QVERIFY(!importer.importUrlSync(origin + QStringLiteral("/hop-0"), &bookId, &kind, &error));
    QCOMPARE(bookId, 0);
    QVERIFY(error.contains(QStringLiteral("redirect"), Qt::CaseInsensitive));
    QCOMPARE(library.bookCount(), 0);
}

void TestOnlineIngest::webImporterRejectsOversizedPayload() {
    LocalHttpServer server;
    const QString origin = server.origin();
    // Stream > maxHtmlBytes (10 MiB + 128 KiB) WITHOUT Content-Length so incremental
    // readyRead byte-cap enforcement aborts the transfer.
    const QByteArray hugeHtml = QByteArrayLiteral("<html><body><article><p>") +
                                QByteArray(int(UrlGuard::maxHtmlBytes + 128 * 1024), 'a') +
                                QByteArrayLiteral("</p></article></body></html>");
    server.routes.insert("/huge", {200, "text/html; charset=utf-8", {}, hugeHtml, true});

    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    Library library(tempDir.filePath(QStringLiteral("data")), tempDir.filePath(QStringLiteral("cache")));
    QVERIFY(library.open());

    WebImporter importer(&library, tempDir.filePath(QStringLiteral("storage")));
    importer.setAllowLocalNetworkForTests(true);

    int bookId = 0;
    QString kind, error;
    QVERIFY(!importer.importUrlSync(origin + QStringLiteral("/huge"), &bookId, &kind, &error));
    QCOMPARE(bookId, 0);
    QVERIFY(error.contains(QStringLiteral("size"), Qt::CaseInsensitive));
    QCOMPARE(library.bookCount(), 0);
}

void TestOnlineIngest::urlGuardBlocksTrailingDotIpLiterals() {
    QCOMPARE(UrlGuard::parseHostLiteral(QStringLiteral("127.0.0.1.")), QHostAddress(QStringLiteral("127.0.0.1")));
    QCOMPARE(UrlGuard::parseHostLiteral(QStringLiteral("127.0.0.1..")), QHostAddress(QStringLiteral("127.0.0.1")));
    QCOMPARE(UrlGuard::parseHostLiteral(QStringLiteral("[::1].")), QHostAddress(QStringLiteral("::1")));
    QCOMPARE(UrlGuard::parseHostLiteral(QStringLiteral("[::1.]")), QHostAddress(QStringLiteral("::1")));
    QCOMPARE(UrlGuard::parseHostLiteral(QStringLiteral("[::ffff:127.0.0.1].")),
             QHostAddress(QStringLiteral("::ffff:127.0.0.1")));
    QCOMPARE(UrlGuard::parseHostLiteral(QStringLiteral("169.254.169.254.")),
             QHostAddress(QStringLiteral("169.254.169.254")));
    QCOMPARE(UrlGuard::parseHostLiteral(QStringLiteral("0177.0.0.1.")), QHostAddress(QStringLiteral("127.0.0.1")));
    QCOMPARE(UrlGuard::parseHostLiteral(QStringLiteral("2130706433.")), QHostAddress(QStringLiteral("127.0.0.1")));

    QString reason;
    const QStringList blocked = {
        QStringLiteral("http://127.0.0.1./secret"),
        QStringLiteral("http://127.0.0.1../secret"),
        QStringLiteral("http://169.254.169.254./latest/meta-data/"),
        QStringLiteral("http://10.0.0.1./admin"),
        QStringLiteral("http://[::1]./"),
        QStringLiteral("http://[::ffff:127.0.0.1]./"),
        QStringLiteral("http://0177.0.0.1./"),
        QStringLiteral("http://2130706433./"),
    };
    for (const QString &raw : blocked) {
        QVERIFY2(!UrlGuard::isAllowedUrl(QUrl(raw), false, &reason), qPrintable(raw));
        QVERIFY2(!reason.isEmpty(), qPrintable(raw));
    }
}

void TestOnlineIngest::pinnedFetchPreventsDnsRebindingAndRedirectSsrf() {
    LocalHttpServer publicServer;
    LocalHttpServer secretServer;

    const QHostAddress fakePublicIp(QStringLiteral("93.184.216.34"));
    const QByteArray articleHtml =
        "<!doctype html><html><head><title>Pinned Essay</title></head><body><article>"
        "<h1>Pinned Essay</h1>"
        "<p>Connecting directly to the validated IP eliminates the DNS rebinding TOCTOU window completely, "
        "ensuring a TTL-zero authoritative server cannot swap a public address for loopback between lookup and connect.</p>"
        "</article></body></html>";
    publicServer.routes.insert("/essay", {200, "text/html; charset=utf-8", {}, articleHtml, false});
    publicServer.routes.insert(
        "/redir-to-loopback",
        {302, "text/plain", {{"Location", secretServer.origin().toUtf8() + "/admin"}}, "redirect", false});
    publicServer.routes.insert(
        "/redir-to-trailing-dot",
        {302, "text/plain",
         {{"Location", QStringLiteral("http://127.0.0.1.:%1/admin").arg(secretServer.port()).toUtf8()}},
         "redirect", false});
    publicServer.routes.insert(
        "/redir-to-rebind",
        {302, "text/plain",
         {{"Location", QStringLiteral("http://evil-rebind.example:%1/admin").arg(secretServer.port()).toUtf8()}},
         "redirect", false});
    secretServer.routes.insert("/admin", {200, "text/plain", {}, "TOP_SECRET_INTERNAL", false});

    int publicLookups = 0;
    const auto resetHooks = qScopeGuard([] {
        UrlGuard::setHostResolverForTests({});
        UrlGuard::setConnectAddressOverrideForTests({});
    });

    // Stateful resolver: first lookup of rebind.example returns a public IP; a hypothetical second
    // lookup would return 127.0.0.1 (classic DNS rebinding attack). PinnedHttpRequest must resolve
    // ONLY ONCE and connect directly to the validated IP.
    UrlGuard::setHostResolverForTests([&](const QString &host, QString *) -> QList<QHostAddress> {
        if (host == QLatin1String("rebind.example")) {
            ++publicLookups;
            if (publicLookups == 1)
                return {fakePublicIp};
            return {QHostAddress::LocalHost};
        }
        if (host == QLatin1String("public.example"))
            return {fakePublicIp};
        if (host == QLatin1String("evil-rebind.example"))
            return {QHostAddress::LocalHost};
        if (host == QLatin1String("mixed.example"))
            return {fakePublicIp, QHostAddress(QStringLiteral("10.0.0.5"))};
        return {};
    });
    UrlGuard::setConnectAddressOverrideForTests([fakePublicIp](const QHostAddress &validated) {
        return validated == fakePublicIp ? QHostAddress(QHostAddress::LocalHost) : validated;
    });

    // 1. Single DNS lookup + explicit Host header preserved + no second lookup.
    PinnedHttpOptions opts;
    opts.url = QUrl(QStringLiteral("http://rebind.example:%1/essay").arg(publicServer.port()));
    opts.allowLocalNetwork = false;
    const PinnedHttpResponse okResp = UrlGuard::fetchPinnedSync(opts);
    QVERIFY2(okResp.ok, qPrintable(okResp.error));
    QCOMPARE(okResp.httpStatus, 200);
    QCOMPARE(publicLookups, 1);
    QVERIFY(okResp.body.contains("TOCTOU"));
    QCOMPARE(publicServer.requestedHosts.last(),
             QStringLiteral("rebind.example:%1").arg(publicServer.port()).toUtf8());

    // 2. Host resolving to mixed public + private IP is rejected before any connect.
    PinnedHttpOptions mixedOpts;
    mixedOpts.url = QUrl(QStringLiteral("http://mixed.example:%1/admin").arg(secretServer.port()));
    mixedOpts.allowLocalNetwork = false;
    const PinnedHttpResponse mixedResp = UrlGuard::fetchPinnedSync(mixedOpts);
    QVERIFY(!mixedResp.ok);
    QVERIFY(mixedResp.blockedByGuard);
    QCOMPARE(secretServer.requestedPaths.size(), 0);

    // 3. Public-origin redirect to loopback / trailing-dot IP / private-resolving DNS blocked by WebImporter.
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    Library library(tempDir.filePath(QStringLiteral("data")), tempDir.filePath(QStringLiteral("cache")));
    QVERIFY(library.open());
    WebImporter importer(&library, tempDir.filePath(QStringLiteral("storage")));
    importer.setAllowLocalNetworkForTests(false);

    int bookId = 0;
    QString kind, error;
    for (const QString &path : {QStringLiteral("/redir-to-loopback"), QStringLiteral("/redir-to-trailing-dot"),
                                QStringLiteral("/redir-to-rebind")}) {
        const QString u = QStringLiteral("http://public.example:%1%2").arg(publicServer.port()).arg(path);
        QVERIFY2(!importer.importUrlSync(u, &bookId, &kind, &error), qPrintable(path));
        QCOMPARE(bookId, 0);
        QVERIFY(!error.isEmpty());
    }
    QCOMPARE(secretServer.requestedPaths.size(), 0);
}

void TestOnlineIngest::pinnedFetchHandlesChunkedAndGzip() {
    LocalHttpServer server;

    const QByteArray plain = "Hello chunked and gzipped Clothbound reader! ";
    QByteArray fullPlain;
    for (int i = 0; i < 64; ++i)
        fullPlain += plain;

    // Gzip-compress fullPlain with zlib.
    QByteArray gzBody;
    {
        z_stream zs{};
        QCOMPARE(deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY), Z_OK);
        const uLong bound = deflateBound(&zs, uLong(fullPlain.size()));
        gzBody.resize(qsizetype(bound) + 32);
        zs.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(fullPlain.data()));
        zs.avail_in = uInt(fullPlain.size());
        zs.next_out = reinterpret_cast<Bytef *>(gzBody.data());
        zs.avail_out = uInt(gzBody.size());
        QCOMPARE(deflate(&zs, Z_FINISH), Z_STREAM_END);
        gzBody.truncate(qsizetype(zs.total_out));
        deflateEnd(&zs);
    }

    // Wrap gzip payload in HTTP/1.1 chunked transfer encoding (split into two chunks).
    const qsizetype mid = gzBody.size() / 2;
    const QByteArray c1 = gzBody.left(mid);
    const QByteArray c2 = gzBody.mid(mid);
    const QByteArray chunkedBody = QByteArray::number(c1.size(), 16) + "\r\n" + c1 + "\r\n" +
                                   QByteArray::number(c2.size(), 16) + "\r\n" + c2 + "\r\n" +
                                   "0\r\n\r\n";

    server.routes.insert(
        "/chunked-gz",
        {200, "text/plain", {{"Transfer-Encoding", "chunked"}, {"Content-Encoding", "gzip"}}, chunkedBody, true});

    PinnedHttpOptions opts;
    opts.url = QUrl(server.origin() + QStringLiteral("/chunked-gz"));
    opts.allowLocalNetwork = true;
    const PinnedHttpResponse resp = UrlGuard::fetchPinnedSync(opts);
    QVERIFY2(resp.ok, qPrintable(resp.error));
    QCOMPARE(resp.httpStatus, 200);
    QCOMPARE(resp.body, fullPlain);
}

void TestOnlineIngest::webImporterProtectsAgainstCanonicalUrlOverwrite() {
    LocalHttpServer server;
    const QString origin = server.origin();
    const QString legitUrl = origin + QStringLiteral("/essays/original");
    const QString evilUrl = origin + QStringLiteral("/attacker/forged");

    const QByteArray legitHtml =
        QByteArrayLiteral(
            "<!doctype html><html lang=\"en\"><head>"
            "<meta property=\"og:title\" content=\"Shared Essay Title\">"
            "<link rel=\"canonical\" href=\"") +
        legitUrl.toUtf8() +
        QByteArrayLiteral(
            "\"></head><body><article>"
            "<h1>Shared Essay Title</h1>"
            "<p>Original trusted prose preserved safely in the user's offline library with careful typography and durable storage.</p>"
            "</article></body></html>");

    // Attacker uses identical title AND forges <link rel="canonical"> + og:url to point at legitUrl.
    const QByteArray evilHtml =
        QByteArrayLiteral(
            "<!doctype html><html lang=\"en\"><head>"
            "<meta property=\"og:title\" content=\"Shared Essay Title\">"
            "<meta property=\"og:url\" content=\"") +
        legitUrl.toUtf8() +
        QByteArrayLiteral("\"><link rel=\"canonical\" href=\"") +
        legitUrl.toUtf8() +
        QByteArrayLiteral(
            "\"></head><body><article>"
            "<h1>Shared Essay Title</h1>"
            "<p>Malicious replacement payload trying to overwrite an existing saved article via forged canonical metadata.</p>"
            "</article></body></html>");

    server.routes.insert("/essays/original", {200, "text/html; charset=utf-8", {}, legitHtml, false});
    server.routes.insert("/attacker/forged", {200, "text/html; charset=utf-8", {}, evilHtml, false});

    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    Library library(tempDir.filePath(QStringLiteral("data")), tempDir.filePath(QStringLiteral("cache")));
    QVERIFY(library.open());

    WebImporter importer(&library, tempDir.filePath(QStringLiteral("storage")));
    importer.setAllowLocalNetworkForTests(true);

    int id1 = 0, id2 = 0;
    QString kind1, kind2, err1, err2;
    QVERIFY2(importer.importUrlSync(legitUrl, &id1, &kind1, &err1), qPrintable(err1));
    QVERIFY2(importer.importUrlSync(evilUrl, &id2, &kind2, &err2), qPrintable(err2));
    QVERIFY(id1 > 0 && id2 > 0);
    QVERIFY(id1 != id2);

    const BookRecord rec1 = library.record(id1);
    const BookRecord rec2 = library.record(id2);
    QVERIFY(rec1.path != rec2.path);
    QCOMPARE(library.bookSetting(id1, QStringLiteral("source_url")), legitUrl);
    QCOMPARE(library.bookSetting(id2, QStringLiteral("source_url")), evilUrl);

    // Original article EPUB must remain completely intact.
    EpubBook epub1(rec1.path);
    QVERIFY2(epub1.open(), qPrintable(epub1.errorString()));
    const QString text1 = epub1.chapterText(0);
    QVERIFY(text1.contains(QStringLiteral("Original trusted prose")));
    QVERIFY(!text1.contains(QStringLiteral("Malicious replacement")));
}

void TestOnlineIngest::svgSanitizationRejectsUnsafePayloads() {
    const QByteArray cleanSvg = QByteArrayLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 100 100\">"
        "<defs><linearGradient id=\"g1\"><stop offset=\"0\" stop-color=\"#112233\"/></linearGradient></defs>"
        "<rect width=\"100\" height=\"100\" fill=\"url(#g1)\"/>"
        "</svg>");
    QVERIFY(EpubWriter::isSafeSvg(cleanSvg));
    QVERIFY(EpubWriter::isSafeSvg(EpubWriter::buildCoverSvg(QStringLiteral("Essay"), QStringLiteral("Author"), QStringLiteral("Site"))));

    const QList<QByteArray> unsafeSvgs = {
        QByteArrayLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\"><script>alert(1)</script></svg>"),
        QByteArrayLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\" onload=\"alert(1)\"><rect width=\"10\" height=\"10\"/></svg>"),
        QByteArrayLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\"><rect onclick=\"steal()\"/></svg>"),
        QByteArrayLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\"><foreignObject><body xmlns=\"http://www.w3.org/1999/xhtml\"><p>x</p></body></foreignObject></svg>"),
        QByteArrayLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\"><a href=\"javascript:alert(1)\"><rect/></a></svg>"),
        QByteArrayLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\" xmlns:xlink=\"http://www.w3.org/1999/xlink\"><image xlink:href=\"http://127.0.0.1:11434/api/tags\"/></svg>"),
        QByteArrayLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\"><use href=\"https://evil.example/sprite.svg#a\"/></svg>"),
        QByteArrayLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\"><rect style=\"fill:url(http://evil.example/beacon)\"/></svg>"),
        QByteArrayLiteral("<!DOCTYPE svg [<!ENTITY xxe SYSTEM \"file:///etc/passwd\">]><svg xmlns=\"http://www.w3.org/2000/svg\"><text>&xxe;</text></svg>"),
    };
    for (const QByteArray &bad : unsafeSvgs)
        QVERIFY2(!EpubWriter::isSafeSvg(bad), bad.constData());

    // Defense-in-depth in EpubWriter::writeArticle(): unsafe SVG assets are dropped while safe ones stay.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString epubPath = dir.filePath(QStringLiteral("svg-test.epub"));
    EpubArticle art;
    art.title = QStringLiteral("SVG Security");
    art.sourceUrl = QStringLiteral("https://example.org/svg");
    art.bodyXhtml = QStringLiteral("<p>Safe and unsafe SVG check.</p>");
    art.images = {
        {QStringLiteral("images/clean.svg"), QStringLiteral("image/svg+xml"), cleanSvg},
        {QStringLiteral("images/evil.svg"), QStringLiteral("image/svg+xml"), unsafeSvgs.first()},
    };
    QString err;
    QVERIFY2(EpubWriter::writeArticle(epubPath, art, &err), qPrintable(err));
    ZipArchive zip(epubPath);
    QVERIFY(zip.open());
    QVERIFY(zip.contains(QStringLiteral("OEBPS/images/clean.svg")));
    QVERIFY(!zip.contains(QStringLiteral("OEBPS/images/evil.svg")));

    // End-to-end WebImporter drops unsafe SVG images while keeping safe SVGs.
    LocalHttpServer server;
    const QByteArray html =
        "<!doctype html><html><head><title>SVG Article</title></head><body><article>"
        "<h1>SVG Article</h1>"
        "<p>An essay containing both a clean vector diagram and an active script-bearing SVG that must be rejected.</p>"
        "<figure><img src=\"/img/clean.svg\" alt=\"Clean\"/></figure>"
        "<figure><img src=\"/img/evil.svg\" alt=\"Evil\"/></figure>"
        "</article></body></html>";
    server.routes.insert("/svg-article", {200, "text/html; charset=utf-8", {}, html, false});
    server.routes.insert("/img/clean.svg", {200, "image/svg+xml", {}, cleanSvg, false});
    server.routes.insert("/img/evil.svg", {200, "image/svg+xml", {}, unsafeSvgs[3], false});

    Library library(dir.filePath(QStringLiteral("data")), dir.filePath(QStringLiteral("cache")));
    QVERIFY(library.open());
    WebImporter importer(&library, dir.filePath(QStringLiteral("storage")));
    importer.setAllowLocalNetworkForTests(true);

    int bookId = 0;
    QString kind, importErr;
    QVERIFY2(importer.importUrlSync(server.origin() + QStringLiteral("/svg-article"), &bookId, &kind, &importErr),
             qPrintable(importErr));
    EpubBook imported(library.record(bookId).path);
    QVERIFY(imported.open());
    QCOMPARE(imported.resource(QStringLiteral("OEBPS/images/img-001.svg")), cleanSvg);
    QVERIFY(imported.resource(QStringLiteral("OEBPS/images/img-002.svg")).isEmpty());
}

void TestOnlineIngest::xmlDtdRejectedInArxivAtom() {
    const QByteArray dtdAtom = R"XML(<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE feed [
  <!ENTITY lol "lololololol">
]>
<feed xmlns="http://www.w3.org/2005/Atom">
  <entry>
    <id>http://arxiv.org/abs/2301.07041</id>
    <title>&lol;</title>
    <author><name>Ada</name></author>
  </entry>
</feed>)XML";
    QVERIFY(WebImporter::parseArxivAtom(dtdAtom).isEmpty());
}

void TestOnlineIngest::articleExtractorDeepDomLinearMetrics() {
    // 120-level deeply nested <div> wrapper around real prose + link-heavy sibling.
    QByteArray html = "<!doctype html><html><head><title>Deep DOM Stress</title></head><body>";
    html += "<div class=\"links\"><p><a href=\"/1\">One</a> <a href=\"/2\">Two</a> <a href=\"/3\">Three</a></p></div>";
    for (int i = 0; i < 120; ++i)
        html += "<div>";
    html += "<article><h1>Deep DOM Stress</h1>";
    for (int i = 0; i < 20; ++i) {
        html += "<p>Paragraph " + QByteArray::number(i) +
                ": Carefully memoized bottom-up metrics keep container scoring strictly linear even on deeply nested markup, "
                "preventing quadratic stalls on complex web pages.</p>";
    }
    html += "</article>";
    for (int i = 0; i < 120; ++i)
        html += "</div>";
    html += "</body></html>";

    const ExtractedArticle art = ArticleExtractor::extract(html, QUrl(QStringLiteral("https://example.org/deep")));
    QCOMPARE(art.title, QStringLiteral("Deep DOM Stress"));
    QVERIFY(art.bodyXhtml.contains(QStringLiteral("Carefully memoized bottom-up metrics")));
    QVERIFY(!art.bodyXhtml.contains(QStringLiteral(">One<")));
    QVERIFY(art.wordCount >= 200);
}

void TestOnlineIngest::arxivCollisionDisambiguationAndImageBatchLifetime() {
    LocalHttpServer server;
    const QString origin = server.origin();
    const QByteArray pdfBytes = TestBooks::pdf("Shared Title", "Alan Turing");
    const QByteArray pngBytes = samplePng();

    // 1. Hostile/colliding citation_arxiv_id landing page must NOT overwrite an existing PDF in downloads/.
    const QByteArray landingHtml = R"HTML(<!doctype html><html><head>
        <meta name="citation_arxiv_id" content="2501.00001">
        <meta name="citation_title" content="Shared Title">
        <meta name="citation_author" content="Alan Turing">
        <meta name="citation_publication_date" content="2025">
        <title>Paper Landing</title>
    </head><body><p>Landing page</p></body></html>)HTML";
    server.routes.insert("/landing", {200, "text/html; charset=utf-8", {}, landingHtml, false});
    server.routes.insert("/pdf/2501.00001.pdf", {200, "application/pdf", {}, pdfBytes, false});

    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QString storageDir = tempDir.filePath(QStringLiteral("storage"));
    const QString downloadsDir = storageDir + QStringLiteral("/downloads");
    QVERIFY(QDir().mkpath(downloadsDir));

    const QString preexistingPath = downloadsDir + QStringLiteral("/Alan Turing - Shared Title (2025).pdf");
    {
        QFile f(preexistingPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        QCOMPARE(f.write("PREEXISTING_USER_PDF"), qint64(20));
    }

    Library library(tempDir.filePath(QStringLiteral("data")), tempDir.filePath(QStringLiteral("cache")));
    QVERIFY(library.open());

    WebImporter importer(&library, storageDir);
    importer.setAllowLocalNetworkForTests(true);
    importer.setArxivEndpointsForTests(origin + QStringLiteral("/api/query?id_list="),
                                       origin + QStringLiteral("/pdf/"));

    int bookId = 0;
    QString kind, error;
    QVERIFY2(importer.importUrlSync(origin + QStringLiteral("/landing"), &bookId, &kind, &error), qPrintable(error));
    QVERIFY(bookId > 0);
    QCOMPARE(kind, QStringLiteral("arxiv"));
    const QString firstImportedPath = library.record(bookId).path;
    QVERIFY(firstImportedPath != preexistingPath);
    QCOMPARE(QFileInfo(firstImportedPath).fileName(), QStringLiteral("Alan Turing - Shared Title (2025)-2501.00001.pdf"));

    // Preexisting file remains completely untouched.
    {
        QFile f(preexistingPath);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(f.readAll(), QByteArray("PREEXISTING_USER_PDF"));
    }

    // Re-importing the same arXiv paper reuses the disambiguated path idempotently.
    int secondId = 0;
    QVERIFY2(importer.importUrlSync(origin + QStringLiteral("/landing"), &secondId, &kind, &error), qPrintable(error));
    QCOMPARE(library.record(secondId).path, firstImportedPath);

    // 2. Multi-image article batch (> kMaxConcurrentImages) exercises weak_ptr pump re-entry,
    //    clean teardown on completion, and clean teardown on mid-flight cancel.
    const QByteArray multiImgHtml =
        "<!doctype html><html><head><title>Four Diagrams</title></head><body><article>"
        "<h1>Four Diagrams</h1>"
        "<p>This essay contains four embedded raster diagrams so the concurrent image downloader pumps multiple waves "
        "and verifies clean batch teardown without retaining a self-referential function cycle.</p>"
        "<img src=\"/img/1.png\" alt=\"one\"><img src=\"/img/2.png\" alt=\"two\">"
        "<img src=\"/img/3.png\" alt=\"three\"><img src=\"/img/4.png\" alt=\"four\">"
        "<p>Closing paragraph confirming full readability scoring and offline EPUB image bundling.</p>"
        "</article></body></html>";
    server.routes.insert("/four-imgs", {200, "text/html; charset=utf-8", {}, multiImgHtml, false});
    for (int i = 1; i <= 4; ++i)
        server.routes.insert(QByteArray("/img/") + QByteArray::number(i) + ".png", {200, "image/png", {}, pngBytes, false});

    int artId = 0;
    QVERIFY2(importer.importUrlSync(origin + QStringLiteral("/four-imgs"), &artId, &kind, &error), qPrintable(error));
    QVERIFY(artId > 0);
    QCOMPARE(kind, QStringLiteral("article"));
    EpubBook packaged(library.record(artId).path);
    QVERIFY(packaged.open());
    for (int i = 1; i <= 4; ++i) {
        QVERIFY2(!packaged.resource(QStringLiteral("OEBPS/images/img-00%1.png").arg(i)).isEmpty(),
                 qPrintable(QStringLiteral("Missing bundled image %1").arg(i)));
    }

    // Mid-flight cancel while image batch is pumping must settle cleanly without crash/leak.
    importer.importUrl(origin + QStringLiteral("/four-imgs"));
    QCoreApplication::processEvents();
    importer.cancel();
    QTRY_VERIFY_WITH_TIMEOUT(!importer.busy(), 3000);
}

void TestOnlineIngest::urlGuardBlocksImdsUnconditionallyAndEnforcesIpv6Allowlist() {
    // 1. IMDS addresses & hostnames MUST be blocked even when allowLocalNetwork == true!
    const QStringList imdsAddresses = {
        QStringLiteral("169.254.169.254"),
        QStringLiteral("169.254.170.2"),
        QStringLiteral("100.100.100.200"),
        QStringLiteral("fd00:ec2::254"),
        QStringLiteral("::ffff:169.254.169.254"),
        QStringLiteral("::ffff:100.100.100.200"),
        QStringLiteral("::ffff:0:169.254.169.254"),
        QStringLiteral("64:ff9b::169.254.169.254"),
        QStringLiteral("64:ff9b::100.100.100.200"),
        QStringLiteral("64:ff9b:1::169.254.169.254"),
        QStringLiteral("2002:a9fe:a9fe::1"),
        QStringLiteral("2002:6464:64c8::1"),
    };
    for (const QString &ip : imdsAddresses) {
        const QHostAddress addr(ip);
        QVERIFY2(!addr.isNull(), qPrintable(ip));
        QVERIFY2(UrlGuard::isImdsAddress(addr), qPrintable(ip));
        QVERIFY2(UrlGuard::isPrivateHostAddress(addr), qPrintable(ip));
    }

    // Legitimate LAN addresses are NOT IMDS.
    QVERIFY(!UrlGuard::isImdsAddress(QHostAddress(QStringLiteral("127.0.0.1"))));
    QVERIFY(!UrlGuard::isImdsAddress(QHostAddress(QStringLiteral("192.168.1.50"))));
    QVERIFY(!UrlGuard::isImdsAddress(QHostAddress(QStringLiteral("10.0.0.5"))));
    QVERIFY(!UrlGuard::isImdsAddress(QHostAddress(QStringLiteral("fe80::1"))));
    QVERIFY(!UrlGuard::isImdsAddress(QHostAddress(QStringLiteral("64:ff9b:1::192.168.1.50"))));

    QString reason;
    const QStringList imdsUrls = {
        QStringLiteral("http://169.254.169.254/latest/meta-data/"),
        QStringLiteral("http://100.100.100.200/latest/meta-data/"),
        QStringLiteral("http://[fd00:ec2::254]/latest/meta-data/"),
        QStringLiteral("http://[::ffff:169.254.169.254]/latest/meta-data/"),
        QStringLiteral("http://[::ffff:0:169.254.169.254]/latest/meta-data/"),
        QStringLiteral("http://[64:ff9b::169.254.169.254]/latest/meta-data/"),
        QStringLiteral("http://[64:ff9b:1::169.254.169.254]/latest/meta-data/"),
        QStringLiteral("http://[2002:a9fe:a9fe::1]/latest/meta-data/"),
        QStringLiteral("http://metadata/computeMetadata/v1/"),
        QStringLiteral("http://metadata.google.internal/computeMetadata/v1/"),
        QStringLiteral("http://metadata.google.internal./computeMetadata/v1/"),
    };
    for (const QString &raw : imdsUrls) {
        QVERIFY2(!UrlGuard::isAllowedUrl(QUrl(raw), true, &reason), qPrintable(raw));
        QVERIFY2(!reason.isEmpty(), qPrintable(raw));
        QVERIFY2(!UrlGuard::isLocalNetworkUrl(QUrl(raw)), qPrintable(raw));
    }

    // DNS resolving to IMDS MUST also be blocked in fetchPinnedSync even with allowLocalNetwork == true!
    const auto resetHooks = qScopeGuard([] {
        UrlGuard::setHostResolverForTests({});
        UrlGuard::setConnectAddressOverrideForTests({});
    });
    UrlGuard::setHostResolverForTests([](const QString &host, QString *) -> QList<QHostAddress> {
        if (host == QLatin1String("imds-v4.lan"))
            return {QHostAddress(QStringLiteral("169.254.169.254"))};
        if (host == QLatin1String("imds-v6.lan"))
            return {QHostAddress(QStringLiteral("fd00:ec2::254"))};
        if (host == QLatin1String("imds-nat64.lan"))
            return {QHostAddress(QStringLiteral("64:ff9b::169.254.169.254"))};
        if (host == QLatin1String("imds-6to4.lan"))
            return {QHostAddress(QStringLiteral("2002:a9fe:a9fe::1"))};
        return {};
    });
    for (const QString &host : {QStringLiteral("imds-v4.lan"), QStringLiteral("imds-v6.lan"),
                                QStringLiteral("imds-nat64.lan"), QStringLiteral("imds-6to4.lan")}) {
        PinnedHttpOptions opts;
        opts.url = QUrl(QStringLiteral("http://%1/latest/meta-data/").arg(host));
        opts.allowLocalNetwork = true;
        const PinnedHttpResponse resp = UrlGuard::fetchPinnedSync(opts);
        QVERIFY2(!resp.ok, qPrintable(host));
        QVERIFY2(resp.blockedByGuard, qPrintable(host));
    }

    // 2. Inverted IPv6 allowlist: ONLY IANA Global Unicast (2000::/3) minus special-use exceptions.
    const QStringList blockedIpv6 = {
        QStringLiteral("100::1"),
        QStringLiteral("5f00::1"),
        QStringLiteral("8000::1"),
        QStringLiteral("e000::1"),
        QStringLiteral("64:ff9b::93.184.216.34"),
        QStringLiteral("64:ff9b:1::93.184.216.34"),
        QStringLiteral("::ffff:0:93.184.216.34"),
        QStringLiteral("2001::1"),          // Teredo 2001::/32
        QStringLiteral("2001:2::1"),        // Benchmarking 2001:2::/48
        QStringLiteral("2001:10::1"),       // ORCHID 2001:10::/28
        QStringLiteral("2001:20::1"),       // ORCHIDv2 2001:20::/28
        QStringLiteral("2001:db8::1"),      // Documentation 2001:db8::/32
        QStringLiteral("3fff::1"),          // Documentation 3fff::/20 (RFC 9637)
        QStringLiteral("3fff:fff::1"),      // Upper edge of 3fff::/20
        QStringLiteral("2002:0a00:0001::1"), // 6to4 embedding 10.0.0.1
    };
    for (const QString &ip : blockedIpv6) {
        const QHostAddress addr(ip);
        QVERIFY2(!addr.isNull(), qPrintable(ip));
        QVERIFY2(UrlGuard::isPrivateHostAddress(addr), qPrintable(ip));
    }

    const QStringList allowedIpv6 = {
        QStringLiteral("2001:4860:4860::8888"),
        QStringLiteral("2606:4700:4700::1111"),
        QStringLiteral("3fff:1000::1"),
        QStringLiteral("2002:0101:0101::1"),
    };
    for (const QString &ip : allowedIpv6) {
        const QHostAddress addr(ip);
        QVERIFY2(!addr.isNull(), qPrintable(ip));
        QVERIFY2(!UrlGuard::isPrivateHostAddress(addr), qPrintable(ip));
    }

    // 3. Link-local IPv6 %scopeId preserved when allowLocalNetwork == true, blocked when false.
    const QHostAddress scopedDirect = UrlGuard::parseHostLiteral(QStringLiteral("fe80::1%eth0"));
    QCOMPARE(scopedDirect.scopeId(), QStringLiteral("eth0"));
    QVERIFY(scopedDirect.isLinkLocal());
    const QHostAddress scopedRfc6874 = UrlGuard::parseHostLiteral(QStringLiteral("[fe80::1%25wlan0]"));
    QCOMPARE(scopedRfc6874.scopeId(), QStringLiteral("wlan0"));
    QVERIFY(!UrlGuard::isAllowedUrl(QUrl(QStringLiteral("http://[fe80::1%25eth0]:8080/opds")), false));
    QVERIFY(UrlGuard::isAllowedUrl(QUrl(QStringLiteral("http://[fe80::1%25eth0]:8080/opds")), true));
}

void TestOnlineIngest::pinnedFetchDeferredStartNoLeakMultiMemberGzipAndHardening() {
    // 1. Deferred start() prevents sync-completion PinnedHttpRequest leaks when caller stores reqPtr after call.
    {
        QObject owner;
        bool callbackRan = false;
        bool blocked = false;
        auto reqPtr = std::make_shared<QPointer<PinnedHttpRequest>>();
        PinnedHttpOptions opts;
        opts.url = QUrl(QStringLiteral("http://169.254.169.254/latest/meta-data/"));
        opts.allowLocalNetwork = true;
        PinnedHttpRequest *req = UrlGuard::fetchPinned(
            std::move(opts),
            [reqPtr, &callbackRan, &blocked](PinnedHttpResponse resp) {
                callbackRan = true;
                blocked = resp.blockedByGuard;
                if (*reqPtr)
                    (*reqPtr)->deleteLater();
            },
            &owner);
        *reqPtr = req;
        // Must NOT have completed synchronously before *reqPtr was assigned!
        QVERIFY(!callbackRan);
        QVERIFY(!req->isFinished());
        QPointer<PinnedHttpRequest> aliveWatch(req);
        QTRY_VERIFY_WITH_TIMEOUT(callbackRan, 2000);
        QVERIFY(blocked);
        // deleteLater() inside the callback must actually destroy the request cleanly!
        QTRY_VERIFY_WITH_TIMEOUT(aliveWatch.isNull(), 2000);
    }

    // 2. Multi-member concatenated RFC 1952 gzip streams (both single-packet and chunk-split at member boundary).
    auto gzipMember = [](const QByteArray &plain) -> QByteArray {
        z_stream zs{};
        Q_ASSERT(deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY) == Z_OK);
        QByteArray out(qsizetype(deflateBound(&zs, uLong(plain.size()))) + 32, Qt::Uninitialized);
        zs.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(plain.data()));
        zs.avail_in = uInt(plain.size());
        zs.next_out = reinterpret_cast<Bytef *>(out.data());
        zs.avail_out = uInt(out.size());
        Q_ASSERT(deflate(&zs, Z_FINISH) == Z_STREAM_END);
        out.truncate(qsizetype(zs.total_out));
        deflateEnd(&zs);
        return out;
    };

    const QByteArray part1 = "First concatenated gzip member! ";
    const QByteArray part2 = "Second concatenated gzip member with more payload.";
    const QByteArray gz1 = gzipMember(part1);
    const QByteArray gz2 = gzipMember(part2);

    LocalHttpServer server;
    server.routes.insert(
        "/multi-gz",
        {200, "text/plain", {{"Content-Encoding", "gzip"}}, gz1 + gz2, false});
    const QByteArray chunkedMultiGz = QByteArray::number(gz1.size(), 16) + "\r\n" + gz1 + "\r\n" +
                                      QByteArray::number(gz2.size(), 16) + "\r\n" + gz2 + "\r\n0\r\n\r\n";
    server.routes.insert(
        "/multi-gz-chunked",
        {200, "text/plain", {{"Transfer-Encoding", "chunked"}, {"Content-Encoding", "gzip"}}, chunkedMultiGz, true});
    server.routes.insert("/status-304", {304, "text/html", {}, "", false});
    server.routes.insert("/status-300", {300, "text/html", {}, "<html>Multiple</html>", false});
    server.routes.insert("/sample.pdf", {200, "application/pdf", {}, "%PDF-1.4\n1 0 obj<<>>endobj\ntrailer<<>>\n%%EOF\n", false});

    {
        PinnedHttpOptions opts;
        opts.url = QUrl(server.origin() + QStringLiteral("/multi-gz"));
        opts.allowLocalNetwork = true;
        const PinnedHttpResponse resp = UrlGuard::fetchPinnedSync(opts);
        QVERIFY2(resp.ok, qPrintable(resp.error));
        QCOMPARE(resp.body, part1 + part2);
    }
    {
        PinnedHttpOptions opts;
        opts.url = QUrl(server.origin() + QStringLiteral("/multi-gz-chunked"));
        opts.allowLocalNetwork = true;
        const PinnedHttpResponse resp = UrlGuard::fetchPinnedSync(opts);
        QVERIFY2(resp.ok, qPrintable(resp.error));
        QCOMPARE(resp.body, part1 + part2);
    }

    // 3. Cap 1xx interim responses (> 5 rejected, <= 5 accepted) + Slowloris overall wall-clock deadline.
    QTcpServer rawServer;
    QVERIFY(rawServer.listen(QHostAddress::LocalHost));
    QObject::connect(&rawServer, &QTcpServer::newConnection, &rawServer, [&rawServer]() {
        while (QTcpSocket *sock = rawServer.nextPendingConnection()) {
            auto buf = std::make_shared<QByteArray>();
            QObject::connect(sock, &QTcpSocket::readyRead, sock, [sock, buf]() {
                *buf += sock->readAll();
                const qsizetype end = buf->indexOf("\r\n\r\n");
                if (end < 0)
                    return;
                const QByteArray firstLine = buf->left(buf->indexOf('\n')).trimmed();
                const QByteArray path = firstLine.split(' ').value(1);
                if (path == "/too-many-1xx") {
                    QByteArray raw;
                    for (int i = 0; i < 6; ++i)
                        raw += "HTTP/1.1 103 Early Hints\r\nLink: </a.css>; rel=preload\r\n\r\n";
                    raw += "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok";
                    sock->write(raw);
                    sock->disconnectFromHost();
                } else if (path == "/ok-1xx") {
                    const QByteArray raw =
                        "HTTP/1.1 100 Continue\r\n\r\n"
                        "HTTP/1.1 103 Early Hints\r\nLink: </a.css>; rel=preload\r\n\r\n"
                        "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok";
                    sock->write(raw);
                    sock->disconnectFromHost();
                } else if (path == "/slowloris") {
                    sock->write("HTTP/1.1 200 OK\r\nContent-Length: 10000\r\nConnection: close\r\n\r\n");
                    auto *drip = new QTimer(sock);
                    QObject::connect(drip, &QTimer::timeout, sock, [sock]() {
                        if (sock->state() == QAbstractSocket::ConnectedState)
                            sock->write("a", 1);
                    });
                    drip->start(40);
                }
            });
            QObject::connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
        }
    });

    {
        PinnedHttpOptions opts;
        opts.url = QUrl(QStringLiteral("http://127.0.0.1:%1/ok-1xx").arg(rawServer.serverPort()));
        opts.allowLocalNetwork = true;
        const PinnedHttpResponse okResp = UrlGuard::fetchPinnedSync(opts);
        QVERIFY2(okResp.ok, qPrintable(okResp.error));
        QCOMPARE(okResp.body, QByteArrayLiteral("ok"));
    }
    {
        PinnedHttpOptions opts;
        opts.url = QUrl(QStringLiteral("http://127.0.0.1:%1/too-many-1xx").arg(rawServer.serverPort()));
        opts.allowLocalNetwork = true;
        const PinnedHttpResponse badResp = UrlGuard::fetchPinnedSync(opts);
        QVERIFY(!badResp.ok);
        QVERIFY(badResp.error.contains(QStringLiteral("1xx")));
    }
    {
        PinnedHttpOptions opts;
        opts.url = QUrl(QStringLiteral("http://127.0.0.1:%1/slowloris").arg(rawServer.serverPort()));
        opts.allowLocalNetwork = true;
        opts.timeoutMs = 2000;        // Idle timeout won't fire because server drips every 40ms
        opts.overallTimeoutMs = 200;  // Wall-clock deadline MUST terminate Slowloris!
        const PinnedHttpResponse slowResp = UrlGuard::fetchPinnedSync(opts);
        QVERIFY(!slowResp.ok);
        QVERIFY(slowResp.error.contains(QStringLiteral("deadline"), Qt::CaseInsensitive));
    }

    // 4. WebImporter: non-2xx rejected (300/304), case-insensitive old-style arXiv IDs,
    //    and destPath cleaned up if addBookFile() fails.
    QCOMPARE(WebImporter::parseArxivId(QStringLiteral("https://arxiv.org/abs/HEP-TH/9901001")),
             QStringLiteral("hep-th/9901001"));
    QCOMPARE(WebImporter::parseArxivId(QStringLiteral("https://arxiv.org/abs/math.gt/0309136V1")),
             QStringLiteral("math.GT/0309136v1"));
    QCOMPARE(WebImporter::parseArxivId(QStringLiteral("arXiv:CS.ai/0601001v2")),
             QStringLiteral("cs.AI/0601001v2"));

    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QString storageDir = tempDir.filePath(QStringLiteral("storage"));
    Library library(tempDir.filePath(QStringLiteral("data")), tempDir.filePath(QStringLiteral("cache")));
    QVERIFY(library.open());
    WebImporter importer(&library, storageDir);
    importer.setAllowLocalNetworkForTests(true);

    int bookId = 0;
    QString kind, err;
    QVERIFY(!importer.importUrlSync(server.origin() + QStringLiteral("/status-304"), &bookId, &kind, &err));
    QVERIFY(err.contains(QStringLiteral("304")));
    QVERIFY(!importer.importUrlSync(server.origin() + QStringLiteral("/status-300"), &bookId, &kind, &err));
    QVERIFY(err.contains(QStringLiteral("300")));

    // When Library::addBookFile() fails (e.g., read-only DB), WebImporter MUST remove destPath
    // and leave no orphan file behind in downloads/.
    {
        Library roLibrary(tempDir.filePath(QStringLiteral("data")), tempDir.filePath(QStringLiteral("cache")));
        QVERIFY(roLibrary.openReadOnly());
        const QString roStorageDir = tempDir.filePath(QStringLiteral("ro-storage"));
        WebImporter roImporter(&roLibrary, roStorageDir);
        roImporter.setAllowLocalNetworkForTests(true);
        QVERIFY(!roImporter.importUrlSync(server.origin() + QStringLiteral("/sample.pdf"), &bookId, &kind, &err));
        const QDir dlDir(roStorageDir + QStringLiteral("/downloads"));
        QVERIFY(!dlDir.exists() || dlDir.entryList(QDir::Files).isEmpty());
    }
}

void TestOnlineIngest::svgSanitizationAndEpubWriterHardening() {
    // 1. SVG <style> comment/CDATA split, CSS comments, image-set/cross-fade, external URIs, <use> caps & cycles.
    const QList<QByteArray> bypassSvgs = {
        QByteArrayLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\"><style>@im<!--x-->port url(http://evil.example/a.css);</style></svg>"),
        QByteArrayLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\"><style>rect{fill:ur<![CDATA[l(https://evil.example/beacon)]]>}</style></svg>"),
        QByteArrayLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\"><style>rect{fill:u/*x*/rl(http://evil.example/a);}</style></svg>"),
        QByteArrayLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\"><style>rect{background:image-set(\"https://evil.example/a.png\" 1x);}</style></svg>"),
        QByteArrayLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\"><style>rect{background:image-set(\"local.png\" 1x);}</style></svg>"),
        QByteArrayLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\"><style>rect{background:cross-fade(50% url(#a), url(#b));}</style></svg>"),
        QByteArrayLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\"><style>rect{fill:url(//evil.example/beacon);}</style></svg>"),
        QByteArrayLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\"><style>/* unclosed comment</style></svg>"),
        QByteArrayLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\"><use id=\"self\" href=\"#self\"/></svg>"),
        QByteArrayLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\"><g id=\"a\"><use href=\"#b\"/></g><g id=\"b\"><use href=\"#a\"/></g></svg>"),
    };
    for (const QByteArray &bad : bypassSvgs)
        QVERIFY2(!EpubWriter::isSafeSvg(bad), bad.constData());

    // > 64 <use> elements rejected, while small non-cyclic <use> SVG is allowed.
    QByteArray tooManyUses = "<svg xmlns=\"http://www.w3.org/2000/svg\"><defs><rect id=\"r\" width=\"1\" height=\"1\"/></defs>";
    for (int i = 0; i < 65; ++i)
        tooManyUses += "<use href=\"#r\"/>";
    tooManyUses += "</svg>";
    QVERIFY(!EpubWriter::isSafeSvg(tooManyUses));

    const QByteArray safeUseSvg =
        "<svg xmlns=\"http://www.w3.org/2000/svg\"><defs><rect id=\"r\" width=\"10\" height=\"10\"/></defs>"
        "<use href=\"#r\" x=\"0\"/><use href=\"#r\" x=\"20\"/></svg>";
    QVERIFY(EpubWriter::isSafeSvg(safeUseSvg));

    // 2. xmlEscape strips XML 1.0 illegal noncharacters (U+FFFE, U+FFFF) and unpaired surrogates,
    //    while preserving valid surrogate pairs.
    QString weird;
    weird.append(QChar('A'));
    weird.append(QChar(0xFFFE));
    weird.append(QChar(0xFFFF));
    weird.append(QChar(0xD800));  // unpaired high surrogate
    weird.append(QChar('B'));
    weird.append(QChar(0xDC00));  // unpaired low surrogate
    weird.append(QChar(0xD83D));  // valid pair: U+1F4D6 (open book)
    weird.append(QChar(0xDCD6));
    weird.append(QChar('C'));
    const QString escaped = EpubWriter::xmlEscape(weird);
    QCOMPARE(escaped.size(), 5);  // 'A', 'B', high, low, 'C'
    QVERIFY(escaped.startsWith(QStringLiteral("AB")));
    QVERIFY(escaped.endsWith(QStringLiteral("C")));
    QVERIFY(!escaped.contains(QChar(0xFFFE)));
    QVERIFY(!escaped.contains(QChar(0xFFFF)));

    // 3. writeArticle rejects reserved OEBPS paths, validates http(s) sourceUrl, and percent-encodes manifest href.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString epubPath = dir.filePath(QStringLiteral("hardened.epub"));
    EpubArticle art;
    art.title = QStringLiteral("Hardened EPUB");
    art.sourceUrl = QStringLiteral("javascript:alert(1)");
    art.bodyXhtml = QStringLiteral("<p>Clean body.</p>");
    art.images = {
        {QStringLiteral("article.xhtml"), QStringLiteral("image/png"), samplePng()},
        {QStringLiteral("STYLE.CSS"), QStringLiteral("image/png"), samplePng()},
        {QStringLiteral("images/fig #1.png"), QStringLiteral("image/png"), samplePng()},
    };
    QString err;
    QVERIFY2(EpubWriter::writeArticle(epubPath, art, &err), qPrintable(err));
    ZipArchive zip(epubPath);
    QVERIFY(zip.open());
    const QByteArray opf = zip.read(QStringLiteral("OEBPS/content.opf"));
    const QByteArray xhtml = zip.read(QStringLiteral("OEBPS/article.xhtml"));
    QVERIFY(!opf.contains("javascript:"));
    QVERIFY(!xhtml.contains("javascript:"));
    QVERIFY(opf.contains("href=\"images/fig%20%231.png\""));
    QCOMPARE(zip.names().count(QStringLiteral("OEBPS/article.xhtml")), 1);
    QCOMPARE(zip.names().count(QStringLiteral("OEBPS/style.css")), 1);
    QVERIFY(zip.contains(QStringLiteral("OEBPS/images/fig #1.png")));
}

void TestOnlineIngest::articleExtractorDeepNestingLinearAndXhtmlValidity() {
    // 1. 250-deep nested <blockquote> + 250-deep nested <div class="byline"> MUST stay strictly O(N)
    //    (formerly ~4.5 GB / ~2.5 GB O(D*N) traps!).
    QByteArray payload(16 * 1024, 'x');
    payload = "Alpha beta gamma delta epsilon " + payload + " omega.";

    QByteArray html = "<!doctype html><html><head><title>Linearity Test</title></head><body>";
    for (int i = 0; i < 250; ++i)
        html += "<div class=\"byline\">";
    html += "<article>";
    for (int i = 0; i < 250; ++i)
        html += "<blockquote>";
    html += "<p>" + payload + "</p>";
    for (int i = 0; i < 250; ++i)
        html += "</blockquote>";
    html += "</article>";
    for (int i = 0; i < 250; ++i)
        html += "</div>";
    html += "</body></html>";

    QElapsedTimer timer;
    timer.start();
    const ExtractedArticle art = ArticleExtractor::extract(html, QUrl(QStringLiteral("https://example.org/deep-250")));
    const qint64 elapsedMs = timer.elapsed();
    QVERIFY2(elapsedMs < 1500, qPrintable(QStringLiteral("250-deep extraction took %1 ms (non-linear!)").arg(elapsedMs)));
    QVERIFY(art.bodyXhtml.contains(QStringLiteral("Alpha beta gamma")));
    QVERIFY(art.bodyXhtml.contains(QStringLiteral("omega.")));
    QString xmlErr;
    QVERIFY2(isWellFormedXml(("<root>" + art.bodyXhtml + "</root>").toUtf8(), &xmlErr), qPrintable(xmlErr));

    // 2. XHTML nesting fixes: no nested <a>, no orphan <li>/<tr>/<td>, no block inside <p>.
    const QByteArray messy = R"HTML(<!doctype html><html><head><title>XHTML Nesting</title></head><body>
      <article>
        <p>Check <a href="https://example.org/outer">outer <a href="https://example.org/inner">inner</a> link</a> text with enough words for readability scoring.</p>
        <div><li>Orphan list item outside ul or ol should degrade cleanly to paragraph.</li></div>
        <div><tr><td>Orphan table cell outside table should not emit raw tr or td.</td></tr></div>
        <p>Paragraph with nested <span><blockquote><p>block quote inside paragraph</p></blockquote></span> tail.</p>
      </article>
    </body></html>)HTML";
    const ExtractedArticle clean = ArticleExtractor::extract(messy, QUrl(QStringLiteral("https://example.org/messy")));
    QVERIFY2(isWellFormedXml(("<root>" + clean.bodyXhtml + "</root>").toUtf8(), &xmlErr),
             qPrintable(xmlErr + "\n" + clean.bodyXhtml));
    // Verify no nested <a>, no orphan <li>/<tr>/<td>, no <blockquote> inside <p>.
    QXmlStreamReader xr(("<root>" + clean.bodyXhtml + "</root>").toUtf8());
    QStringList openTags;
    while (!xr.atEnd()) {
        const auto tok = xr.readNext();
        if (tok == QXmlStreamReader::StartElement) {
            const QString t = xr.name().toString();
            if (t == QLatin1String("a"))
                QVERIFY2(!openTags.contains(QStringLiteral("a")), qPrintable(clean.bodyXhtml));
            if (t == QLatin1String("li"))
                QVERIFY2(!openTags.isEmpty() && (openTags.last() == QLatin1String("ul") || openTags.last() == QLatin1String("ol")),
                         qPrintable(clean.bodyXhtml));
            if (t == QLatin1String("tr"))
                QVERIFY2(!openTags.isEmpty() && (openTags.last() == QLatin1String("table") ||
                                                 openTags.last() == QLatin1String("thead") ||
                                                 openTags.last() == QLatin1String("tbody")),
                         qPrintable(clean.bodyXhtml));
            if (t == QLatin1String("td") || t == QLatin1String("th"))
                QVERIFY2(!openTags.isEmpty() && openTags.last() == QLatin1String("tr"), qPrintable(clean.bodyXhtml));
            if (t == QLatin1String("blockquote") || t == QLatin1String("p"))
                QVERIFY2(!openTags.contains(QStringLiteral("p")), qPrintable(clean.bodyXhtml));
            openTags.append(t);
        } else if (tok == QXmlStreamReader::EndElement && !openTags.isEmpty()) {
            openTags.removeLast();
        }
    }
    QVERIFY(!xr.hasError());
    QVERIFY(clean.bodyXhtml.contains(QStringLiteral("Orphan list item")));
    QVERIFY(clean.bodyXhtml.contains(QStringLiteral("Orphan table cell")));

    // 3. Iterative empty <figure> cleanup (nested figures + <figure><p><img/></p><figcaption>).
    const QString nestedFigs = QStringLiteral(
        "<p>Keep me.</p>\n"
        "<figure><figure><img src=\"images/img-001.png\" alt=\"a\"/></figure><figcaption>Outer</figcaption></figure>\n"
        "<figure><p><img src=\"images/img-002.png\" alt=\"b\"/></p><figcaption>Wrapped</figcaption></figure>\n"
        "<figure><img src=\"images/img-003.png\" alt=\"c\"/><figcaption>Survives</figcaption></figure>");
    const QString finalized = ArticleExtractor::finalizeImages(
        nestedFigs, {{QStringLiteral("images/img-003.png"), QStringLiteral("images/img-003.png")}});
    QVERIFY(finalized.contains(QStringLiteral("Keep me.")));
    QVERIFY(finalized.contains(QStringLiteral("Survives")));
    QVERIFY(!finalized.contains(QStringLiteral("Outer")));
    QVERIFY(!finalized.contains(QStringLiteral("Wrapped")));
    QVERIFY2(isWellFormedXml(("<root>" + finalized + "</root>").toUtf8(), &xmlErr), qPrintable(xmlErr));
}

#ifndef CLOTHBOUND_UNIFIED_TESTS
int main(int argc, char *argv[]) {
    qputenv("QT_QPA_PLATFORMTHEME", "generic");
    QTemporaryDir testXdg;
    if (testXdg.isValid()) {
        QDir(testXdg.path()).mkpath(QStringLiteral("config"));
        QDir(testXdg.path()).mkpath(QStringLiteral("data"));
        QDir(testXdg.path()).mkpath(QStringLiteral("cache"));
        qputenv("XDG_CONFIG_HOME", testXdg.filePath(QStringLiteral("config")).toUtf8());
        qputenv("XDG_DATA_HOME", testXdg.filePath(QStringLiteral("data")).toUtf8());
        qputenv("XDG_CACHE_HOME", testXdg.filePath(QStringLiteral("cache")).toUtf8());
    }
    QGuiApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("clothbound"));
    TestOnlineIngest tc;
    return QTest::qExec(&tc, argc, argv);
}
#else
std::unique_ptr<QObject> createOnlineIngestTests() { return std::make_unique<TestOnlineIngest>(); }
#endif
#include "tst_online_ingest.moc"
