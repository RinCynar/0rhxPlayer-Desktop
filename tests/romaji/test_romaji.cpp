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
    //   誰か -> dareka, を -> wo, 嘲笑う -> chōshōu
    // Expected: gozenrēji no tsūchi ga dareka wo chōshōu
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
            .append(QLatin1Char('c')).append(QLatin1Char('h'))
            .append(QChar(0x014D))  // ō
            .append(QLatin1Char('s')).append(QLatin1Char('h'))
            .append(QChar(0x014D))  // ō
            .append(QLatin1Char('u'));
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

    out << "=== Result: " << (allPass ? QStringLiteral("ALL PASS") : QStringLiteral("SOME FAIL"))
        << " ===" << Qt::endl;
    return allPass ? 0 : 1;
}
