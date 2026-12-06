#include <QCoreApplication>
#include <QTextStream>
#include <QFile>
#include <QString>

#include "romaji/RomajiConverter.h"

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);

    QTextStream out(stdout);
    // Qt 6 QTextStream defaults to UTF-8.

    bool allPass = true;

    out << "=== Romaji Converter Test (P57-T2) ===" << Qt::endl;

    // Check 1: kanji+kana line converts to expected romaji.
    // Input: 東京で会おう  ->  tōkyōdeaō
    //   東京 (compound, on-readings): 東=トウ->tō, 京=キョウ->kyō
    //   で (kana): de
    //   会 (single, kun-reading あ.う stripped to あ): a
    //   おう (kana, long-vowel pair o+u): ō
    {
        QString input = QString::fromUtf8(
            "\xE6\x9D\xB1\xE4\xBA\xAC\xE3\x81\xA7\xE4\xBC\x9A\xE3\x81\x8A\xE3\x81\x86");
        QString expected;
        expected.append(QLatin1Char('t')).append(QChar(0x014D))
            .append(QLatin1Char('k')).append(QLatin1Char('y')).append(QChar(0x014D))
            .append(QLatin1Char('d')).append(QLatin1Char('e'))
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

    // Check 2: kana-only line converts.
    // Input: こんにちは  ->  konnichiha
    //   Direct character-level transliteration (no particle-aware rules).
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

    out << "=== Result: " << (allPass ? QStringLiteral("ALL PASS") : QStringLiteral("SOME FAIL"))
        << " ===" << Qt::endl;
    return allPass ? 0 : 1;
}
