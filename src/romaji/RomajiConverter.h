#pragma once

#include <QString>
#include <QHash>
#include <QVector>

// RomajiConverter: pure-offline kana-to-romaji (Hepburn) and kanji-reading
// lookup for lyric transliteration.
//
// Long-vowel policy: macron (ō, ū, ē, ī, ā). A long vowel is produced when a
// base vowel is followed by a matching vowel that forms a standard Hepburn
// long-vowel pair (お+う/お, え+い/え, い+い, う+う, あ+あ) or by the long
// vowel mark (ー). This policy is applied consistently across the whole module.
//
// Kanji readings come from a bundled KANJIDIC2-derived dictionary asset
// (assets/dictionary/kanji_readings.txt). A word-level reading index derived
// from EDRDG EDICT2 (assets/dictionary/word_readings.txt) provides
// whole-word readings for multi-character sequences. Lookup strategy for a
// kanji run:
//   1. longest-match word lookup first: the whole run is tried as a word,
//      then progressively shorter prefixes; the first match wins and the
//      remainder is processed recursively;
//   2. per-character KANJIDIC2 fallback: for compounds (>=2 kanji) the first
//      on-reading of each character is used; for a single kanji the first
//      kun-reading (okurigana stripped to its base segment) is used, falling
//      back to the on-reading when no kun-reading exists.
//   The iteration mark 々 is part of the word run and participates in the
//   word lookup; when it is not consumed by a longer dictionary match it
//   repeats the preceding kanji's reading with rendaku.
//
// Input sanitization: bracketed tag segments (e.g. "[ artist]:") with an
// optional trailing halfwidth or fullwidth colon are stripped from the
// conversion input and never reach the romaji output.
//
// Output policy: every kana/kanji character either converts or is omitted.
// No raw source character is ever emitted: kanji without a dictionary
// reading and unmapped kana codepoints are omitted deterministically.
// The iteration mark 々 (U+3005) converts to the preceding kanji's reading
// with the first consonant voiced (rendaku); it is omitted when there is no
// preceding kanji or no reading is found.
class RomajiConverter
{
public:
    // Character classification
    static bool isKana(QChar ch);
    static bool isKanji(QChar ch);

    // Kana detection helpers
    static bool containsKana(const QString &text);
    static bool lineContainsKana(const QString &line);

    // Kana-only transliteration (Hepburn, macron long-vowel policy)
    static QString kanaToRomaji(const QString &kana);

    // Mixed-text conversion: kana runs are transliterated, kanji runs use the
    // bundled dictionary, other characters pass through unchanged.
    // Bracketed tag segments (including a following colon) are stripped from
    // the input before conversion.
    static QString toRomaji(const QString &text);

    // One aligned source/romaji segment pair for per-word layout.
    struct RomajiSegment {
        QString source;  // original source text of the segment (Japanese)
        QString romaji;  // romaji for the segment (empty when nothing converts)
    };

    // Splits text into word segments (whitespace-separated words, standalone
    // particles, and bracketed tag segments) and returns each segment with
    // its romaji. The source spans follow the original text order so each
    // romaji segment can be positioned above its source segment.
    static QVector<RomajiSegment> toRomajiSegments(const QString &text);

    // Removes bracketed tag segments ("[...]", including an optional
    // following halfwidth or fullwidth colon) and collapses the surrounding
    // whitespace left behind.
    static QString stripTagSegments(const QString &text);

    // Kanji reading lookup
    static QString kanjiToRomaji(QChar kanji);
    static QString kanjiRunToRomaji(const QString &kanjiRun);

    // Word-level reading lookup. Returns the hiragana reading for a whole
    // word (kanji sequence, possibly ending in the iteration mark 々) if it
    // is in the bundled EDICT2-derived word dictionary, or an empty string
    // otherwise. The caller converts the reading to romaji with kanaToRomaji.
    static QString lookupWordReading(const QString &word);

private:
    static void ensureDictionaryLoaded();
    static void ensureWordDictionaryLoaded();
    static QString baseRomaji(QChar ch);
    static QString lookupKanjiReading(QChar kanji, bool compoundContext);
    static QString hexKey(ushort codepoint);
    static QChar lastVowel(const QString &s);
    static QChar firstChar(const QString &s);
    static QChar macronOf(QChar vowel);
    static QString longVowelPair(QChar v1, QChar v2);
    static bool isConsonant(QChar c);

    static QHash<QChar, QString> kanaTable();
};
