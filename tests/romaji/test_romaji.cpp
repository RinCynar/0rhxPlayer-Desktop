#include <QCoreApplication>
#include <QTextStream>
#include <QFile>
#include <QString>
#include <QStringList>

#include "romaji/RomajiConverter.h"

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);

    QTextStream out(stdout);
    // Qt 6 QTextStream defaults to UTF-8.

    bool allPass = true;

    out << "=== Romaji Converter Test (P57-T2) ===" << Qt::endl;

    // Helper: check that a token appears as a whitespace-separated word.
    auto hasToken = [](const QString &s, const QString &token) {
        return s.split(QLatin1Char(' '), Qt::SkipEmptyParts).contains(token);
    };
    auto noToken = [&hasToken](const QString &s, const QString &token) {
        return !hasToken(s, token);
    };

    // Check 1: kanji+kana line splits at the standalone particle で.
    // Input: 東京で会おう  ->  tōkyō de aō
    //   東京 (compound, on-readings): 東=トウ->tō, 京=キョウ->kyō
    //   で (standalone particle): de
    //   会おう: 会 (single, kun あ) + おう (long-vowel o+u): aō
    {
        QString input = QString::fromUtf8(
            "\xE6\x9D\xB1\xE4\xBA\xAC\xE3\x81\xA7\xE4\xBC\x9A\xE3\x81\x8A\xE3\x81\x86");
        QString expected;
        expected.append(QLatin1Char('t')).append(QChar(0x014D))
            .append(QLatin1Char('k')).append(QLatin1Char('y')).append(QChar(0x014D))
            .append(QLatin1Char(' '))
            .append(QLatin1Char('d')).append(QLatin1Char('e'))
            .append(QLatin1Char(' '))
            .append(QLatin1Char('a')).append(QChar(0x014D));
        QString actual = RomajiConverter::toRomaji(input);
        out << "[Check 1] Kanji+Kana: input=" << input
            << " expected=" << expected
            << " actual=" << actual << Qt::endl;
        if (actual != expected) {
            out << "[Check 1] FAIL" << Qt::endl;
            allPass = false;
        } else {
            out << "[Check 1] PASS" << Qt::endl;
        }
    }

    // Check 2: kana-only line, particle chars inside a word stay glued.
    // Input: こんにちは  ->  konnichiha  (は stays ha, no split)
    {
        QString input = QString::fromUtf8(
            "\xE3\x81\x93\xE3\x82\x93\xE3\x81\xAB\xE3\x81\xA1\xE3\x81\xAF");
        QString expected = QString::fromLatin1("konnichiha");
        QString actual = RomajiConverter::toRomaji(input);
        out << "[Check 2] Kana-only: input=" << input
            << " expected=" << expected
            << " actual=" << actual << Qt::endl;
        if (actual != expected) {
            out << "[Check 2] FAIL" << Qt::endl;
            allPass = false;
        } else {
            out << "[Check 2] PASS" << Qt::endl;
        }
    }

    // Check 2b: katakana with gemination (small tsu) and long vowel mark.
    // Input: シャッター  ->  shattā
    {
        QString input = QString::fromUtf8(
            "\xE3\x82\xB7\xE3\x83\xA3\xE3\x83\x83\xE3\x82\xBF\xE3\x83\xBC");
        QString expected;
        expected.append(QLatin1Char('s')).append(QLatin1Char('h')).append(QLatin1Char('a'))
            .append(QLatin1Char('t')).append(QLatin1Char('t'))
            .append(QChar(0x0101));
        QString actual = RomajiConverter::toRomaji(input);
        out << "[Check 2b] Katakana extended: input=" << input
            << " expected=" << expected
            << " actual=" << actual << Qt::endl;
        if (actual != expected) {
            out << "[Check 2b] FAIL" << Qt::endl;
            allPass = false;
        } else {
            out << "[Check 2b] PASS" << Qt::endl;
        }
    }

    // Check 2c: は at the start of a word stays ha, no split, no wa.
    // Input: はじめ  ->  hajime
    {
        QString input = QString(QChar(0x306F)) + QString(QChar(0x3058))
            + QString(QChar(0x3081));
        QString expected = QString::fromLatin1("hajime");
        QString actual = RomajiConverter::toRomaji(input);
        out << "[Check 2c] は inside word: input=" << input
            << " expected=" << expected
            << " actual=" << actual << Qt::endl;
        if (actual != expected) {
            out << "[Check 2c] FAIL" << Qt::endl;
            allPass = false;
        } else {
            out << "[Check 2c] PASS" << Qt::endl;
        }
    }

    // Check 2d: は and よ inside a kana word stay glued (no split, no wa).
    // Input: おはよう  ->  ohayō
    {
        QString input = QString(QChar(0x304A)) + QString(QChar(0x306F))
            + QString(QChar(0x3088)) + QString(QChar(0x3046));
        QString expected;
        expected.append(QLatin1Char('o')).append(QLatin1Char('h')).append(QLatin1Char('a'))
            .append(QLatin1Char('y')).append(QChar(0x014D));
        QString actual = RomajiConverter::toRomaji(input);
        out << "[Check 2d] Kana word with particle chars: input=" << input
            << " expected=" << expected
            << " actual=" << actual << Qt::endl;
        if (actual != expected) {
            out << "[Check 2d] FAIL" << Qt::endl;
            allPass = false;
        } else {
            out << "[Check 2d] PASS" << Qt::endl;
        }
    }

    // Check 3a: pure Chinese line reported as no kana.
    {
        QString input = QString::fromUtf8("\xE4\xBD\xA0\xE5\xA5\xBD\xE4\xB8\x96\xE7\x95\x8C");
        bool hasKana = RomajiConverter::containsKana(input);
        out << "[Check 3a] Pure Chinese: input=" << input
            << " containsKana=" << (hasKana ? QStringLiteral("true") : QStringLiteral("false"))
            << Qt::endl;
        if (hasKana) {
            out << "[Check 3a] FAIL: expected no kana" << Qt::endl;
            allPass = false;
        } else {
            out << "[Check 3a] PASS" << Qt::endl;
        }
    }

    // Check 3b: pure English line reported as no kana.
    {
        QString input = QString::fromLatin1("Hello world");
        bool hasKana = RomajiConverter::containsKana(input);
        out << "[Check 3b] Pure English: input=" << input
            << " containsKana=" << (hasKana ? QStringLiteral("true") : QStringLiteral("false"))
            << Qt::endl;
        if (hasKana) {
            out << "[Check 3b] FAIL: expected no kana" << Qt::endl;
            allPass = false;
        } else {
            out << "[Check 3b] PASS" << Qt::endl;
        }
    }

    // Check 3c: pure English converts equal to the input.
    {
        QString input = QString::fromLatin1("Hello world");
        QString actual = RomajiConverter::toRomaji(input);
        out << "[Check 3c] Pure English conversion: input=" << input
            << " actual=" << actual << Qt::endl;
        if (actual != input) {
            out << "[Check 3c] FAIL" << Qt::endl;
            allPass = false;
        } else {
            out << "[Check 3c] PASS" << Qt::endl;
        }
    }

    // Check 3d: pure Chinese does not gain ASCII spaces.
    {
        QString input = QString::fromUtf8("\xE4\xBD\xA0\xE5\xA5\xBD\xE4\xB8\x96\xE7\x95\x8C");
        QString actual = RomajiConverter::toRomaji(input);
        bool hasSpace = actual.contains(QLatin1Char(' '));
        out << "[Check 3d] Pure Chinese no spaces: input=" << input
            << " actual=" << actual
            << " hasSpace=" << (hasSpace ? QStringLiteral("true") : QStringLiteral("false"))
            << Qt::endl;
        if (hasSpace) {
            out << "[Check 3d] FAIL: gained ASCII space" << Qt::endl;
            allPass = false;
        } else {
            out << "[Check 3d] PASS" << Qt::endl;
        }
    }

    // Check 4: sample line splits on standalone particles.
    // Input: 午前零時の通知が誰かを嘲笑う
    //   午前零時 -> gozenrēji, の -> no, 通知 -> tsūchi, が -> ga,
    //   誰か -> dareka, を -> wo, 嘲笑う -> azawarau (word dict reading)
    // Expected: gozenrēji no tsūchi ga dareka wo azawarau
    {
        QString input = QString::fromUtf8(
            "\xE5\x8D\x88\xE5\x89\x8D\xE9\x9B\xB6\xE6\x99\x82"
            "\xE3\x81\xAE\xE9\x80\x9A\xE7\x9F\xA5\xE3\x81\x8C"
            "\xE8\xAA\xB0\xE3\x81\x8B\xE3\x82\x92"
            "\xE5\x98\xB2\xE7\xAC\x91\xE3\x81\x86");
        QString expected;
        expected.append(QLatin1Char('g')).append(QLatin1Char('o')).append(QLatin1Char('z'))
            .append(QLatin1Char('e')).append(QLatin1Char('n')).append(QLatin1Char('r'))
            .append(QChar(0x0113))  // ē
            .append(QLatin1Char('j')).append(QLatin1Char('i'))
            .append(QLatin1Char(' '))
            .append(QLatin1String("no"))
            .append(QLatin1Char(' '))
            .append(QLatin1Char('t')).append(QLatin1Char('s'))
            .append(QChar(0x016B))  // ū
            .append(QLatin1String("chi"))
            .append(QLatin1Char(' '))
            .append(QLatin1String("ga"))
            .append(QLatin1Char(' '))
            .append(QLatin1String("dareka"))
            .append(QLatin1Char(' '))
            .append(QLatin1String("wo"))
            .append(QLatin1Char(' '))
            .append(QLatin1String("azawarau"));
        QString actual = RomajiConverter::toRomaji(input);
        out << "[Check 4] Sample line: input=" << input
            << " expected=" << expected
            << " actual=" << actual << Qt::endl;
        if (actual != expected) {
            out << "[Check 4] FAIL" << Qt::endl;
            allPass = false;
        } else {
            out << "[Check 4] PASS" << Qt::endl;
        }
    }

    // Check 5: dictionary bundled and loadable.
    // Evidence A: the qrc resource path is accessible at runtime.
    // Evidence B: a known kanji converts, proving the dictionary loaded.
    {
        QFile dictFile(QStringLiteral(":/assets/dictionary/kanji_readings.txt"));
        bool accessible = dictFile.open(QIODevice::ReadOnly);
        out << "[Check 5] Dictionary qrc resource accessible:"
            << (accessible ? QStringLiteral("true") : QStringLiteral("false")) << Qt::endl;
        if (!accessible) {
            out << "[Check 5] FAIL: qrc resource not accessible" << Qt::endl;
            allPass = false;
        }
        dictFile.close();

        QString touRomaji = RomajiConverter::kanjiToRomaji(QChar(0x6771)); // 東
        // Single kanji uses kun-reading ひがし -> higashi
        QString expectedTou = QString::fromLatin1("higashi");
        out << "[Check 5] Kanji 東 conversion: expected=" << expectedTou
            << " actual=" << touRomaji << Qt::endl;
        if (touRomaji != expectedTou) {
            out << "[Check 5] FAIL: dictionary not loadable" << Qt::endl;
            allPass = false;
        } else {
            out << "[Check 5] PASS: dictionary bundled and loadable" << Qt::endl;
        }
    }

    // Check 6: は as a standalone particle between content words is wa, not ha.
    // Input: 私は学生  ->  whitespace-separated tokens include "wa", not "ha".
    {
        QString input = QString(QChar(0x79C1)) + QString(QChar(0x306F))
            + QString(QChar(0x5B66)) + QString(QChar(0x751F));
        QString actual = RomajiConverter::toRomaji(input);
        out << "[Check 6] は particle: input=" << input
            << " actual=" << actual << Qt::endl;
        if (hasToken(actual, QStringLiteral("wa")) && noToken(actual, QStringLiteral("ha"))) {
            out << "[Check 6] PASS" << Qt::endl;
        } else {
            out << "[Check 6] FAIL" << Qt::endl;
            allPass = false;
        }
    }

    // Check 7: every standalone particle is its own whitespace-separated token.
    // The content word 東 converts to "higashi". Each particle is placed
    // between two 東 so it sits on a word boundary.
    {
        struct ParticleCase {
            QString particle;
            QString romaji;
        };
        const ParticleCase cases[] = {
            {QString(QChar(0x306B)), QStringLiteral("ni")},   // に
            {QString(QChar(0x3068)), QStringLiteral("to")},   // と
            {QString(QChar(0x3082)), QStringLiteral("mo")},   // も
            {QString(QChar(0x3078)), QStringLiteral("he")},   // へ
            {QString(QChar(0x3084)), QStringLiteral("ya")},   // や
            {QString(QChar(0x304B)) + QString(QChar(0x3089)), QStringLiteral("kara")}, // から
            {QString(QChar(0x307E)) + QString(QChar(0x3067)), QStringLiteral("made")}, // まで
            {QString(QChar(0x3088)) + QString(QChar(0x308A)), QStringLiteral("yori")}, // より
            {QString(QChar(0x3063)) + QString(QChar(0x3066)), QStringLiteral("tte")},  // って
            {QString(QChar(0x306D)), QStringLiteral("ne")},   // ね
            {QString(QChar(0x3088)), QStringLiteral("yo")},   // よ
            {QString(QChar(0x308F)), QStringLiteral("wa")},   // わ
        };
        const QString east = QString(QChar(0x6771)); // 東
        for (const auto &pc : cases) {
            QString input = east + pc.particle + east;
            QString actual = RomajiConverter::toRomaji(input);
            out << "[Check 7] Particle " << pc.particle
                << ": input=" << input
                << " actual=" << actual << Qt::endl;
            if (hasToken(actual, pc.romaji)) {
                out << "[Check 7] PASS for " << pc.particle << Qt::endl;
            } else {
                out << "[Check 7] FAIL for " << pc.particle << Qt::endl;
                allPass = false;
            }
        }
    }

    // Check 8: existing punctuation is preserved in the output.
    // Input: 東、と東  ->  the 、 stays in the converted string.
    {
        QString input = QString(QChar(0x6771)) + QString(QChar(0x3001))
            + QString(QChar(0x3068)) + QString(QChar(0x6771));
        QString actual = RomajiConverter::toRomaji(input);
        out << "[Check 8] Punctuation: input=" << input
            << " actual=" << actual << Qt::endl;
        if (actual.contains(QChar(0x3001))) {
            out << "[Check 8] PASS" << Qt::endl;
        } else {
            out << "[Check 8] FAIL: 、 dropped" << Qt::endl;
            allPass = false;
        }
    }

    // Check 9 (P63-T1): Commander sample a - metadata tag segments must not
    // leak into the romaji, and the katakana タ must convert (never raw).
    // Input: "[ kafu]： ima made chiタ shiba tte kitakuseni"
    {
        QString input = QString::fromUtf8(
            "[ kafu]\xEF\xBC\x9A ima made chi\xE3\x82\xBF shiba tte kitakuseni");
        QString actual = RomajiConverter::toRomaji(input);
        out << "[Check 9] Tag strip + katakana: input=" << input
            << " actual=" << actual << Qt::endl;
        bool ok = !actual.contains(QStringLiteral("[ kafu]"))
            && !actual.contains(QChar(0xFF1A))
            && !actual.contains(QChar(0x30BF));
        // タ must appear as "ta": the segment "chiタ" converts to "chita".
        ok = ok && hasToken(actual, QStringLiteral("chita"));
        if (ok) {
            out << "[Check 9] PASS" << Qt::endl;
        } else {
            out << "[Check 9] FAIL" << Qt::endl;
            allPass = false;
        }
    }

    // Check 10 (P63-T1): Commander sample b - "[花譜]: 今まで散々 縛ってきたたくせに"
    // must not leak the bracketed tag or its colon into the romaji.
    {
        QString input = QString::fromUtf8(
            "[\xE8\x8A\xB1\xE8\xAD\x9C]: \xE4\xBB\x8A\xE3\x81\xBE\xE3\x81\xA7"
            "\xE6\x95\xA3\xE3\x80\x85 \xE7\xB8\x9B\xE3\x81\xA3\xE3\x81\xA6"
            "\xE3\x81\x8D\xE3\x81\x9F\xE3\x81\x8F\xE3\x81\x9B\xE3\x81\xAB");
        QString actual = RomajiConverter::toRomaji(input);
        out << "[Check 10] Tag strip: input=" << input
            << " actual=" << actual << Qt::endl;
        bool ok = !actual.contains(QStringLiteral("[\xE8\x8A\xB1\xE8\xAD\x9C]"))
            && !actual.contains(QLatin1Char(':'))
            && !actual.contains(QChar(0x82B1))
            && !actual.contains(QChar(0x8AD));
        if (ok) {
            out << "[Check 10] PASS" << Qt::endl;
        } else {
            out << "[Check 10] FAIL" << Qt::endl;
            allPass = false;
        }
    }

    // Check 11 (P63-T1): the iteration mark 々 converts to the preceding
    // kanji's reading with a voiced first consonant (rendaku), never raw.
    // 人々 -> hitobito, 方々 -> katagata, 国々 -> kuniguni.
    {
        struct IterCase { QString input; QString expected; };
        const IterCase cases[] = {
            {QString(QChar(0x4EBA)) + QString(QChar(0x3005)),
             QStringLiteral("hitobito")},                                   // 人々
            {QString(QChar(0x65B9)) + QString(QChar(0x3005)),
             QStringLiteral("katagata")},                                   // 方々
            {QString(QChar(0x56FD)) + QString(QChar(0x3005)),
             QStringLiteral("kuniguni")},                                   // 国々
        };
        for (const auto &c : cases) {
            QString actual = RomajiConverter::toRomaji(c.input);
            out << "[Check 11] Iteration mark: input=" << c.input
                << " expected=" << c.expected
                << " actual=" << actual << Qt::endl;
            if (actual != c.expected) {
                out << "[Check 11] FAIL" << Qt::endl;
                allPass = false;
            } else {
                out << "[Check 11] PASS" << Qt::endl;
            }
        }
        // A lone 々 with no preceding kanji is omitted, never raw.
        QString lone = RomajiConverter::toRomaji(QString(QChar(0x3005)));
        out << "[Check 11] Lone iteration mark: actual='" << lone << "'" << Qt::endl;
        if (!lone.isEmpty()) {
            out << "[Check 11] FAIL: lone mark emitted" << Qt::endl;
            allPass = false;
        } else {
            out << "[Check 11] PASS" << Qt::endl;
        }
    }

    // Check 12 (P63-T1): undictionaryed and unmapped content is omitted
    // deterministically; no raw source character is ever emitted.
    {
        // U+303F is a kana-range codepoint with no table entry; the halfwidth
        // voiced sound mark U+FF9E is kana but unmapped. Both must be omitted.
        QString kana = QString(QChar(0xFF9E)); // ゛ halfwidth voiced mark
        QString actual = RomajiConverter::kanaToRomaji(kana);
        out << "[Check 12] Unmapped kana omitted: actual='" << actual << "'" << Qt::endl;
        if (!actual.isEmpty()) {
            out << "[Check 12] FAIL: unmapped kana emitted raw" << Qt::endl;
            allPass = false;
        } else {
            out << "[Check 12] PASS" << Qt::endl;
        }

        // A kanji outside the dictionary (U+9FFF is in range; use an unassigned
        // CJK codepoint U+9FFD if absent, else any codepoint without a reading)
        // must be omitted. Verify with a codepoint the dictionary lacks.
        QChar kanji(0x9FFD);
        QString reading = RomajiConverter::kanjiToRomaji(kanji);
        QString runResult = RomajiConverter::kanjiRunToRomaji(QString(kanji));
        out << "[Check 12] Undictionaryed kanji: kanjiToRomaji='" << reading
            << "' kanjiRunToRomaji='" << runResult << "'" << Qt::endl;
        if (!reading.isEmpty() || !runResult.isEmpty()) {
            out << "[Check 12] FAIL: undictionaryed kanji emitted" << Qt::endl;
            allPass = false;
        } else {
            out << "[Check 12] PASS" << Qt::endl;
        }
    }

    // Check 13 (P63-T1): per-word segment alignment. Each source segment maps
    // to its own romaji segment, in source order, so the romaji can be placed
    // above the matching Japanese word.
    {
        // "午前零時の通知が誰かを嘲笑う" splits into 7 aligned segments.
        QString input = QString::fromUtf8(
            "\xE5\x8D\x88\xE5\x89\x8D\xE9\x9B\xB6\xE6\x99\x82"
            "\xE3\x81\xAE\xE9\x80\x9A\xE7\x9F\xA5\xE3\x81\x8C"
            "\xE8\xAA\xB0\xE3\x81\x8B\xE3\x82\x92"
            "\xE5\x98\xB2\xE7\xAC\x91\xE3\x81\x86");
        QVector<RomajiConverter::RomajiSegment> segs =
            RomajiConverter::toRomajiSegments(input);
        QStringList sources, romajis;
        for (const auto &s : segs) {
            sources << s.source;
            romajis << s.romaji;
        }
        out << "[Check 13] Segments sources=" << sources.join(QLatin1Char('|'))
            << " romaji=" << romajis.join(QLatin1Char('|')) << Qt::endl;
        // Concatenating the segment sources must reproduce the input (this
        // sample has no inter-word whitespace).
        QString rejoined;
        for (const auto &s : segs)
            rejoined += s.source;
        bool ok = rejoined == input;
        // Each romaji segment must be non-empty.
        for (const auto &s : segs)
            ok = ok && !s.romaji.isEmpty();
        // Particle segments present: の->no, が->ga, を->wo.
        ok = ok && romajis.contains(QStringLiteral("no"))
            && romajis.contains(QStringLiteral("ga"))
            && romajis.contains(QStringLiteral("wo"));
        if (ok) {
            out << "[Check 13] PASS" << Qt::endl;
        } else {
            out << "[Check 13] FAIL" << Qt::endl;
            allPass = false;
        }
    }

    // Check 14 (P63-T1): segment alignment for the Commander samples. Tag
    // segments are kept as source segments (the Japanese line renders
    // unchanged) but carry empty romaji.
    {
        QString input = QString::fromUtf8(
            "[\xE8\x8A\xB1\xE8\xAD\x9C]: \xE4\xBB\x8A\xE3\x81\xBE\xE3\x81\xA7"
            "\xE6\x95\xA3\xE3\x80\x85 \xE7\xB8\x9B\xE3\x81\xA3\xE3\x81\xA6"
            "\xE3\x81\x8D\xE3\x81\x9F\xE3\x81\x8F\xE3\x81\x9B\xE3\x81\xAB");
        QVector<RomajiConverter::RomajiSegment> segs =
            RomajiConverter::toRomajiSegments(input);
        // Inter-word whitespace is not emitted as a segment (it becomes cell
        // spacing in the layout), so compare against the input without spaces.
        QString rejoined;
        QString inputNoSpace = input;
        inputNoSpace.remove(QLatin1Char(' '));
        for (const auto &s : segs)
            rejoined += s.source;
        bool ok = rejoined == inputNoSpace;
        // The tag segment must have empty romaji.
        for (const auto &s : segs) {
            if (s.source.startsWith(QLatin1Char('[')))
                ok = ok && s.romaji.isEmpty();
        }
        // Every non-tag segment must have non-empty romaji.
        for (const auto &s : segs) {
            if (!s.source.startsWith(QLatin1Char('[')))
                ok = ok && !s.romaji.isEmpty();
        }
        out << "[Check 14] Segments b: count=" << segs.size()
            << " rejoined=" << (rejoined == inputNoSpace ? QStringLiteral("ok") : QStringLiteral("MISMATCH")) << Qt::endl;
        for (const auto &s : segs)
            out << "    seg source='" << s.source << "' romaji='" << s.romaji << "'" << Qt::endl;
        if (ok) {
            out << "[Check 14] PASS" << Qt::endl;
        } else {
            out << "[Check 14] FAIL" << Qt::endl;
            allPass = false;
        }
    }

    // Check 15: 散々 resolves via the word dictionary to sanzan, not the
    // per-character iteration-mark fallback (which would give chiji).
    {
        QString input = QString::fromUtf8("\xE6\x95\xA3\xE3\x80\x85"); // 散々
        QString wordReading = RomajiConverter::lookupWordReading(input);
        out << "[Check 15] Word dictionary 散々: input=" << input
            << " wordReading='" << wordReading << "'" << Qt::endl;
        if (wordReading != QStringLiteral("さんざん")) {
            out << "[Check 15] FAIL: 散々 not sanzan in word dictionary" << Qt::endl;
            allPass = false;
        }
        QString actual = RomajiConverter::toRomaji(input);
        out << "[Check 15] Word dictionary 散々: input=" << input
            << " expected=sanzan actual=" << actual << Qt::endl;
        if (actual == QStringLiteral("sanzan")) {
            out << "[Check 15] PASS" << Qt::endl;
        } else {
            out << "[Check 15] FAIL" << Qt::endl;
            allPass = false;
        }
    }

    // Check 16: the sample line それなら期待通りになんでもやろう splits
    // into more than one segment, each with non-empty romaji. The sources
    // cover the whole line and no character is dropped. The long blob
    // 期待通りになんでもやろう must NOT appear as a single segment.
    {
        QString input = QString::fromUtf8(
            "\xE3\x81\x9D\xE3\x82\x8C\xE3\x81\xAA\xE3\x82\x89"
            "\xE6\x9C\x9F\xE5\xBE\x85\xE9\x80\x9A\xE3\x82\x8A"
            "\xE3\x81\xAB\xE3\x81\xAA\xE3\x82\x93\xE3\x81\xA7"
            "\xE3\x82\x82\xE3\x82\x84\xE3\x82\x8D\xE3\x81\x86");
        QVector<RomajiConverter::RomajiSegment> segs =
            RomajiConverter::toRomajiSegments(input);
        out << "[Check 16] Sample line segments: count=" << segs.size() << Qt::endl;
        int nonEmpty = 0;
        QString rejoined;
        bool hasBlob = false;
        bool hasWaitidori = false;
        bool hasNandemo = false;
        bool hasYarou = false;
        bool hasNiNandemoYarou = false;
        for (const auto &s : segs) {
            out << "    seg source='" << s.source << "' romaji='" << s.romaji << "'" << Qt::endl;
            if (!s.romaji.isEmpty())
                ++nonEmpty;
            rejoined += s.source;
            // The forbidden blob: 期待通りになんでもやろう as one segment.
            if (s.source == QString::fromUtf8(
                "\xE6\x9C\x9F\xE5\xBE\x85\xE9\x80\x9A\xE3\x82\x8A"
                "\xE3\x81\xAB\xE3\x81\xAA\xE3\x82\x93\xE3\x81\xA7"
                "\xE3\x82\x82\xE3\x82\x84\xE3\x82\x8D\xE3\x81\x86"))
                hasBlob = true;
            // になんでもやろう must NOT appear as a single segment.
            if (s.source == QString::fromUtf8(
                "\xE3\x81\xAB\xE3\x81\xAA\xE3\x82\x93\xE3\x81\xA7"
                "\xE3\x82\x82\xE3\x82\x84\xE3\x82\x8D\xE3\x81\x86"))
                hasNiNandemoYarou = true;
            if (s.source == QString::fromUtf8(
                "\xE6\x9C\x9F\xE5\xBE\x85\xE9\x80\x9A\xE3\x82\x8A"))
                hasWaitidori = true;
            if (s.source == QString::fromUtf8(
                "\xE3\x81\xAA\xE3\x82\x93\xE3\x81\xA7\xE3\x82\x82"))
                hasNandemo = true;
            if (s.source == QString::fromUtf8(
                "\xE3\x82\x84\xE3\x82\x8D\xE3\x81\x86"))
                hasYarou = true;
        }
        bool ok = segs.size() > 1
            && nonEmpty > 1
            && rejoined == input
            && !hasBlob
            && !hasNiNandemoYarou
            && hasWaitidori
            && hasNandemo
            && hasYarou;
        if (ok) {
            out << "[Check 16] PASS" << Qt::endl;
        } else {
            out << "[Check 16] FAIL: missing "
                   "expect segmentation (期待通り/なんでも/やろう separate, "
                   "no になんでもやろう blob)" << Qt::endl;
            allPass = false;
        }
    }

    // Check 17: 東京 is in the word index with reading とうきょう, so the
    // dictionary word reading must be used (tōkyō), not the per-character
    // on-reading fallback. The test fails if 東京 is missing from the index.
    {
        QString input = QString::fromUtf8(
            "\xE6\x9D\xB1\xE4\xBA\xAC"); // 東京
        QString wordReading = RomajiConverter::lookupWordReading(input);
        out << "[Check 17] Word index 東京: input=" << input
            << " wordReading='" << wordReading << "'" << Qt::endl;
        if (wordReading != QStringLiteral("とうきょう")) {
            out << "[Check 17] FAIL: 東京 not in word index or wrong reading" << Qt::endl;
            allPass = false;
        }
        QString actual = RomajiConverter::toRomaji(input);
        out << "[Check 17] Word index 東京: input=" << input
            << " actual=" << actual << Qt::endl;
        // 東京 -> tōkyō (from とうきょう)
        bool ok = wordReading == QStringLiteral("とうきょう")
            && actual.contains(QChar(0x014D))
            && actual.contains(QStringLiteral("ky"))
            && actual.contains(QChar(0x014D));
        if (ok) {
            out << "[Check 17] PASS" << Qt::endl;
        } else {
            out << "[Check 17] FAIL" << Qt::endl;
            allPass = false;
        }
    }

    // Check 18: the iteration-mark 々 fallback still converts when the
    // kanji+々 sequence is not in the word index. 人々 -> hitobito via
    // rendaku, not via the word dictionary.
    {
        QString input = QString(QChar(0x4EBA)) + QString(QChar(0x3005)); // 人々
        QString actual = RomajiConverter::toRomaji(input);
        out << "[Check 18] Iteration fallback 人々: input=" << input
            << " expected=hitobito actual=" << actual << Qt::endl;
        if (actual == QStringLiteral("hitobito")) {
            out << "[Check 18] PASS" << Qt::endl;
        } else {
            out << "[Check 18] FAIL" << Qt::endl;
            allPass = false;
        }
    }

    out << "=== Result: " << (allPass ? QStringLiteral("ALL PASS") : QStringLiteral("SOME FAIL"))
        << " ===" << Qt::endl;
    return allPass ? 0 : 1;
}
