#pragma once

#include <QByteArray>
#include <QCache>
#include <QDateTime>
#include <QHash>
#include <QImage>
#include <QJsonArray>
#include <QRectF>
#include <QRecursiveMutex>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <memory>

class QPdfDocument;

struct PdfOutlineEntry {
    QString title;
    int page = 0;
    int depth = 0;
};

struct PdfLinkEntry {
    QList<QRectF> rects;
    int page = -1;
    // Normalized [0..1] vertical destination coordinate on `page` (0.0 when unspecified).
    double destY = 0.0;
    QUrl url;
};

// A PDF book through QtPdf (PDFium): what the library needs to know about
// it, its outline, and its pages as images.
class PdfBook {
public:
    explicit PdfBook(const QString &path);
    ~PdfBook();

    bool open();
    QString errorString() const { return m_error; }
    QString path() const { return m_path; }
    QPdfDocument *document() const { return m_document.get(); }

    int pageCount() const;
    QString title() const;
    // "H. G. Wells / Martin A. Danahay [editor]" is split into the author
    // and the editor.
    QStringList authors() const;
    QStringList editors() const;
    QString subject() const;
    QString publisher() const;
    QDateTime created() const;
    QList<PdfOutlineEntry> outline() const;

    // The page on white, scaled to `size` (or to `height` keeping its shape).
    QImage renderPage(int page, const QSize &size) const;
    // Raw PDFium render (transparent unpainted background) for fused single-pass
    // white-compositing and theme recoloring without a second full-page buffer.
    QImage renderPageRaw(int page, const QSize &size) const;
    // High-DPI cropped region of a page on white, with normalized [0..1] rect.
    QImage renderRegionImage(int pageIndex, double normX, double normY, double normW, double normH,
                             int targetWidthPx = 1400) const;
    QByteArray renderRegionPng(int pageIndex, double normX, double normY, double normW, double normH,
                               int targetWidthPx = 1400) const;

    // --- Text, for search, marks, the companion, and listening ----------
    // A page's text, as PDFium orders it; offsets into it are where things
    // are on the page.
    QString pageText(int page) const;
    // Cleaned text from lines overlapping normalized vertical band [normTop..normBottom].
    QString pageTextInBand(int page, double normTop, double normBottom, int maxChars = 260) const;
    // The page's size in points.
    QSizeF pageSize(int page) const;
    // Where a stretch of the page's text is, as uniform line-merged rectangles
    // in parts of the page (0 to 1 across and down).
    QList<QRectF> textRects(int page, qint64 start, qint64 end) const;
    // Merge raw per-word/glyph normalized [0..1] boxes into continuous, uniform-height
    // visual line bands without bridging across multi-column gutters.
    static QList<QRectF> mergeLineRects(const QList<QRectF> &raw);
    // The text between two points (parts of the page): {start, end, text}.
    struct Selection {
        qint64 start = -1;
        qint64 end = -1;
        QString text;
    };
    Selection select(int page, const QPointF &from, const QPointF &to) const;
    Selection selectWord(int page, const QPointF &at) const;
    // Internal and external links on a page, with normalized 0..1 rectangles.
    QList<PdfLinkEntry> pageLinks(int page) const;
    // A page's paragraphs to read aloud, as the reading surface gives them
    // ({start, end, text, kind}): lines joined, running heads and page
    // numbers left out, words broken across lines mended.
    static QJsonArray speakable(const QString &pageText, const QString &bookTitle = {});
    // Academic identifiers scanned lazily from pages 0–1 (and PDF metadata).
    QString detectedDoi() const;
    QString detectedArxiv() const;
    static QString extractDoi(const QString &text);
    static QString extractArxivId(const QString &text);
    // The printed page's own label ("xii", "47"), if the PDF has labels.
    QString pageLabel(int page) const;
    QImage renderCover(int height) const;

private:
    void splitPeople() const;
    void detectAcademicIds() const;

    QString m_path;
    QString m_error;
    mutable QRecursiveMutex m_mutex;
    std::unique_ptr<QPdfDocument> m_document;
    mutable bool m_peopleSplit = false;
    mutable QStringList m_authors, m_editors;
    mutable bool m_idsScanned = false;
    mutable QString m_detectedDoi;
    mutable QString m_detectedArxiv;
    static constexpr int kMaxCachedLinkPages = 64;

    mutable QHash<int, QSizeF> m_pageSizes;
    mutable QCache<int, QList<PdfLinkEntry>> m_pageLinks;
};
