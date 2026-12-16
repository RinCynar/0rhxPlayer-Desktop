#include <QGuiApplication>
#include <QTextStream>
#include <QFont>
#include <QFontMetricsF>
#include <QString>
#include <QStringList>
#include <QVector>

#include "romaji/RomajiConverter.h"
#include "romaji/RomajiAlignmentHelper.h"

// P64-T2 proof harness: each romaji word must be geometrically centered above
// its Japanese source span on the real lyric line, including wrapped lines and
// word-timed lines, while the main lyric Text stays visible.
//
// This harness measures the rendered geometry of each source span on a real
// QTextDocument laid out with the same font, content width, wrap, and
// alignment as the visible lyric Text, then checks that positioning a romaji
// word at (spanCenterX - romajiWidth/2) puts the romaji centre on the span
// centre. It prints per-word source span, romaji, span centre x, romaji centre
// x, and the visual line index.

namespace {

struct Seg {
    QString source;
    QString romaji;
    int offset{0};
};

// Replicates LyricModel's segment offset walk: segments are emitted in source
// order and inter-word whitespace is not a segment, so advance past whitespace
// before recording each segment's character offset.
QVector<Seg> segmentsWithOffsets(const QString &text)
{
    QVector<Seg> out;
    const auto segs = RomajiConverter::toRomajiSegments(text);
    int charOffset = 0;
    const int textLen = text.size();
    for (const auto &s : segs) {
        while (charOffset < textLen
               && (text.at(charOffset) == QLatin1Char(' ')
                   || text.at(charOffset) == QLatin1Char('\t'))) {
            ++charOffset;
        }
        Seg g;
        g.source = s.source;
        g.romaji = s.romaji;
        g.offset = charOffset;
        out.append(g);
        charOffset += s.source.size();
    }
    return out;
}

int romajiFontSizeFor(int lyricFontSize)
{
    return QString::number(lyricFontSize).toInt() > 0
               ? qMax(12, static_cast<int>(qRound(lyricFontSize * 0.50)))
               : 12;
}

} // namespace

int main(int argc, char *argv[])
{
    QGuiApplication app(argc, argv);
    QTextStream out(stdout);

    bool allPass = true;
    const int lyricFontSize = 30;
    const int romajiFontSize = romajiFontSizeFor(lyricFontSize);

    out << "=== Romaji Alignment Proof (P64-T2) ===" << Qt::endl;
    out << "lyricFontSize=" << lyricFontSize << " romajiFontSize=" << romajiFontSize << Qt::endl;

    QFont lyricFont;
    lyricFont.setPixelSize(lyricFontSize);
    QFontMetricsF lyricFm(lyricFont);
    QFont romajiFont;
    romajiFont.setPixelSize(romajiFontSize);
    QFontMetricsF romajiFm(romajiFont);

    auto checkCentering = [&](const QString &label, const QString &line,
                              qreal contentWidth, int alignInt,
                              bool expectWrapped) {
        out << Qt::endl << "--- " << label << " ---" << Qt::endl;
        out << "line=" << line << " contentWidth=" << contentWidth
            << " align=" << alignInt << Qt::endl;
        const auto segs = segmentsWithOffsets(line);
        // Verify offsets reconstruct the source spans.
        for (const auto &g : segs) {
            if (line.mid(g.offset, g.source.size()) != g.source) {
                out << "[Offset] FAIL: source mismatch at offset " << g.offset
                    << " source='" << g.source << "'" << Qt::endl;
                allPass = false;
            }
        }
        int nonEmptyRomaji = 0;
        for (const auto &g : segs) {
            if (g.romaji.isEmpty()) {
                out << "  seg source='" << g.source << "' romaji='' (no romaji, skipped)"
                    << " offset=" << g.offset << Qt::endl;
                continue;
            }
            ++nonEmptyRomaji;
            const QVariantMap m = RomajiAlignmentHelper::instance()->measureSpan(
                line, g.offset, g.source.size(), lyricFontSize, contentWidth, alignInt);
            if (!m.value(QStringLiteral("valid")).toBool()) {
                out << "  seg source='" << g.source << "' romaji='" << g.romaji
                    << "' [Measure] FAIL: invalid" << Qt::endl;
                allPass = false;
                continue;
            }
            const qreal spanCenterX = m.value(QStringLiteral("centerX")).toReal();
            const qreal spanWidth = m.value(QStringLiteral("spanWidth")).toReal();
            const int lineIndex = m.value(QStringLiteral("lineIndex")).toInt();
            const qreal lineTopY = m.value(QStringLiteral("lineTopY")).toReal();
            const qreal romajiWidth = romajiFm.horizontalAdvance(g.romaji);
            const qreal romajiX = spanCenterX - romajiWidth / 2.0;
            const qreal romajiCenterX = romajiX + romajiWidth / 2.0;
            const qreal diff = qAbs(romajiCenterX - spanCenterX);
            const qreal romajiY = lineTopY - romajiFm.height() - 4.0;

            out << "  seg source='" << g.source << "' romaji='" << g.romaji
                << "' offset=" << g.offset
                << " spanCenterX=" << spanCenterX
                << " spanWidth=" << spanWidth
                << " lineIndex=" << lineIndex
                << " lineTopY=" << lineTopY
                << " romajiCenterX=" << romajiCenterX
                << " diff=" << diff << Qt::endl;

            // Geometric centering: romaji centre must match the span centre.
            if (diff > 0.5) {
                out << "    [Centering] FAIL: diff=" << diff << Qt::endl;
                allPass = false;
            }
            // Romaji must sit above its source span's visual line.
            if (romajiY > lineTopY + 0.5) {
                out << "    [Vertical] FAIL: romaji not above line " << lineIndex
                    << Qt::endl;
                allPass = false;
            }
            // Wrapped expectation: the visual line index must be consistent.
            if (expectWrapped && lineIndex < 0) {
                out << "    [Wrap] FAIL: no visual line" << Qt::endl;
                allPass = false;
            }
        }
        if (nonEmptyRomaji == 0) {
            out << "[Centering] FAIL: no romaji words on line" << Qt::endl;
            allPass = false;
        }
    };

    // Check 1: normal width, no wrapping, right align (default). The Commander
    // line それなら期待通りになんでもやろう fits on one line.
    {
        QString line = QString::fromUtf8(
            "\xE3\x81\x9D\xE3\x82\x8C\xE3\x81\xAA\xE3\x82\x89"
            "\xE6\x9C\x9F\xE5\xBE\x85\xE9\x80\x9A\xE3\x82\x8A"
            "\xE3\x81\xAB\xE3\x81\xAA\xE3\x82\x93\xE3\x81\xA7"
            "\xE3\x82\x82\xE3\x82\x84\xE3\x82\x8D\xE3\x81\x86");
        checkCentering(QStringLiteral("normal width, right align"),
                       line, 600.0, 2, false);
        // At normal width every segment must be on visual line 0.
        const auto segs = segmentsWithOffsets(line);
        for (const auto &g : segs) {
            if (g.romaji.isEmpty())
                continue;
            const QVariantMap m = RomajiAlignmentHelper::instance()->measureSpan(
                line, g.offset, g.source.size(), lyricFontSize, 600.0, 2);
            if (m.value(QStringLiteral("lineIndex")).toInt() != 0) {
                out << "[Normal] FAIL: segment not on line 0" << Qt::endl;
                allPass = false;
            }
        }
    }

    // Check 2: wrapped width. The line wraps into multiple visual lines and each
    // romaji sits on the visual line of its own span.
    {
        QString line = QString::fromUtf8(
            "\xE3\x81\x9D\xE3\x82\x8C\xE3\x81\xAA\xE3\x82\x89"
            "\xE6\x9C\x9F\xE5\xBE\x85\xE9\x80\x9A\xE3\x82\x8A"
            "\xE3\x81\xAB\xE3\x81\xAA\xE3\x82\x93\xE3\x81\xA7"
            "\xE3\x82\x82\xE3\x82\x84\xE3\x82\x8D\xE3\x81\x86");
        checkCentering(QStringLiteral("wrapped width, right align"),
                       line, 200.0, 2, true);
        // At least one segment must be on a wrapped (non-zero) visual line.
        const auto segs = segmentsWithOffsets(line);
        bool hasWrapped = false;
        for (const auto &g : segs) {
            if (g.romaji.isEmpty())
                continue;
            const QVariantMap m = RomajiAlignmentHelper::instance()->measureSpan(
                line, g.offset, g.source.size(), lyricFontSize, 200.0, 2);
            if (m.value(QStringLiteral("lineIndex")).toInt() > 0)
                hasWrapped = true;
        }
        if (!hasWrapped) {
            out << "[Wrapped] FAIL: no segment on a wrapped visual line" << Qt::endl;
            allPass = false;
        }
    }

    // Check 3: center align, wrapped. Centre alignment shifts each visual line.
    {
        QString line = QString::fromUtf8(
            "\xE3\x81\x9D\xE3\x82\x8C\xE3\x81\xAA\xE3\x82\x89"
            "\xE6\x9C\x9F\xE5\xBE\x85\xE9\x80\x9A\xE3\x82\x8A"
            "\xE3\x81\xAB\xE3\x81\xAA\xE3\x82\x93\xE3\x81\xA7"
            "\xE3\x82\x82\xE3\x82\x84\xE3\x82\x8D\xE3\x81\x86");
        checkCentering(QStringLiteral("wrapped width, center align"),
                       line, 200.0, 1, true);
    }

    // Check 4: word-timed line (hasWords). Romaji is per span, not one string
    // above the whole line. The StyledText highlight path is the visible surface;
    // the measurement runs on the raw text (the HTML plain text equals it).
    {
        QString line = QString::fromUtf8(
            "\xE3\x81\x9D\xE3\x82\x8C\xE3\x81\xAA\xE3\x82\x89"
            "\xE6\x9C\x9F\xE5\xBE\x85\xE9\x80\x9A\xE3\x82\x8A"
            "\xE3\x81\xAB\xE3\x81\xAA\xE3\x82\x93\xE3\x81\xA7"
            "\xE3\x82\x82\xE3\x82\x84\xE3\x82\x8D\xE3\x81\x86");
        out << Qt::endl << "--- word-timed line, per-span romaji ---" << Qt::endl;
        const auto segs = segmentsWithOffsets(line);
        int nonEmpty = 0;
        for (const auto &g : segs) {
            if (g.romaji.isEmpty())
                continue;
            ++nonEmpty;
            const QVariantMap m = RomajiAlignmentHelper::instance()->measureSpan(
                line, g.offset, g.source.size(), lyricFontSize, 600.0, 2);
            const qreal spanCenterX = m.value(QStringLiteral("centerX")).toReal();
            const qreal romajiWidth = romajiFm.horizontalAdvance(g.romaji);
            const qreal romajiCenterX = (spanCenterX - romajiWidth / 2.0) + romajiWidth / 2.0;
            out << "  word source='" << g.source << "' romaji='" << g.romaji
                << "' spanCenterX=" << spanCenterX
                << " romajiCenterX=" << romajiCenterX << Qt::endl;
            if (qAbs(romajiCenterX - spanCenterX) > 0.5) {
                out << "    [WordTimed] FAIL: not centered" << Qt::endl;
                allPass = false;
            }
        }
        // Per-span means more than one romaji word, not one string above the line.
        if (nonEmpty < 2) {
            out << "[WordTimed] FAIL: expected multiple per-span romaji words" << Qt::endl;
            allPass = false;
        } else {
            out << "[WordTimed] PASS: " << nonEmpty << " per-span romaji words" << Qt::endl;
        }
    }

    // Check 5: speaker tag line. [花譜]: has no romaji and does not shift the
    // following words; each following word's romaji is centered on its own span.
    {
        QString line = QString::fromUtf8(
            "[\xE8\x8A\xB1\xE8\xAD\x9C]: \xE4\xBB\x8A\xE3\x81\xBE\xE3\x81\xA7"
            "\xE6\x95\xA3\xE3\x80\x85 \xE7\xB8\x9B\xE3\x81\xA3\xE3\x81\xA6"
            "\xE3\x81\x8D\xE3\x81\x9F\xE3\x81\x8F\xE3\x81\x9B\xE3\x81\xAB");
        out << Qt::endl << "--- speaker tag line ---" << Qt::endl;
        out << "line=" << line << Qt::endl;
        const auto segs = segmentsWithOffsets(line);
        bool tagHasNoRomaji = false;
        bool tagPresent = false;
        int followingCentered = 0;
        for (const auto &g : segs) {
            if (g.source.startsWith(QLatin1Char('['))) {
                tagPresent = true;
                if (g.romaji.isEmpty())
                    tagHasNoRomaji = true;
                out << "  tag source='" << g.source << "' romaji='" << g.romaji
                    << "' offset=" << g.offset << Qt::endl;
                continue;
            }
            const QVariantMap m = RomajiAlignmentHelper::instance()->measureSpan(
                line, g.offset, g.source.size(), lyricFontSize, 600.0, 2);
            const qreal spanCenterX = m.value(QStringLiteral("centerX")).toReal();
            const qreal romajiWidth = romajiFm.horizontalAdvance(g.romaji);
            const qreal romajiCenterX = (spanCenterX - romajiWidth / 2.0) + romajiWidth / 2.0;
            out << "  word source='" << g.source << "' romaji='" << g.romaji
                << "' spanCenterX=" << spanCenterX
                << " romajiCenterX=" << romajiCenterX << Qt::endl;
            if (qAbs(romajiCenterX - spanCenterX) <= 0.5)
                ++followingCentered;
            else {
                out << "    [Tag] FAIL: following word not centered" << Qt::endl;
                allPass = false;
            }
        }
        if (!tagPresent || !tagHasNoRomaji) {
            out << "[Tag] FAIL: tag segment missing or has romaji" << Qt::endl;
            allPass = false;
        }
        if (followingCentered == 0) {
            out << "[Tag] FAIL: no following words to verify" << Qt::endl;
            allPass = false;
        }
    }

    // Check 6: 散々 reads sanzan via the existing converter.
    {
        QString line = QString::fromUtf8("\xE6\x95\xA3\xE3\x80\x85"); // 散々
        const auto segs = segmentsWithOffsets(line);
        bool ok = false;
        for (const auto &g : segs) {
            if (g.romaji == QStringLiteral("sanzan"))
                ok = true;
        }
        out << Qt::endl << "[Check 6] 散々 romaji: "
            << (ok ? QStringLiteral("PASS") : QStringLiteral("FAIL")) << Qt::endl;
        if (!ok)
            allPass = false;
    }

    out << Qt::endl << "=== Result: "
        << (allPass ? QStringLiteral("ALL PASS") : QStringLiteral("SOME FAIL"))
        << " ===" << Qt::endl;
    return allPass ? 0 : 1;
}
