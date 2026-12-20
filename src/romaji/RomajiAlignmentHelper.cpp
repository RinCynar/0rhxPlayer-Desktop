#include "RomajiAlignmentHelper.h"

#include <QTextDocument>
#include <QTextLayout>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextCursor>
#include <QAbstractTextDocumentLayout>
#include <QFont>
#include <QGuiApplication>
#include <QString>
#include <QTextOption>

RomajiAlignmentHelper::RomajiAlignmentHelper(QObject *parent)
    : QObject(parent)
{
}

RomajiAlignmentHelper *RomajiAlignmentHelper::instance()
{
    static RomajiAlignmentHelper *s_instance = nullptr;
    if (!s_instance) {
        s_instance = new RomajiAlignmentHelper();
        // The helper is a process-wide singleton; no parent keeps it alive for
        // the application lifetime.
    }
    return s_instance;
}

QVariantMap RomajiAlignmentHelper::measureSpanImpl(const QString &fullText, int offset, int length,
                                                   int fontPixelSize, qreal contentWidth,
                                                   int horizontalAlignment, bool bold,
                                                   int lineHeight)
{
    QVariantMap result;
    result.insert(QStringLiteral("valid"), false);
    result.insert(QStringLiteral("centerX"), 0.0);
    result.insert(QStringLiteral("lineTopY"), 0.0);
    result.insert(QStringLiteral("lineHeight"), 0.0);
    result.insert(QStringLiteral("spanWidth"), 0.0);
    result.insert(QStringLiteral("lineIndex"), -1);

    if (fullText.isEmpty() || length <= 0 || offset < 0
        || offset + length > fullText.size() || contentWidth <= 0) {
        return result;
    }

    // Use the application's default font family so the metrics match the
    // visible lyric Text, which uses the same family. Apply the pixel size
    // and bold weight to match the active line's font exactly.
    QFont font = QGuiApplication::font();
    font.setPixelSize(fontPixelSize > 0 ? fontPixelSize : 12);
    font.setBold(bold);

    QTextDocument doc;
    doc.setDefaultFont(font);
    // Match QML Text layout: QQuickTextPrivate::setLineGeometry wraps each
    // visual line at exactly the Text item's width and positions line i at
    // y = i * lineHeight for FixedHeight mode. A QTextDocument applies its
    // documentMargin on both sides of the page and adds FixedHeight half
    // leading to every line position, so zero the margin and report the
    // accumulated fixed height for lineTopY below.
    doc.setDocumentMargin(0);
    // QML Text uses design metrics (qquicktext.cpp setupTextLayout:
    // setUseDesignMetrics(renderType != NativeRendering)); mirror that so
    // advance widths and wrap points match the visible Text item.
    QTextOption docOption;
    docOption.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    docOption.setUseDesignMetrics(true);
    doc.setDefaultTextOption(docOption);
    // Wrap at the content width. QTextDocument wraps at the page size, which
    // matches a QML Text wrapping at the same width.
    doc.setPageSize(QSizeF(contentWidth, qreal(100000)));

    QTextCursor cursor(&doc);
    cursor.insertText(fullText);

    QTextBlockFormat fmt;
    // The QTextLayout reports left-aligned line positions; the horizontal
    // alignment is applied as an explicit shift below so the result matches the
    // QML Text horizontalAlignment for each wrapped visual line.
    // When a fixed line height is supplied, apply it so the measured lineTopY
    // matches a QML Text rendered with the same fixed line height. This makes
    // wrapped visual lines spaced apart enough for romaji to sit in the gap
    // above each line without overlapping the line above.
    fmt.setAlignment(Qt::AlignLeft);
    if (lineHeight > 0) {
        fmt.setLineHeight(lineHeight, QTextBlockFormat::FixedHeight);
    }
    cursor.setBlockFormat(fmt);

    QTextBlock block = doc.firstBlock();
    // Force the layout so line information is available.
    doc.documentLayout()->blockBoundingRect(block);
    QTextLayout *layout = block.layout();
    if (!layout || layout->lineCount() <= 0) {
        return result;
    }

    // Find the visual line whose character range holds the span start.
    int lineIndex = -1;
    for (int i = 0; i < layout->lineCount(); ++i) {
        const int lineStart = layout->lineAt(i).textStart();
        const int lineEnd = (i + 1 < layout->lineCount())
                                ? layout->lineAt(i + 1).textStart()
                                : fullText.size();
        if (offset >= lineStart && offset < lineEnd) {
            lineIndex = i;
            break;
        }
    }
    if (lineIndex < 0) {
        lineIndex = layout->lineCount() - 1;
    }

    const QTextLine line = layout->lineAt(lineIndex);
    const int lineStartChar = line.textStart();

    const qreal naturalLineWidth = line.naturalTextWidth();
    qreal shift = 0.0;
    if (horizontalAlignment == Center) {
        shift = (contentWidth - naturalLineWidth) / 2.0;
    } else if (horizontalAlignment == Right) {
        shift = contentWidth - naturalLineWidth;
    }

    // Span geometry from the laid-out line itself (cursor positions include
    // the actual glyph advances and wrap decisions), matching where QML Text
    // paints the characters. Only the part of the span on this visual line
    // contributes to the width when the span crosses a wrap.
    const int spanEndOnLine = qMin(offset + length, lineStartChar + line.textLength());
    const qreal spanStartX = shift + line.cursorToX(offset);
    const qreal spanEndX = shift + line.cursorToX(spanEndOnLine);
    const qreal spanWidth = spanEndX - spanStartX;
    const qreal centerX = spanStartX + spanWidth / 2.0;

    // QML Text positions visual line i at exactly y = i * lineHeight in
    // FixedHeight mode (setLineGeometry accumulates the fixed height per
    // line); a QTextDocument with FixedHeight instead adds the block's half
    // leading to every line position. Report the QML coordinate: the
    // accumulated fixed height, or the natural line position when no fixed
    // height is in use (the margin is zero, so accumulation matches QML).
    const qreal reportedLineHeight = lineHeight > 0 ? qreal(lineHeight) : line.height();
    const qreal lineTopY = lineHeight > 0 ? lineIndex * qreal(lineHeight)
                                          : line.position().y();

    result.insert(QStringLiteral("valid"), true);
    result.insert(QStringLiteral("centerX"), centerX);
    result.insert(QStringLiteral("lineTopY"), lineTopY);
    result.insert(QStringLiteral("lineHeight"), reportedLineHeight);
    result.insert(QStringLiteral("spanWidth"), spanWidth);
    result.insert(QStringLiteral("lineIndex"), lineIndex);
    return result;
}

QVariantMap RomajiAlignmentHelper::measureSpan(const QString &fullText, int offset, int length,
                                               int fontPixelSize, qreal contentWidth,
                                               int horizontalAlignment, bool bold,
                                               int lineHeight) const
{
    return RomajiAlignmentHelper::measureSpanImpl(fullText, offset, length,
                                                 fontPixelSize, contentWidth,
                                                 horizontalAlignment, bold,
                                                 lineHeight);
}
