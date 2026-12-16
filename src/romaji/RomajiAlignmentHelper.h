#pragma once

#include <QObject>
#include <QVariantMap>

// RomajiAlignmentHelper: measures the rendered geometry of a source span on a
// real lyric text line so each romaji word can be positioned geometrically
// centered above its matching Japanese span.
//
// The measurement uses a QTextDocument laid out with the same font, content
// width, wrap behaviour, and horizontal alignment as the visible lyric Text, so
// the computed span centre matches the position the span actually renders at on
// the real line. This replaces any duplicated Flow of cells that would hide the
// main lyric Text.
class RomajiAlignmentHelper : public QObject
{
    Q_OBJECT

public:
    explicit RomajiAlignmentHelper(QObject *parent = nullptr);

    // Singleton accessor for QML registration.
    static RomajiAlignmentHelper *instance();

    // Horizontal alignment values mirror QML Text.AlignLeft / AlignHCenter /
    // AlignRight so the caller can pass the Text item's alignment directly.
    enum HorizontalAlignment {
        Left = 0,
        Center = 1,
        Right = 2
    };
    Q_ENUM(HorizontalAlignment)

    // Measures the span [offset, offset + length) of fullText laid out with
    // fontPixelSize at contentWidth, wrapped, and aligned per horizontalAlignment.
    // The font uses the application's default family; bold is applied when
    // bold is true (the active lyric line is bold).
    // When lineHeight > 0 the measurement document uses a fixed line height of
    // that many pixels, matching a QML Text with lineHeightMode FixedHeight and
    // the same lineHeight value. This is required so the reported lineTopY for a
    // wrapped visual line matches the actual rendered position when the lyric
    // Text uses extra line spacing to make room for romaji above each line.
    // Returns a map with:
    //   valid      - false when the span is out of range or empty
    //   centerX   - x-centre of the span relative to the text content left edge
    //   lineTopY  - y of the top of the visual line holding the span start
    //   lineHeight- height of that visual line
    //   spanWidth - rendered width of the span
    //   lineIndex - index of the visual line holding the span start
    Q_INVOKABLE QVariantMap measureSpan(const QString &fullText, int offset, int length,
                                        int fontPixelSize, qreal contentWidth,
                                        int horizontalAlignment, bool bold = false,
                                        int lineHeight = 0) const;

private:
    static QVariantMap measureSpanImpl(const QString &fullText, int offset, int length,
                                       int fontPixelSize, qreal contentWidth,
                                       int horizontalAlignment, bool bold,
                                       int lineHeight);
};
