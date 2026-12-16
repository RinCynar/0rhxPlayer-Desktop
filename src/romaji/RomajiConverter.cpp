#include "RomajiConverter.h"

#include <QFile>
#include <QTextStream>
#include <QRegularExpression>

namespace {

struct KanjiReadings {
    QString on;  // comma-separated katakana on-readings
    QString kun; // comma-separated hiragana kun-readings (okurigana preserved)
};

// File-static dictionary, populated once from the bundled asset.
QHash<QString, KanjiReadings> &dictionary()
{
    static QHash<QString, KanjiReadings> dict;
    return dict;
}

bool g_dictLoaded = false;

// File-static word dictionary, populated once from the bundled EDICT2-derived
// word reading index. Maps a whole word (kanji sequence, possibly including
// the iteration mark 々) to its hiragana reading.
QHash<QString, QString> &wordDictionary()
{
    static QHash<QString, QString> dict;
    return dict;
}

bool g_wordDictLoaded = false;

// Kana base-romaji table. Excludes special characters that are handled
// separately in the conversion loop:
//   small tsu:  っ(3063) ッ(30C3) halfwidth(FF6F)
//   long vowel: ー(30FC) halfwidth(FF70)
//   n:           ん(3093) ン(30F3) halfwidth(FF9D)  (base "n", apostrophe rule)
//
// NOTE: the Unicode hiragana/katakana blocks interleave voiced/unvoiced pairs
// (e.g. か=304B, が=304C, き=304D, ぎ=304E), so codepoints are not sequential.
struct KanaEntry {
    ushort code;
    const char *romaji;
};

const KanaEntry kKanaEntries[] = {
    // ===== Hiragana (U+3040 block) =====
    // Vowels: small + large interleaved
    {0x3041, "a"},  // ぁ
    {0x3042, "a"},  // あ
    {0x3043, "i"},  // ぃ
    {0x3044, "i"},  // い
    {0x3045, "u"},  // ぅ
    {0x3046, "u"},  // う
    {0x3047, "e"},  // ぇ
    {0x3048, "e"},  // え
    {0x3049, "o"},  // ぉ
    {0x304A, "o"},  // お
    // Ka row
    {0x304B, "ka"}, // か
    {0x304C, "ga"}, // が
    {0x304D, "ki"}, // き
    {0x304E, "gi"}, // ぎ
    {0x304F, "ku"}, // く
    {0x3050, "gu"}, // ぐ
    {0x3051, "ke"}, // け
    {0x3052, "ge"}, // げ
    {0x3053, "ko"}, // こ
    {0x3054, "go"}, // ご
    // Sa row
    {0x3055, "sa"}, // さ
    {0x3056, "za"}, // ざ
    {0x3057, "shi"}, // し
    {0x3058, "ji"}, // じ
    {0x3059, "su"}, // す
    {0x305A, "zu"}, // ず
    {0x305B, "se"}, // せ
    {0x305C, "ze"}, // ぜ
    {0x305D, "so"}, // そ
    {0x305E, "zo"}, // ぞ
    // Ta row (3063 = っ, handled specially)
    {0x305F, "ta"}, // た
    {0x3060, "da"}, // だ
    {0x3061, "chi"}, // ち
    {0x3062, "ji"}, // ぢ
    {0x3064, "tsu"}, // つ
    {0x3065, "zu"}, // づ
    {0x3066, "te"}, // て
    {0x3067, "de"}, // で
    {0x3068, "to"}, // と
    {0x3069, "do"}, // ど
    // Na row
    {0x306A, "na"}, // な
    {0x306B, "ni"}, // に
    {0x306C, "nu"}, // ぬ
    {0x306D, "ne"}, // ね
    {0x306E, "no"}, // の
    // Ha row (unvoiced, voiced, semi-voiced interleaved)
    {0x306F, "ha"}, // は
    {0x3070, "ba"}, // ば
    {0x3071, "pa"}, // ぱ
    {0x3072, "hi"}, // ひ
    {0x3073, "bi"}, // び
    {0x3074, "pi"}, // ぴ
    {0x3075, "fu"}, // ふ
    {0x3076, "bu"}, // ぶ
    {0x3077, "pu"}, // ぷ
    {0x3078, "he"}, // へ
    {0x3079, "be"}, // べ
    {0x307A, "pe"}, // ぺ
    {0x307B, "ho"}, // ほ
    {0x307C, "bo"}, // ぼ
    {0x307D, "po"}, // ぽ
    // Ma row
    {0x307E, "ma"}, // ま
    {0x307F, "mi"}, // み
    {0x3080, "mu"}, // む
    {0x3081, "me"}, // め
    {0x3082, "mo"}, // も
    // Ya row (small + large interleaved)
    {0x3083, "ya"}, // ゃ
    {0x3084, "ya"}, // や
    {0x3085, "yu"}, // ゅ
    {0x3086, "yu"}, // ゆ
    {0x3087, "yo"}, // ょ
    {0x3088, "yo"}, // よ
    // Ra row
    {0x3089, "ra"}, // ら
    {0x308A, "ri"}, // り
    {0x308B, "ru"}, // る
    {0x308C, "re"}, // れ
    {0x308D, "ro"}, // ろ
    // Wa row
    {0x308E, "wa"}, // ゎ
    {0x308F, "wa"}, // わ
    {0x3090, "wi"}, // ゐ
    {0x3091, "we"}, // ゑ
    {0x3092, "wo"}, // を
    // 3093 = ん (handled specially); 3094+ extended
    {0x3094, "vu"}, // ゔ
    {0x3095, "ka"}, // ゕ
    {0x3096, "ga"}, // ゖ

    // ===== Katakana (U+30A0 block) =====
    // Vowels: small + large interleaved
    {0x30A1, "a"},  // ァ
    {0x30A2, "a"},  // ア
    {0x30A3, "i"},  // ィ
    {0x30A4, "i"},  // イ
    {0x30A5, "u"},  // ゥ
    {0x30A6, "u"},  // ウ
    {0x30A7, "e"},  // ェ
    {0x30A8, "e"},  // エ
    {0x30A9, "o"},  // ォ
    {0x30AA, "o"},  // オ
    // Ka row
    {0x30AB, "ka"}, // カ
    {0x30AC, "ga"}, // ガ
    {0x30AD, "ki"}, // キ
    {0x30AE, "gi"}, // ギ
    {0x30AF, "ku"}, // ク
    {0x30B0, "gu"}, // グ
    {0x30B1, "ke"}, // ケ
    {0x30B2, "ge"}, // ゲ
    {0x30B3, "ko"}, // コ
    {0x30B4, "go"}, // ゴ
    // Sa row
    {0x30B5, "sa"}, // サ
    {0x30B6, "za"}, // ザ
    {0x30B7, "shi"}, // シ
    {0x30B8, "ji"}, // ジ
    {0x30B9, "su"}, // ス
    {0x30BA, "zu"}, // ズ
    {0x30BB, "se"}, // セ
    {0x30BC, "ze"}, // ゼ
    {0x30BD, "so"}, // ソ
    {0x30BE, "zo"}, // ゾ
    // Ta row (30C3 = ッ, handled specially)
    {0x30BF, "ta"}, // タ
    {0x30C0, "da"}, // ダ
    {0x30C1, "chi"}, // チ
    {0x30C2, "ji"}, // ヂ
    {0x30C4, "tsu"}, // ツ
    {0x30C5, "zu"}, // ヅ
    {0x30C6, "te"}, // テ
    {0x30C7, "de"}, // デ
    {0x30C8, "to"}, // ト
    {0x30C9, "do"}, // ド
    // Na row
    {0x30CA, "na"}, // ナ
    {0x30CB, "ni"}, // ニ
    {0x30CC, "nu"}, // ヌ
    {0x30CD, "ne"}, // ネ
    {0x30CE, "no"}, // ノ
    // Ha row
    {0x30CF, "ha"}, // ハ
    {0x30D0, "ba"}, // バ
    {0x30D1, "pa"}, // パ
    {0x30D2, "hi"}, // ヒ
    {0x30D3, "bi"}, // ビ
    {0x30D4, "pi"}, // ピ
    {0x30D5, "fu"}, // フ
    {0x30D6, "bu"}, // ブ
    {0x30D7, "pu"}, // プ
    {0x30D8, "he"}, // ヘ
    {0x30D9, "be"}, // ベ
    {0x30DA, "pe"}, // ペ
    {0x30DB, "ho"}, // ホ
    {0x30DC, "bo"}, // ボ
    {0x30DD, "po"}, // ポ
    // Ma row
    {0x30DE, "ma"}, // マ
    {0x30DF, "mi"}, // ミ
    {0x30E0, "mu"}, // ム
    {0x30E1, "me"}, // メ
    {0x30E2, "mo"}, // モ
    // Ya row
    {0x30E3, "ya"}, // ャ
    {0x30E4, "ya"}, // ヤ
    {0x30E5, "yu"}, // ュ
    {0x30E6, "yu"}, // ユ
    {0x30E7, "yo"}, // ョ
    {0x30E8, "yo"}, // ヨ
    // Ra row
    {0x30E9, "ra"}, // ラ
    {0x30EA, "ri"}, // リ
    {0x30EB, "ru"}, // ル
    {0x30EC, "re"}, // レ
    {0x30ED, "ro"}, // ロ
    // Wa row
    {0x30EE, "wa"}, // ヮ
    {0x30EF, "wa"}, // ワ
    {0x30F0, "wi"}, // ヰ
    {0x30F1, "we"}, // ヱ
    {0x30F2, "wo"}, // ヲ
    // 30F3 = ン (handled specially); 30F4+ extended
    {0x30F4, "vu"}, // ヷ
    {0x30F5, "ka"}, // ヵ
    {0x30F6, "ke"}, // ヶ
    {0x30F7, "va"}, // ヺ
    {0x30F8, "vi"}, // ヸ
    {0x30F9, "ve"}, // ヹ
    {0x30FA, "vo"}, // ヿ

    // ===== Halfwidth katakana (U+FF65 block) =====
    // Small forms
    {0xFF66, "wo"}, // halfwidth WO
    {0xFF67, "a"},  // halfwidth small A
    {0xFF68, "i"},  // halfwidth small I
    {0xFF69, "u"},  // halfwidth small U
    {0xFF6A, "e"},  // halfwidth small E
    {0xFF6B, "o"},  // halfwidth small O
    {0xFF6C, "ya"}, // halfwidth small YA
    {0xFF6D, "yu"}, // halfwidth small YU
    {0xFF6E, "yo"}, // halfwidth small YO
    // 0xFF6F = halfwidth small tsu (special); 0xFF70 = prolonged mark (special)
    // Letters
    {0xFF71, "a"},   // A
    {0xFF72, "i"},   // I
    {0xFF73, "u"},   // U
    {0xFF74, "e"},   // E
    {0xFF75, "o"},   // O
    {0xFF76, "ka"},  // KA
    {0xFF77, "ki"},  // KI
    {0xFF78, "ku"},  // KU
    {0xFF79, "ke"},  // KE
    {0xFF7A, "ko"},  // KO
    {0xFF7B, "sa"},  // SA
    {0xFF7C, "shi"}, // SI
    {0xFF7D, "su"},  // SU
    {0xFF7E, "se"},  // SE
    {0xFF7F, "so"},  // SO
    {0xFF80, "ta"},  // TA
    {0xFF81, "chi"}, // TI
    {0xFF82, "tsu"}, // TU
    {0xFF83, "te"},  // TE
    {0xFF84, "to"},  // TO
    {0xFF85, "na"},  // NA
    {0xFF86, "ni"},  // NI
    {0xFF87, "nu"},  // NU
    {0xFF88, "ne"},  // NE
    {0xFF89, "no"},  // NO
    {0xFF8A, "ha"},  // HA
    {0xFF8B, "hi"},  // HI
    {0xFF8C, "fu"},  // HU
    {0xFF8D, "he"},  // HE
    {0xFF8E, "ho"},  // HO
    {0xFF8F, "ma"},  // MA
    {0xFF90, "mi"},  // MI
    {0xFF91, "mu"},  // MU
    {0xFF92, "me"},  // ME
    {0xFF93, "mo"},  // MO
    {0xFF94, "ya"},  // YA
    {0xFF95, "yu"},  // YU
    {0xFF96, "yo"},  // YO
    {0xFF97, "ra"},  // RA
    {0xFF98, "ri"},  // RI
    {0xFF99, "ru"},  // RU
    {0xFF9A, "re"},  // RE
    {0xFF9B, "ro"},  // RO
    {0xFF9C, "wa"},  // WA
    {0xFF9D, "n"},   // N (special apostrophe rule)
};

bool isSmallGlide(QChar ch)
{
    ushort u = ch.unicode();
    return u == 0x3083 || u == 0x3085 || u == 0x3087  // ゃ, ゅ, ょ
        || u == 0x30E3 || u == 0x30E5 || u == 0x30E7  // ャ, ュ, ョ
        || u == 0xFF6C || u == 0xFF6D || u == 0xFF6E; // halfwidth small YA/YU/YO
}

QHash<QChar, QString> &kanaTableRef()
{
    static QHash<QChar, QString> table;
    if (table.isEmpty()) {
        for (const KanaEntry &e : kKanaEntries) {
            table.insert(QChar(e.code), QString::fromLatin1(e.romaji));
        }
    }
    return table;
}

// Standalone Japanese particles. When a particle appears as a word boundary
// (touching a non-kana character on at least one side) it is treated as its
// own word and separated from the surrounding content by a space.
//
// Single-character particles: の が を に で と も は へ や ね よ わ
// Multi-character particles:   から まで より って

bool isParticleChar(QChar ch)
{
    static const ushort kParticles[] = {
        0x306E, // の
        0x304C, // が
        0x3092, // を
        0x306B, // に
        0x3067, // で
        0x3068, // と
        0x3082, // も
        0x306F, // は
        0x3078, // へ
        0x3084, // や
        0x306D, // ね
        0x3088, // よ
        0x308F, // わ
    };
    ushort u = ch.unicode();
    for (ushort c : kParticles) {
        if (u == c)
            return true;
    }
    return false;
}

// Match the longest particle at position i in text. Returns the matched
// particle string, or an empty string if no particle is found.
QString matchParticleAt(const QString &text, int i)
{
    static const struct { ushort c1; ushort c2; } kTwoChar[] = {
        {0x304B, 0x3089}, // から
        {0x307E, 0x3067}, // まで
        {0x3088, 0x308A}, // より
        {0x3063, 0x3066}, // って
        {0x306A, 0x3089}, // なら
    };
    if (i + 1 < text.size()) {
        for (const auto &p : kTwoChar) {
            if (text.at(i).unicode() == p.c1
                && text.at(i + 1).unicode() == p.c2)
                return text.mid(i, 2);
        }
    }
    if (isParticleChar(text.at(i)))
        return QString(text.at(i));
    return QString();
}

// A particle is standalone (a word boundary) when it is not at the start or
// end of the text, is not adjacent to another particle character, and touches
// a non-kana character (kanji, space, punctuation, letter, etc.) on at least
// one side. This prevents splitting particles that are inside a kana word
// (e.g. に in こんにちは, は in おはよう) while still splitting particles that
// separate two content words.
bool isStandaloneParticle(const QString &text, int i, int len)
{
    if (i <= 0)
        return false;
    if (i + len >= text.size())
        return false;
    QChar before = text.at(i - 1);
    QChar after = text.at(i + len);
    if (isParticleChar(before) || isParticleChar(after))
        return false;
    bool beforeStrong = !RomajiConverter::isKana(before);
    bool afterStrong = !RomajiConverter::isKana(after);
    return beforeStrong || afterStrong;
}

// Romaji for a standalone particle. は is "wa" as a particle; all other
// particles use their standard Hepburn kana reading.
QString particleRomaji(const QString &particle)
{
    if (particle.size() == 1 && particle.at(0).unicode() == 0x306F)
        return QStringLiteral("wa"); // は
    return RomajiConverter::kanaToRomaji(particle);
}

bool isIterationMarkChar(QChar ch)
{
    return ch.unicode() == 0x3005; // 々
}

// Check whether a character can be part of a dictionary word (kanji, kana, or
// the iteration mark). Used by longestWordMatch to skip non-word characters.
bool isWordChar(QChar ch)
{
    return RomajiConverter::isKanji(ch) || RomajiConverter::isKana(ch)
        || isIterationMarkChar(ch);
}

// Find the longest dictionary word starting at position pos in text. Returns
// the matched word string, or an empty string when no word is found. The word
// may contain kanji, kana, and the iteration mark, so kanji+kana words like
// 期待通り are matched as a whole. Maximum candidate length is capped to keep
// lookup bounded.
QString longestWordMatch(const QString &text, int pos)
{
    const int maxLen = qMin(30, text.size() - pos);
    for (int len = maxLen; len >= 2; --len) {
        QString candidate = text.mid(pos, len);
        bool allWord = true;
        for (const QChar &c : candidate) {
            if (!isWordChar(c)) {
                allWord = false;
                break;
            }
        }
        if (!allWord)
            continue; // non-word char in candidate: longer matches also fail
        QString reading = RomajiConverter::lookupWordReading(candidate);
        if (!reading.isEmpty())
            return candidate;
    }
    return QString();
}

// Voice the first consonant of a romaji reading (rendaku for the iteration
// mark). Returns the romaji unchanged when no voiceable consonant leads.
QString voicedRepeat(const QString &romaji)
{
    if (romaji.isEmpty())
        return romaji;
    static const struct { const char *from; const char *to; } kVoicing[] = {
        { "sh", "j"  }, // し → じ
        { "ch", "j"  }, // ち → じ
        { "ts", "z"  }, // つ → ず
        { "k",  "g"  },
        { "s",  "z"  },
        { "t",  "d"  },
        { "h",  "b"  },
        { "f",  "b"  },
        { "p",  "b"  },
    };
    // Longest prefixes are checked first so "shi" voices to "ji" rather than
    // to "zhi".
    for (const auto &v : kVoicing) {
        qsizetype n = qstrlen(v.from);
        if (romaji.startsWith(QLatin1String(v.from), Qt::CaseSensitive))
            return QLatin1String(v.to) + romaji.mid(n);
    }
    return romaji;
}

// Macron form of an ASCII vowel. Returns a null QChar for non-vowels.
QChar macronForVowel(QChar v)
{
    switch (v.unicode()) {
    case 'a': return QChar(0x0101);
    case 'i': return QChar(0x012B);
    case 'u': return QChar(0x016B);
    case 'e': return QChar(0x0113);
    case 'o': return QChar(0x014D);
    }
    return QChar();
}

// Convert a run of kana/kanji (with pass-through characters) to romaji
// without particle splitting. Used for content-word segments.
QString convertRun(const QString &text)
{
    QString result;
    QString kanaRun;
    QString kanjiRun;
    QChar lastKanji;

    auto flushKana = [&]() {
        if (!kanaRun.isEmpty()) {
            result += RomajiConverter::kanaToRomaji(kanaRun);
            kanaRun.clear();
        }
    };
    auto flushKanji = [&]() {
        if (!kanjiRun.isEmpty()) {
            result += RomajiConverter::kanjiRunToRomaji(kanjiRun);
            kanjiRun.clear();
        }
    };

    const int len = text.size();
    int i = 0;
    while (i < len) {
        QChar ch = text.at(i);

        // Try longest dictionary word match at this position. A match wins
        // over per-character processing and can span kanji+kana boundaries
        // (e.g. 期待通り -> きたいどおり). The iteration mark 々 is also a
        // word character, so 散々 can be matched here as well.
        if (isWordChar(ch)) {
            QString word = longestWordMatch(text, i);
            if (!word.isEmpty()) {
                flushKana();
                flushKanji();
                QString reading = RomajiConverter::lookupWordReading(word);
                result += RomajiConverter::kanaToRomaji(reading);
                i += word.size();
                continue;
            }
        }

        if (RomajiConverter::isKana(ch)) {
            flushKanji();
            // Long vowel mark (ー / halfwidth): when the preceding content
            // was already flushed to result (e.g. by a dictionary word
            // match), extend the last vowel of result directly. Adding ー
            // to kanaRun would flush it in isolation and drop the mark,
            // because kanaToRomaji sees an empty result with no vowel to
            // extend. This applies to any word whose reading ends in a
            // vowel and is followed by ー, not just シャッター.
            // Only extend when the last character of result is an ASCII
            // vowel, so a trailing consonant or ん is left untouched.
            ushort u = ch.unicode();
            if ((u == 0x30FC || u == 0xFF70) && kanaRun.isEmpty()
                && !result.isEmpty()) {
                QChar last = result.at(result.size() - 1);
                QChar macron = macronForVowel(last);
                if (!macron.isNull()) {
                    result = result.left(result.size() - 1) + macron;
                    i += 1;
                    continue;
                }
            }
            kanaRun += ch;
            i += 1;
        } else if (RomajiConverter::isKanji(ch)) {
            flushKana();
            kanjiRun += ch;
            lastKanji = ch;
            i += 1;
        } else if (isIterationMarkChar(ch)) {
            // 々: first try the word dictionary for the kanji run plus this
            // iteration mark (e.g. 散々 -> さんざん). A longer dictionary
            // match wins over the iteration-mark rendaku. When no word
            // match exists, repeat the preceding kanji's reading with the
            // first consonant voiced. Omitted when there is no preceding
            // kanji or the reading is not found (deterministic omission).
            flushKana();
            if (!kanjiRun.isEmpty()) {
                QString word = kanjiRun + ch;
                QString wordReading = RomajiConverter::lookupWordReading(word);
                if (!wordReading.isEmpty()) {
                    result += RomajiConverter::kanaToRomaji(wordReading);
                    kanjiRun.clear();
                    lastKanji = QChar();
                    i += 1;
                    continue;
                }
            }
            flushKanji();
            if (!lastKanji.isNull()) {
                QString reading = RomajiConverter::kanjiToRomaji(lastKanji);
                if (!reading.isEmpty())
                    result += voicedRepeat(reading);
            }
            i += 1;
        } else {
            flushKana();
            flushKanji();
            result += ch;
            i += 1;
        }
    }
    flushKana();
    flushKanji();
    return result;
}

} // namespace

bool RomajiConverter::isKana(QChar ch)
{
    ushort u = ch.unicode();
    return (u >= 0x3040 && u <= 0x309F)   // hiragana
        || (u >= 0x30A0 && u <= 0x30FF)   // katakana
        || (u >= 0xFF65 && u <= 0xFF9F);  // halfwidth katakana
}

bool RomajiConverter::isKanji(QChar ch)
{
    ushort u = ch.unicode();
    return (u >= 0x4E00 && u <= 0x9FFF)    // CJK Unified Ideographs
        || (u >= 0x3400 && u <= 0x4DBF)   // CJK Unified Ideographs Ext A
        || (u >= 0xF900 && u <= 0xFAFF);  // CJK Compatibility Ideographs
}

bool RomajiConverter::containsKana(const QString &text)
{
    for (const QChar &ch : text) {
        if (isKana(ch))
            return true;
    }
    return false;
}

bool RomajiConverter::lineContainsKana(const QString &line)
{
    return containsKana(line);
}

QChar RomajiConverter::lastVowel(const QString &s)
{
    for (int i = s.size() - 1; i >= 0; --i) {
        QChar c = s.at(i);
        if (c == QLatin1Char('a') || c == QLatin1Char('i')
            || c == QLatin1Char('u') || c == QLatin1Char('e')
            || c == QLatin1Char('o'))
            return c;
    }
    return QChar();
}

QChar RomajiConverter::firstChar(const QString &s)
{
    if (s.isEmpty())
        return QChar();
    return s.at(0);
}

QChar RomajiConverter::macronOf(QChar vowel)
{
    switch (vowel.unicode()) {
    case 'a': return QChar(0x0101); // ā
    case 'i': return QChar(0x012B); // ī
    case 'u': return QChar(0x016B); // ū
    case 'e': return QChar(0x0113); // ē
    case 'o': return QChar(0x014D); // ō
    }
    return QChar();
}

QString RomajiConverter::longVowelPair(QChar v1, QChar v2)
{
    if (v1.isNull() || v2.isNull())
        return QString();
    // Standard Hepburn long-vowel pairs -> macron
    if (v1 == QLatin1Char('o') && (v2 == QLatin1Char('u') || v2 == QLatin1Char('o')))
        return QString(macronOf(QLatin1Char('o')));
    if (v1 == QLatin1Char('e') && (v2 == QLatin1Char('i') || v2 == QLatin1Char('e')))
        return QString(macronOf(QLatin1Char('e')));
    if (v1 == QLatin1Char('i') && v2 == QLatin1Char('i'))
        return QString(macronOf(QLatin1Char('i')));
    if (v1 == QLatin1Char('u') && v2 == QLatin1Char('u'))
        return QString(macronOf(QLatin1Char('u')));
    if (v1 == QLatin1Char('a') && v2 == QLatin1Char('a'))
        return QString(macronOf(QLatin1Char('a')));
    return QString();
}

bool RomajiConverter::isConsonant(QChar c)
{
    if (c.isNull())
        return false;
    return !(c == QLatin1Char('a') || c == QLatin1Char('i')
             || c == QLatin1Char('u') || c == QLatin1Char('e')
             || c == QLatin1Char('o'));
}

QString RomajiConverter::baseRomaji(QChar ch)
{
    return kanaTableRef().value(ch);
}

QHash<QChar, QString> RomajiConverter::kanaTable()
{
    return kanaTableRef();
}

QString RomajiConverter::kanaToRomaji(const QString &kana)
{
    QString result;
    int len = kana.size();
    int i = 0;
    while (i < len) {
        QChar ch = kana.at(i);
        ushort u = ch.unicode();

        // Small tsu (っ / ッ / halfwidth): double the following consonant.
        if (u == 0x3063 || u == 0x30C3 || u == 0xFF6F) {
            if (i + 1 < len) {
                QString nextBase = baseRomaji(kana.at(i + 1));
                if (!nextBase.isEmpty()) {
                    QChar first = firstChar(nextBase);
                    if (isConsonant(first)) {
                        result += first; // gemination: repeat the consonant
                        i += 1;           // skip the small tsu, process next normally
                        continue;
                    } else {
                        // vowel- or ん-initial: glottal stop marker
                        result += QLatin1Char('-');
                        i += 1;
                        continue;
                    }
                }
            }
            i += 1;
            continue;
        }

        // Long vowel mark (ー / halfwidth): extend the preceding vowel.
        if (u == 0x30FC || u == 0xFF70) {
            QChar v = lastVowel(result);
            if (!v.isNull()) {
                result = result.left(result.size() - 1) + macronOf(v);
            }
            i += 1;
            continue;
        }

        // ん / ン / halfwidth N: "n'" before a vowel, "n" otherwise.
        if (u == 0x3093 || u == 0x30F3 || u == 0xFF9D) {
            if (i + 1 < len) {
                QString nextBase = baseRomaji(kana.at(i + 1));
                QChar nextFirst = firstChar(nextBase);
                result += isConsonant(nextFirst) ? QLatin1String("n")
                                                  : QLatin1String("n'");
            } else {
                result += QLatin1Char('n');
            }
            i += 1;
            continue;
        }

        QString base = baseRomaji(ch);
        if (base.isEmpty()) {
            // Unmapped kana (e.g. halfwidth voiced sound marks): omit
            // deterministically. Raw source characters are never emitted.
            i += 1;
            continue;
        }

        // Small ya/yu/yo glide combination: キョ -> "kyo", シャ -> "sha", etc.
        // For k/g rows the full small romaji is appended; for other consonant
        // rows only the vowel is appended.
        QString emitRomaji = base;
        int skipNext = 1;
        if (i + 1 < len && isSmallGlide(kana.at(i + 1))) {
            QString smallRomaji = baseRomaji(kana.at(i + 1));
            QChar lastV = lastVowel(base);
            if (!smallRomaji.isEmpty() && !lastV.isNull() && base.size() > 1) {
                QString consonantPart = base.left(base.size() - 1);
                QChar smallVowel = lastVowel(smallRomaji);
                QString toAppend;
                if (consonantPart == QLatin1String("k")
                    || consonantPart == QLatin1String("g")) {
                    toAppend = smallRomaji; // "ya", "yu", "yo"
                } else {
                    toAppend = QString(smallVowel); // "a", "u", "o"
                }
                emitRomaji = consonantPart + toAppend;
                skipNext = 2;
            }
        }

        // Diphthong -> long vowel: if the emitted romaji ends in a vowel and
        // the next kana begins a matching long-vowel pair, emit the macron and
        // skip that kana.
        if (i + skipNext < len) {
            QChar next = kana.at(i + skipNext);
            ushort nu = next.unicode();
            if (nu != 0x3063 && nu != 0x30C3 && nu != 0xFF6F
                && nu != 0x30FC && nu != 0xFF70
                && !isSmallGlide(next)) {
                QString nextBase = baseRomaji(next);
                if (!nextBase.isEmpty()) {
                    QChar v1 = lastVowel(emitRomaji);
                    QChar v2 = firstChar(nextBase);
                    QString macron = longVowelPair(v1, v2);
                    if (!macron.isEmpty()) {
                        result += emitRomaji.left(emitRomaji.size() - 1) + macron;
                        i += skipNext + 1;
                        continue;
                    }
                }
            }
        }

        result += emitRomaji;
        i += skipNext;
    }
    return result;
}

void RomajiConverter::ensureDictionaryLoaded()
{
    if (g_dictLoaded)
        return;
    g_dictLoaded = true;

    QFile file(QStringLiteral(":/assets/dictionary/kanji_readings.txt"));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return;

    QTextStream in(&file);
    // Qt 6 QTextStream defaults to UTF-8.
    while (!in.atEnd()) {
        QString line = in.readLine();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
            continue;
        int tab1 = line.indexOf(QLatin1Char('\t'));
        int tab2 = line.indexOf(QLatin1Char('\t'), tab1 + 1);
        if (tab1 < 0 || tab2 < 0)
            continue;
        KanjiReadings r;
        r.on = line.mid(tab1 + 1, tab2 - tab1 - 1).trimmed();
        r.kun = line.mid(tab2 + 1).trimmed();
        if (r.on.isEmpty() && r.kun.isEmpty())
            continue;
        QString key = line.left(tab1).trimmed().toUpper();
        if (!key.isEmpty())
            dictionary().insert(key, r);
    }
}

void RomajiConverter::ensureWordDictionaryLoaded()
{
    if (g_wordDictLoaded)
        return;
    g_wordDictLoaded = true;

    QFile file(QStringLiteral(":/assets/dictionary/word_readings.txt"));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return;

    QTextStream in(&file);
    // Qt 6 QTextStream defaults to UTF-8.
    while (!in.atEnd()) {
        QString line = in.readLine();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
            continue;
        int tab = line.indexOf(QLatin1Char('\t'));
        if (tab < 0)
            continue;
        QString word = line.left(tab).trimmed();
        QString reading = line.mid(tab + 1).trimmed();
        if (!word.isEmpty() && !reading.isEmpty())
            wordDictionary().insert(word, reading);
    }
}

QString RomajiConverter::hexKey(ushort codepoint)
{
    return QString::number(codepoint, 16).toUpper();
}

QString RomajiConverter::lookupKanjiReading(QChar kanji, bool compoundContext)
{
    ensureDictionaryLoaded();

    QString key = hexKey(kanji.unicode());
    auto it = dictionary().constFind(key);
    if (it == dictionary().cend())
        return QString();
    const KanjiReadings &r = it.value();

    if (compoundContext) {
        // Compounds (>=2 kanji): use the first on-reading of each character.
        if (!r.on.isEmpty()) {
            int comma = r.on.indexOf(QLatin1Char(','));
            return (comma >= 0 ? r.on.left(comma) : r.on).trimmed();
        }
    } else {
        // Single kanji: prefer the first kun-reading (strip okurigana to the
        // base segment before the first '.'), fall back to the on-reading.
        if (!r.kun.isEmpty()) {
            int comma = r.kun.indexOf(QLatin1Char(','));
            QString kun = (comma >= 0 ? r.kun.left(comma) : r.kun).trimmed();
            int dot = kun.indexOf(QLatin1Char('.'));
            if (dot > 0)
                kun = kun.left(dot); // strip okurigana
            if (!kun.isEmpty())
                return kun;
        }
        if (!r.on.isEmpty()) {
            int comma = r.on.indexOf(QLatin1Char(','));
            return (comma >= 0 ? r.on.left(comma) : r.on).trimmed();
        }
    }
    return QString();
}

QString RomajiConverter::lookupWordReading(const QString &word)
{
    ensureWordDictionaryLoaded();
    auto it = wordDictionary().constFind(word);
    if (it == wordDictionary().cend())
        return QString();
    return it.value();
}

QString RomajiConverter::kanjiToRomaji(QChar kanji)
{
    QString reading = lookupKanjiReading(kanji, false);
    if (reading.isEmpty())
        return QString();
    return kanaToRomaji(reading);
}

QString RomajiConverter::kanjiRunToRomaji(const QString &kanjiRun)
{
    ensureDictionaryLoaded();

    // 1. Longest-match word lookup: try the whole run as a word, then
    //    progressively shorter prefixes (minimum length 2). The first
    //    dictionary match wins and the remainder is processed recursively.
    //    This lets multi-character words use their actual word reading
    //    (e.g. 午前 -> ごぜn) instead of the per-character on-reading
    //    concatenation.
    if (kanjiRun.size() >= 2) {
        for (int len = kanjiRun.size(); len >= 2; --len) {
            QString prefix = kanjiRun.left(len);
            QString reading = lookupWordReading(prefix);
            if (!reading.isEmpty()) {
                QString result = kanaToRomaji(reading);
                QString remainder = kanjiRun.mid(len);
                if (!remainder.isEmpty())
                    result += kanjiRunToRomaji(remainder);
                return result;
            }
        }
    }

    // 2. Per-character fallback: compounds use on-readings, single kanji use
    //    kun-readings (with okurigana stripped), then on-readings as fallback.
    const bool compoundContext = kanjiRun.size() >= 2;
    QString result;
    for (const QChar &ch : kanjiRun) {
        QString reading = lookupKanjiReading(ch, compoundContext);
        if (reading.isEmpty()) {
            // No reading found: omit the character deterministically. Raw
            // source characters are never emitted.
            continue;
        }
        result += kanaToRomaji(reading);
    }
    return result;
}

QString RomajiConverter::stripTagSegments(const QString &text)
{
    // A tag segment is "[...]" with any content, optionally followed by a
    // halfwidth or fullwidth colon. Surrounding whitespace around the
    // removed segment is collapsed.
    static const QRegularExpression tagRegex(
        QStringLiteral("\\[[^\\]\\n]*\\][ \\t]*(?::|\\x{FF1A})?[ \\t]*"));
    QString result = text;
    result.remove(tagRegex);
    // Collapse runs of whitespace left behind by removals, then trim.
    static const QRegularExpression spaceRegex(QStringLiteral("[ \\t]{2,}"));
    result.remove(spaceRegex);
    return result.trimmed();
}

QVector<RomajiConverter::RomajiSegment> RomajiConverter::toRomajiSegments(const QString &text)
{
    QVector<RomajiSegment> segments;
    const int len = text.size();
    int i = 0;
    QString current;

    auto flush = [&]() {
        if (current.isEmpty())
            return;
        RomajiSegment seg;
        seg.source = current;
        seg.romaji = toRomaji(current);
        segments.append(seg);
        current.clear();
    };

    while (i < len) {
        QChar ch = text.at(i);

        // Bracketed tag segment: "[...]" plus an optional trailing colon
        // (whitespace between the bracket and the colon is allowed, matching
        // stripTagSegments). Kept as one segment so the source text renders
        // unchanged; its romaji is empty (the tags are stripped in toRomaji).
        // Whitespace after the colon is left to the normal word boundary.
        if (ch == QLatin1Char('[')) {
            int end = text.indexOf(QLatin1Char(']'), i + 1);
            if (end != -1) {
                int j = end + 1;
                int k = j;
                while (k < len && (text.at(k) == QLatin1Char(' ') || text.at(k) == QLatin1Char('\t')))
                    ++k;
                if (k < len && (text.at(k) == QLatin1Char(':') || text.at(k) == QChar(0xFF1A)))
                    j = k + 1;
                RomajiSegment seg;
                seg.source = text.mid(i, j - i);
                seg.romaji.clear(); // metadata: no romaji
                segments.append(seg);
                i = j;
                continue;
            }
            // No closing bracket: fall through and treat "[" as content.
        }

        if (ch == QLatin1Char(' ') || ch == QLatin1Char('\t')) {
            flush();
            i += 1;
            continue;
        }

        // Dictionary word match: a whole dictionary word is emitted as one
        // segment. This wins over a particle split of the same span, so a
        // particle character at the start of a dictionary word never splits
        // it into pieces.
        if (isWordChar(ch)) {
            QString word = longestWordMatch(text, i);
            if (!word.isEmpty()) {
                flush();
                RomajiSegment seg;
                seg.source = word;
                QString reading = RomajiConverter::lookupWordReading(word);
                seg.romaji = RomajiConverter::kanaToRomaji(reading);
                segments.append(seg);
                i += word.size();
                continue;
            }
        }

        QString particle = matchParticleAt(text, i);
        if (!particle.isEmpty() && isStandaloneParticle(text, i, particle.size())) {
            flush();
            RomajiSegment seg;
            seg.source = particle;
            seg.romaji = particleRomaji(particle);
            segments.append(seg);
            i += particle.size();
            continue;
        }

        current += ch;
        i += 1;
    }
    flush();
    return segments;
}

QString RomajiConverter::toRomaji(const QString &text)
{
    // Strip bracketed tag segments (including a following colon) so metadata
    // never leaks into the romaji output.
    const QString source = stripTagSegments(text);

    QString result;
    QString content;
    bool needSpace = false;

    auto flushContent = [&]() {
        if (!content.isEmpty()) {
            if (needSpace && !result.isEmpty()
                && !result.endsWith(QLatin1Char(' '))
                && !result.endsWith(QLatin1Char('\t')))
                result += QLatin1Char(' ');
            result += convertRun(content);
            content.clear();
            needSpace = false;
        }
    };

    auto emitBoundaryChar = [&](QChar ch) {
        flushContent();
        if (needSpace && !result.isEmpty()
            && !result.endsWith(QLatin1Char(' '))
            && !result.endsWith(QLatin1Char('\t')))
            result += QLatin1Char(' ');
        result += ch;
        needSpace = true;
    };

    int len = source.size();
    int i = 0;
    while (i < len) {
        // Dictionary word match wins over a particle split of the same span.
        // A whole dictionary word is accumulated as content so convertRun
        // can use its actual reading, never split by a particle inside it.
        if (isWordChar(source.at(i))) {
            QString word = longestWordMatch(source, i);
            if (!word.isEmpty()) {
                content += word;
                i += word.size();
                continue;
            }
        }

        QString particle = matchParticleAt(source, i);
        if (!particle.isEmpty()) {
            int pLen = particle.size();
            if (isStandaloneParticle(source, i, pLen)) {
                flushContent();
                if (!result.isEmpty()
                    && !result.endsWith(QLatin1Char(' '))
                    && !result.endsWith(QLatin1Char('\t')))
                    result += QLatin1Char(' ');
                result += particleRomaji(particle);
                needSpace = true;
                i += pLen;
                continue;
            }
            // Particle is part of a word: treat as content.
            content += particle;
            i += pLen;
            continue;
        }

        QChar ch = source.at(i);
        if (isKana(ch) || isKanji(ch) || ch.isLetter() || ch.isNumber()) {
            content += ch;
            i += 1;
        } else if (ch == QLatin1Char(' ') || ch == QLatin1Char('\t')) {
            flushContent();
            result += ch;
            needSpace = false;
            i += 1;
        } else {
            emitBoundaryChar(ch);
            i += 1;
        }
    }
    flushContent();
    return result;
}
