#include "LyricModel.h"

#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QRegularExpression>
#include <QXmlStreamReader>
#include <QDebug>
#include <cmath>
#include <algorithm>

#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

LyricModel::LyricModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

int LyricModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid()) return 0;
    return m_lines.size();
}

QVariant LyricModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_lines.size()) {
        return QVariant();
    }

    const auto &item = m_lines[index.row()];
    switch (role) {
    case TimeMsRole:
        return item.timeMs;
    case TextRole:
        return item.text;
    case TransRole:
        return item.trans;
    case IsActiveRole:
        return (index.row() == m_activeIndex);
    case HasWordsRole:
        return item.hasWords;
    case WordsRole:
        return item.words;
    default:
        return QVariant();
    }
}

QHash<int, QByteArray> LyricModel::roleNames() const
{
    QHash<int, QByteArray> roles;
    roles[TimeMsRole] = "timeMs";
    roles[TextRole] = "text";
    roles[TransRole] = "trans";
    roles[IsActiveRole] = "isActive";
    roles[HasWordsRole] = "hasWords";
    roles[WordsRole] = "words";
    return roles;
}

qint64 LyricModel::getTimeMs(int index) const
{
    if (index >= 0 && index < m_lines.size()) {
        return m_lines[index].timeMs;
    }
    return 0;
}

bool LyricModel::hasWords(int index) const
{
    if (index >= 0 && index < m_lines.size()) {
        return m_lines[index].hasWords;
    }
    return false;
}

QVariantList LyricModel::getWords(int index) const
{
    if (index >= 0 && index < m_lines.size()) {
        return m_lines[index].words;
    }
    return QVariantList();
}

void LyricModel::clear()
{
    m_fromExternalFallback = false;
    if (m_lines.isEmpty()) {
        if (m_activeIndex != -1) {
            m_activeIndex = -1;
            emit activeIndexChanged(m_activeIndex);
        }
        if (m_currentPositionMs != 0) {
            m_currentPositionMs = 0;
            emit currentPositionMsChanged(0);
        }
        return;
    }

    beginResetModel();
    m_lines.clear();
    m_activeIndex = -1;
    m_currentPositionMs = 0;
    endResetModel();

    emit countChanged();
    emit hasLyricsChanged();
    if (m_hasTranslation) {
        m_hasTranslation = false;
        emit hasTranslationChanged();
    }
    emit activeIndexChanged(m_activeIndex);
    emit currentPositionMsChanged(0);
}

static QString decodeId3v2Text(const QByteArray &data)
{
    if (data.size() <= 1) return QString();
    uint8_t enc = static_cast<uint8_t>(data[0]);
    QByteArray content = data.mid(1);

    if (enc == 0) {
        // ISO-8859-1 or GBK/local 8-bit text
        while (!content.isEmpty() && content.endsWith('\0')) content.chop(1);
        if (content.isEmpty()) return QString();
        QString s = QString::fromUtf8(content);
        if (!s.contains(QChar::ReplacementCharacter)) return s.trimmed();
        return QString::fromLatin1(content).trimmed();
    } else if (enc == 1) {
        // UTF-16 with BOM
        while (content.size() >= 2 && content[content.size() - 1] == '\0' && content[content.size() - 2] == '\0') content.chop(2);
        if (content.size() < 2) return QString();
        uint8_t b0 = static_cast<uint8_t>(content[0]);
        uint8_t b1 = static_cast<uint8_t>(content[1]);
        bool be = (b0 == 0xFE && b1 == 0xFF);
        int start = ( (b0 == 0xFF && b1 == 0xFE) || be ) ? 2 : 0;
        const ushort *src = reinterpret_cast<const ushort*>(content.constData() + start);
        int len = (content.size() - start) / 2;
        QString s;
        s.reserve(len);
        for (int i = 0; i < len; ++i) {
            ushort val = src[i];
            if (be) val = ((val >> 8) & 0xFF) | ((val << 8) & 0xFF00);
            if (val != 0) s.append(QChar(val));
        }
        return s.trimmed();
    } else if (enc == 2) {
        // UTF-16BE without BOM
        while (content.size() >= 2 && content[content.size() - 1] == '\0' && content[content.size() - 2] == '\0') content.chop(2);
        const ushort *src = reinterpret_cast<const ushort*>(content.constData());
        int len = content.size() / 2;
        QString s;
        s.reserve(len);
        for (int i = 0; i < len; ++i) {
            ushort val = src[i];
            val = ((val >> 8) & 0xFF) | ((val << 8) & 0xFF00);
            if (val != 0) s.append(QChar(val));
        }
        return s.trimmed();
    } else if (enc == 3) {
        // UTF-8
        while (!content.isEmpty() && content.endsWith('\0')) content.chop(1);
        return QString::fromUtf8(content).trimmed();
    }
    return QString();
}

static QString extractUsltLyrics(const QByteArray &content)
{
    if (content.size() <= 4) return QString();
    uint8_t enc = static_cast<uint8_t>(content[0]);
    int pos = 4; // skip enc (1 byte) + language (3 bytes)
    // Find null terminator for description
    if (enc == 0 || enc == 3) {
        while (pos < content.size() && content[pos] != '\0') pos++;
        if (pos < content.size()) pos++;
    } else {
        while (pos + 1 < content.size() && !(content[pos] == '\0' && content[pos + 1] == '\0')) pos += 2;
        if (pos + 1 < content.size()) pos += 2;
    }
    if (pos >= content.size()) return QString();

    QByteArray lyricData;
    lyricData.append(static_cast<char>(enc));
    lyricData.append(content.mid(pos));
    return decodeId3v2Text(lyricData);
}

QString LyricModel::extractEmbeddedLyrics(const QString &audioPath)
{
    QFile file(audioPath);
    if (!file.open(QIODevice::ReadOnly)) return QString();

    QByteArray header = file.read(10);
    if (header.size() < 4) return QString();

    QString lyrics;

    // 1. Check ID3v2 (MP3, WAV, FLAC with ID3 header)
    if (header.startsWith("ID3")) {
        int version = static_cast<uint8_t>(header[3]);
        int tagSize = ((static_cast<uint8_t>(header[6]) & 0x7F) << 21)
                    | ((static_cast<uint8_t>(header[7]) & 0x7F) << 14)
                    | ((static_cast<uint8_t>(header[8]) & 0x7F) << 7)
                    | (static_cast<uint8_t>(header[9]) & 0x7F);

        if (tagSize > 0 && tagSize < 30 * 1024 * 1024) {
            QByteArray tagData = file.read(tagSize);
            if (version == 2) {
                int pos = 0;
                while (pos + 6 <= tagData.size()) {
                    QByteArray frameId = tagData.mid(pos, 3);
                    if (frameId[0] == 0) break;
                    int frameSize = (static_cast<uint8_t>(tagData[pos + 3]) << 16)
                                  | (static_cast<uint8_t>(tagData[pos + 4]) << 8)
                                  | static_cast<uint8_t>(tagData[pos + 5]);
                    if (frameSize <= 0 || pos + 6 + frameSize > tagData.size()) break;
                    if (frameId == "ULT") {
                        lyrics = extractUsltLyrics(tagData.mid(pos + 6, frameSize));
                        if (!lyrics.isEmpty()) return lyrics;
                    }
                    pos += 6 + frameSize;
                }
            } else {
                int pos = 0;
                while (pos + 10 <= tagData.size()) {
                    QByteArray frameId = tagData.mid(pos, 4);
                    if (frameId[0] == 0) break;
                    int frameSize = 0;
                    if (version == 4) {
                        frameSize = ((static_cast<uint8_t>(tagData[pos + 4]) & 0x7F) << 21)
                                  | ((static_cast<uint8_t>(tagData[pos + 5]) & 0x7F) << 14)
                                  | ((static_cast<uint8_t>(tagData[pos + 6]) & 0x7F) << 7)
                                  | (static_cast<uint8_t>(tagData[pos + 7]) & 0x7F);
                    } else {
                        frameSize = (static_cast<uint8_t>(tagData[pos + 4]) << 24)
                                  | (static_cast<uint8_t>(tagData[pos + 5]) << 16)
                                  | (static_cast<uint8_t>(tagData[pos + 6]) << 8)
                                  | static_cast<uint8_t>(tagData[pos + 7]);
                    }
                    if (frameSize <= 0 || pos + 10 + frameSize > tagData.size()) break;

                    if (frameId == "USLT" || frameId == "SYLT") {
                        lyrics = extractUsltLyrics(tagData.mid(pos + 10, frameSize));
                        if (!lyrics.isEmpty()) return lyrics;
                    } else if (frameId == "TXXX") {
                        // TXXX uses text encoding, then description, then text
                        QByteArray txxxData = tagData.mid(pos + 10, frameSize);
                        if (txxxData.size() > 1) {
                            uint8_t enc = static_cast<uint8_t>(txxxData[0]);
                            int tpos = 1;
                            if (enc == 0 || enc == 3) {
                                while (tpos < txxxData.size() && txxxData[tpos] != '\0') tpos++;
                                if (tpos < txxxData.size()) tpos++;
                            } else {
                                while (tpos + 1 < txxxData.size() && !(txxxData[tpos] == '\0' && txxxData[tpos + 1] == '\0')) tpos += 2;
                                if (tpos + 1 < txxxData.size()) tpos += 2;
                            }
                            if (tpos < txxxData.size()) {
                                QByteArray descData;
                                descData.append(static_cast<char>(enc));
                                descData.append(txxxData.mid(1, tpos - 1));
                                QString desc = decodeId3v2Text(descData).toUpper();
                                if (desc == "LYRICS" || desc == "UNSYNCEDLYRICS") {
                                    QByteArray valData;
                                    valData.append(static_cast<char>(enc));
                                    valData.append(txxxData.mid(tpos));
                                    lyrics = decodeId3v2Text(valData);
                                    if (!lyrics.isEmpty()) return lyrics;
                                }
                            }
                        }
                    }
                    pos += 10 + frameSize;
                }
            }
        }
        
        // Advance header to next block after ID3 for FLAC check
        header = file.read(10);
        if (header.size() < 4) return QString();
    }

    // 2. FLAC files
    if (header.startsWith("fLaC")) {
        // file.pos() is currently at header start + 10. We need to seek to header start + 4
        file.seek(file.pos() - header.size() + 4);
        bool isLast = false;
        while (!isLast && !file.atEnd()) {
            QByteArray blockHeader = file.read(4);
            if (blockHeader.size() < 4) break;

            uint8_t b0 = static_cast<uint8_t>(blockHeader[0]);
            isLast = (b0 & 0x80) != 0;
            int blockType = b0 & 0x7F;
            int blockLength = (static_cast<uint8_t>(blockHeader[1]) << 16)
                            | (static_cast<uint8_t>(blockHeader[2]) << 8)
                            | static_cast<uint8_t>(blockHeader[3]);

            if (blockLength <= 0 || blockLength > 50 * 1024 * 1024) break;

            if (blockType == 4) { // VORBIS_COMMENT block
                QByteArray commentData = file.read(blockLength);
                if (commentData.size() >= 8) {
                    int pos = 0;
                    uint32_t vendorLen = static_cast<uint8_t>(commentData[pos])
                                       | (static_cast<uint8_t>(commentData[pos+1]) << 8)
                                       | (static_cast<uint8_t>(commentData[pos+2]) << 16)
                                       | (static_cast<uint8_t>(commentData[pos+3]) << 24);
                    pos += 4 + vendorLen;
                    if (pos + 4 <= commentData.size()) {
                        uint32_t count = static_cast<uint8_t>(commentData[pos])
                                       | (static_cast<uint8_t>(commentData[pos+1]) << 8)
                                       | (static_cast<uint8_t>(commentData[pos+2]) << 16)
                                       | (static_cast<uint8_t>(commentData[pos+3]) << 24);
                        pos += 4;
                        for (uint32_t i = 0; i < count && pos + 4 <= commentData.size(); ++i) {
                            uint32_t commentLen = static_cast<uint8_t>(commentData[pos])
                                                | (static_cast<uint8_t>(commentData[pos+1]) << 8)
                                                | (static_cast<uint8_t>(commentData[pos+2]) << 16)
                                                | (static_cast<uint8_t>(commentData[pos+3]) << 24);
                            pos += 4;
                            if (pos + commentLen > static_cast<uint32_t>(commentData.size())) break;

                            QString comment = QString::fromUtf8(commentData.mid(pos, commentLen));
                            pos += commentLen;

                            int eq = comment.indexOf('=');
                            if (eq > 0) {
                                QString key = comment.left(eq).trimmed().toUpper();
                                if (key == "LYRICS" || key == "UNSYNCEDLYRICS" || key == "SYNCED LYRICS" || key == "LYRIC" || key == "UNSYNCED LYRICS") {
                                    QString val = comment.mid(eq + 1).trimmed();
                                    if (!val.isEmpty()) return val;
                                }
                            }
                        }
                    }
                }
            } else {
                file.seek(file.pos() + blockLength);
            }
        }
    }

    return QString();
}

// Scan the raw file bytes for an embedded TTML document. MP4/M4A text tracks
// store TTML as sample bytes and tags may hold TTML XML, so a validated scan
// covers every embedded TTML source without re-parsing the container format.
// Malformed or absent content yields an empty string and never throws.
QString LyricModel::extractEmbeddedTtml(const QString &audioPath)
{
    QFile file(audioPath);
    if (!file.open(QIODevice::ReadOnly)) return QString();

    QByteArray bytes = file.readAll();
    file.close();
    if (bytes.isEmpty()) return QString();

    QList<int> positions;
    int pos = 0;
    while ((pos = bytes.indexOf("<?xml", pos)) != -1) {
        positions.append(pos);
        pos += 4;
    }
    pos = 0;
    while ((pos = bytes.indexOf("<tt", pos)) != -1) {
        // Only treat "<tt" as a root tag when a delimiter follows.
        if (pos + 3 < bytes.size()) {
            char c = bytes.at(pos + 3);
            if (c == ' ' || c == '>' || c == ':' || c == '\t' || c == '/') {
                positions.append(pos);
            }
        }
        pos += 3;
    }
    std::sort(positions.begin(), positions.end());
    positions.erase(std::unique(positions.begin(), positions.end()), positions.end());

    for (int p : positions) {
        QByteArray candidate;
        int end = bytes.indexOf("</tt", p);
        if (end != -1) {
            int gt = bytes.indexOf('>', end);
            if (gt != -1) {
                candidate = bytes.mid(p, gt + 1 - p);
            }
        }
        if (candidate.isEmpty()) {
            candidate = bytes.mid(p);
        }
        if (isTtmlContent(QString::fromUtf8(candidate))) {
            return QString::fromUtf8(candidate);
        }
    }

    return QString();
}

// Quick structural check that a string is a TTML document. The real validation
// happens in parseTtmlContent, which safely ignores malformed XML.
bool LyricModel::isTtmlContent(const QString &content)
{
    const QString t = content.trimmed();
    if (t.isEmpty()) return false;
    if (t.startsWith(QLatin1String("<?xml"))) {
        return t.contains(QLatin1String("<tt")) && t.contains(QLatin1String("<p"));
    }
    if (t.startsWith(QLatin1String("<tt"))) {
        return true;
    }
    return false;
}

// Parse a TTML time expression into milliseconds. Supports HH:MM:SS.mmm,
// HH:MM:SS:fff (frames, using the given frame rate), MM:SS.mmm and SS.mmm.
qint64 LyricModel::parseTtmlTime(const QString &expr, int frameRate)
{
    const QString e = expr.trimmed();
    if (e.isEmpty()) return 0;

    auto toMs = [](const QString &s) -> qint64 {
        int dot = s.indexOf(QLatin1Char('.'));
        bool ok = false;
        if (dot < 0) {
            return static_cast<qint64>(std::round(s.toDouble(&ok) * 1000.0));
        }
        double sec = s.left(dot).toDouble(&ok);
        if (!ok) return 0;
        QString fracStr = s.mid(dot + 1);
        double frac = fracStr.toDouble(&ok);
        if (!ok) return 0;
        double scale = std::pow(10.0, fracStr.length());
        return static_cast<qint64>(std::round((sec + frac / scale) * 1000.0));
    };

    const int colons = e.count(QLatin1Char(':'));
    QStringList parts = e.split(QLatin1Char(':'));

    if (colons == 3) {
        // HH:MM:SS:fff (frames)
        if (parts.size() != 4) return 0;
        bool ok = false;
        double hh = parts[0].toDouble(&ok); if (!ok) return 0;
        double mm = parts[1].toDouble(&ok); if (!ok) return 0;
        double ss = parts[2].toDouble(&ok); if (!ok) return 0;
        double ff = parts[3].toDouble(&ok); if (!ok) return 0;
        int fr = frameRate > 0 ? frameRate : 25;
        return static_cast<qint64>(std::round((hh * 3600.0 + mm * 60.0 + ss) * 1000.0 + (ff * 1000.0 / fr)));
    }
    if (colons == 2) {
        // HH:MM:SS.mmm
        if (parts.size() != 3) return 0;
        bool ok = false;
        double hh = parts[0].toDouble(&ok); if (!ok) return 0;
        double mm = parts[1].toDouble(&ok); if (!ok) return 0;
        return static_cast<qint64>(std::round((hh * 3600.0 + mm * 60.0) * 1000.0)) + toMs(parts[2]);
    }
    if (colons == 1) {
        // MM:SS.mmm
        if (parts.size() != 2) return 0;
        bool ok = false;
        double mm = parts[0].toDouble(&ok); if (!ok) return 0;
        return static_cast<qint64>(std::round(mm * 60.0 * 1000.0)) + toMs(parts[1]);
    }
    // SS.mmm
    return toMs(e);
}

void LyricModel::loadLyrics(const QString &audioPath)
{
    clear();
    if (audioPath.isEmpty()) return;

    QFileInfo fi(audioPath);
    QString dir = fi.absolutePath();
    QString base = fi.completeBaseName();

    // 1. Embedded word/line lyrics (ID3 USLT/ULT/TXXX, FLAC Vorbis comments).
    //    TTML content found in a lyrics tag is skipped here and resolved in
    //    step 2 so each embedded format is normalized by its own parser.
    QString embedded = extractEmbeddedLyrics(audioPath);
    if (!embedded.isEmpty() && !isTtmlContent(embedded)) {
        parseLrcContent(embedded);
        if (!m_lines.isEmpty()) {
            qDebug() << "[LyricModel] Successfully loaded embedded word/line lyrics from:" << audioPath << "lines:" << m_lines.size();
            return;
        }
    }

    // 2. Embedded TTML (MP4/M4A text tracks, or a TTML lyrics tag).
    QString ttml = extractEmbeddedTtml(audioPath);
    if (ttml.isEmpty() && isTtmlContent(embedded)) {
        ttml = embedded;
    }
    if (!ttml.isEmpty()) {
        parseTtmlContent(ttml);
        if (!m_lines.isEmpty()) {
            qDebug() << "[LyricModel] Successfully loaded embedded TTML lyrics from:" << audioPath << "lines:" << m_lines.size();
            return;
        }
    }

    // 3. Same-name external LRC file in the audio directory.
    QStringList candidates;
    candidates << (base + ".lrc") << (base + ".LRC") << (base + ".Lrc")
               << (fi.fileName() + ".lrc") << (fi.fileName() + ".LRC");
    for (const QString &c : candidates) {
        QString p = dir + "/" + c;
        if (QFileInfo::exists(p)) {
            QString content = readFileWithEncoding(p);
            if (!content.isEmpty()) {
                parseLrcContent(content);
                if (!m_lines.isEmpty()) {
                    m_fromExternalFallback = true;
                    qDebug() << "[LyricModel] Successfully loaded external lyrics from:" << p << "lines:" << m_lines.size();
                    return;
                }
            }
        }
    }

    // 4. Explicit no-lyrics state: the model stays cleared (hasLyrics == false).
    qDebug() << "[LyricModel] No lyrics found (embedded or external) for:" << audioPath;
}

void LyricModel::loadLrcContent(const QString &content)
{
    if (content.trimmed().isEmpty()) return;
    clear();
    parseLrcContent(content);
}

void LyricModel::loadTtmlContent(const QString &content)
{
    if (content.trimmed().isEmpty()) return;
    clear();
    parseTtmlContent(content);
}

void LyricModel::updatePosition(qint64 positionMs)
{
    if (m_currentPositionMs != positionMs) {
        m_currentPositionMs = positionMs;
        emit currentPositionMsChanged(m_currentPositionMs);
    }

    if (m_lines.isEmpty()) {
        if (m_activeIndex != -1) {
            m_activeIndex = -1;
            emit activeIndexChanged(-1);
        }
        return;
    }

    int newIndex = -1;
    for (int i = 0; i < m_lines.size(); ++i) {
        if (positionMs >= m_lines[i].timeMs) {
            newIndex = i;
        } else {
            break;
        }
    }

    if (m_activeIndex != newIndex) {
        int oldIndex = m_activeIndex;
        m_activeIndex = newIndex;
        emit activeIndexChanged(m_activeIndex);

        if (oldIndex >= 0 && oldIndex < m_lines.size()) {
            QModelIndex idx = index(oldIndex, 0);
            emit dataChanged(idx, idx, {IsActiveRole});
        }
        if (newIndex >= 0 && newIndex < m_lines.size()) {
            QModelIndex idx = index(newIndex, 0);
            emit dataChanged(idx, idx, {IsActiveRole});
        }
    }
}

bool LyricModel::parseInlineTimestamp(const QString &tag, qint64 &timeMs)
{
    double sec = 0.0;
    if (parseTimestamp(tag.trimmed(), sec)) {
        timeMs = static_cast<qint64>(std::round(sec * 1000.0));
        return true;
    }
    return false;
}

QString LyricModel::stripInlineTags(const QString &str)
{
    static const QRegularExpression stripTagRegex(QStringLiteral("<\\s*\\d+:\\d{1,2}(?:[.:]\\d{1,3})?\\s*>"));
    QString result = str;
    result.remove(stripTagRegex);
    return result.trimmed();
}

void LyricModel::parseLrcContent(const QString &content)
{
    struct ParsedRawLine {
        double timeSec{0.0};
        QString rawText;
        bool hasInlineWords{false};
        QVector<LyricWord> parsedWords;
        QString cleanText;
    };
    QVector<ParsedRawLine> rawItems;

    static const QRegularExpression inlineTagRegex(QStringLiteral("<\\s*(\\d+:\\d{1,2}(?:[.:]\\d{1,3})?)\\s*>"));

    const QStringList lines = content.split(QRegularExpression(QStringLiteral("[\r\n]+")), Qt::SkipEmptyParts);

    for (const QString &rawLine : lines) {
        QString line = rawLine.trimmed();
        if (line.isEmpty()) continue;

        QVector<double> timestamps;
        int textStart = 0;
        int i = 0;

        while (i < line.length()) {
            if (line[i] == QLatin1Char('[')) {
                int end = line.indexOf(QLatin1Char(']'), i + 1);
                if (end != -1) {
                    QString tag = line.mid(i + 1, end - i - 1);
                    double sec = 0.0;
                    if (parseTimestamp(tag, sec)) {
                        timestamps.append(sec);
                        i = end + 1;
                        textStart = i;
                        continue;
                    }
                }
            }
            break;
        }

        QString lyricText = line.mid(textStart).trimmed();

        struct TagMatch {
            qsizetype start;
            qsizetype end;
            qint64 timeMs;
        };
        QVector<TagMatch> tagMatches;
        auto it = inlineTagRegex.globalMatch(lyricText);
        while (it.hasNext()) {
            auto m = it.next();
            qint64 tMs = 0;
            if (parseInlineTimestamp(m.captured(1), tMs)) {
                tagMatches.append({m.capturedStart(), m.capturedEnd(), tMs});
            }
        }

        if (timestamps.isEmpty() && !tagMatches.isEmpty() && tagMatches[0].start == 0) {
            timestamps.append(static_cast<double>(tagMatches[0].timeMs) / 1000.0);
        }

        if (timestamps.isEmpty() && !line.startsWith(QLatin1Char('['))) {
            QString stripped = stripInlineTags(lyricText);
            if (!stripped.isEmpty()) {
                ParsedRawLine item;
                item.timeSec = 0.0;
                item.rawText = lyricText;
                item.cleanText = stripped;
                item.hasInlineWords = false;
                rawItems.append(item);
            }
            continue;
        }

        for (double t : timestamps) {
            qint64 lineTimeMs = static_cast<qint64>(std::round(t * 1000.0));
            ParsedRawLine item;
            item.timeSec = t;
            item.rawText = lyricText;

            if (tagMatches.isEmpty()) {
                item.hasInlineWords = false;
                item.cleanText = stripInlineTags(lyricText);
            } else {
                item.hasInlineWords = true;
                QVector<LyricWord> words;

                if (tagMatches[0].start > 0) {
                    QString before = lyricText.mid(0, tagMatches[0].start);
                    if (!before.isEmpty()) {
                        LyricWord w;
                        w.text = before;
                        w.startMs = lineTimeMs;
                        w.endMs = tagMatches[0].timeMs;
                        words.append(w);
                    }
                }

                for (int k = 0; k < tagMatches.size(); ++k) {
                    qsizetype chunkStart = tagMatches[k].end;
                    qsizetype chunkEnd = (k + 1 < tagMatches.size()) ? tagMatches[k + 1].start : lyricText.length();
                    QString chunk = lyricText.mid(chunkStart, chunkEnd - chunkStart);

                    if (!chunk.isEmpty()) {
                        LyricWord w;
                        w.text = chunk;
                        w.startMs = tagMatches[k].timeMs;
                        if (k + 1 < tagMatches.size()) {
                            w.endMs = tagMatches[k + 1].timeMs;
                        } else {
                            w.endMs = w.startMs + 500;
                        }
                        words.append(w);
                    }
                }

                QString clean;
                for (const auto &w : words) {
                    clean += w.text;
                }
                clean = stripInlineTags(clean);
                item.cleanText = clean.trimmed();
                if (item.cleanText.isEmpty()) {
                    item.cleanText = stripInlineTags(lyricText);
                }
                item.parsedWords = words;
            }

            rawItems.append(item);
        }
    }

    bool hasTimestamps = false;
    for (const auto &item : rawItems) {
        if (item.timeSec > 0.001) {
            hasTimestamps = true;
            break;
        }
    }

    QVector<LyricItem> result;
    if (!hasTimestamps) {
        for (const auto &item : rawItems) {
            if (!item.cleanText.isEmpty()) {
                LyricItem li;
                li.timeMs = 0;
                li.text = item.cleanText;
                li.trans = QString();
                li.hasWords = false;
                result.append(li);
            }
        }
    } else {
        std::stable_sort(rawItems.begin(), rawItems.end(), [](const ParsedRawLine &a, const ParsedRawLine &b) {
            return a.timeSec < b.timeSec;
        });

        int i = 0;
        while (i < rawItems.size()) {
            double time = rawItems[i].timeSec;
            QString text = rawItems[i].cleanText;
            bool hasWords = rawItems[i].hasInlineWords;
            QVector<LyricWord> words = rawItems[i].parsedWords;
            QString trans;

            int j = i + 1;
            while (j < rawItems.size() && std::abs(rawItems[j].timeSec - time) < 0.05) {
                const QString &nextClean = rawItems[j].cleanText;
                if (trans.isEmpty() && isLikelyTranslation(nextClean)) {
                    trans = nextClean;
                    j++;
                    break;
                }
                break;
            }

            if (hasWords && !words.isEmpty()) {
                int nextIndex = (j > i + 1) ? j : (i + 1);
                if (nextIndex < rawItems.size()) {
                    qint64 nextTimeMs = static_cast<qint64>(std::round(rawItems[nextIndex].timeSec * 1000.0));
                    if (words.last().endMs > nextTimeMs && nextTimeMs > words.last().startMs) {
                        words.last().endMs = nextTimeMs;
                    }
                }
            }

            LyricItem item;
            item.timeMs = static_cast<qint64>(std::round(time * 1000.0));
            item.text = text;
            item.trans = stripInlineTags(trans);
            item.hasWords = hasWords && !words.isEmpty();

            QVariantList vWords;
            vWords.reserve(words.size());
            for (const auto &w : words) {
                QVariantMap wm;
                wm[QStringLiteral("text")] = w.text;
                wm[QStringLiteral("startMs")] = w.startMs;
                wm[QStringLiteral("endMs")] = w.endMs;
                vWords.append(wm);
            }
            item.words = vWords;

            result.append(item);

            i = (j > i + 1) ? j : (i + 1);
        }
    }

    bool hasTrans = false;
    for (const auto &it : result) {
        if (!it.trans.isEmpty()) {
            hasTrans = true;
            break;
        }
    }

    beginResetModel();
    m_lines = result;
    m_activeIndex = -1;
    endResetModel();

    emit countChanged();
    emit hasLyricsChanged();
    if (m_hasTranslation != hasTrans) {
        m_hasTranslation = hasTrans;
        emit hasTranslationChanged();
    }
    emit activeIndexChanged(m_activeIndex);
}

// Normalize a TTML document into the same LyricItem presentation used by LRC:
// each <p> becomes one line with timeMs/text, and <s>/<span> word spans become
// the per-word timing used by timestamp highlighting. Malformed XML is parsed
// up to the point of failure and never throws.
void LyricModel::parseTtmlContent(const QString &content)
{
    struct TtmlSeg {
        bool isWord = false;
        QString text;
        qint64 startMs = 0;
        qint64 endMs = 0;
    };

    QXmlStreamReader reader(content.toUtf8());

    QVector<LyricItem> result;
    int frameRate = 25;

    bool inP = false;
    qint64 pBegin = 0;
    qint64 pEnd = 0;
    QVector<TtmlSeg> segs;
    QString textBuf;
    bool inWord = false;
    QString wordText;
    qint64 wordStart = 0;
    qint64 wordEnd = 0;

    auto flushTextBuf = [&]() {
        if (!textBuf.isEmpty()) {
            TtmlSeg seg;
            seg.isWord = false;
            seg.text = textBuf;
            segs.append(seg);
            textBuf.clear();
        }
    };

    auto flushWord = [&]() {
        if (!inWord) return;
        if (!wordText.isEmpty()) {
            TtmlSeg seg;
            seg.isWord = true;
            seg.text = wordText;
            seg.startMs = wordStart;
            seg.endMs = wordEnd;
            segs.append(seg);
        }
        inWord = false;
        wordText.clear();
    };

    auto finalizeP = [&]() {
        flushWord();
        flushTextBuf();
        if (!inP) return;
        inP = false;

        bool hasWords = false;
        for (const auto &s : segs) {
            if (s.isWord) { hasWords = true; break; }
        }

        LyricItem item;
        item.timeMs = pBegin;

        if (!hasWords) {
            QString text;
            for (const auto &s : segs) text += s.text;
            item.text = text.trimmed();
            item.hasWords = false;
        } else {
            QVector<TtmlSeg> ordered;
            qint64 prevEnd = pBegin;
            for (int i = 0; i < segs.size(); ++i) {
                TtmlSeg seg = segs[i];
                if (seg.isWord) {
                    if (seg.startMs <= 0) seg.startMs = prevEnd;
                    qint64 nextStart = (i + 1 < segs.size() && segs[i + 1].isWord) ? segs[i + 1].startMs : pEnd;
                    if (seg.endMs <= 0 || seg.endMs <= seg.startMs) seg.endMs = nextStart > seg.startMs ? nextStart : seg.startMs + 500;
                    prevEnd = seg.endMs;
                    ordered.append(seg);
                } else {
                    qint64 end = (i + 1 < segs.size() && segs[i + 1].isWord) ? segs[i + 1].startMs : pEnd;
                    if (end <= prevEnd) end = prevEnd + 500;
                    seg.startMs = prevEnd;
                    seg.endMs = end;
                    prevEnd = end;
                    ordered.append(seg);
                }
            }
            QString text;
            for (const auto &s : ordered) text += s.text;
            item.text = text.trimmed();
            item.hasWords = true;
            for (const auto &s : ordered) {
                QVariantMap wm;
                wm[QStringLiteral("text")] = s.text;
                wm[QStringLiteral("startMs")] = s.startMs;
                wm[QStringLiteral("endMs")] = s.endMs;
                item.words.append(wm);
            }
        }

        if (!item.text.isEmpty() || !item.words.isEmpty()) {
            result.append(item);
        }
        segs.clear();
    };

    while (!reader.atEnd() && !reader.hasError()) {
        reader.readNext();
        if (reader.isStartElement()) {
            const QString name = reader.name().toString();
            if (name == QLatin1String("tt")) {
                int fr = reader.attributes().value(QLatin1String("frameRate")).toInt();
                if (fr > 0) frameRate = fr;
            } else if (name == QLatin1String("p") && !inP) {
                inP = true;
                segs.clear();
                textBuf.clear();
                inWord = false;
                wordText.clear();
                pBegin = parseTtmlTime(reader.attributes().value(QLatin1String("begin")).toString(), frameRate);
                pEnd = parseTtmlTime(reader.attributes().value(QLatin1String("end")).toString(), frameRate);
                if (pEnd < pBegin) pEnd = pBegin;
            } else if ((name == QLatin1String("s") || name == QLatin1String("span")) && inP) {
                flushTextBuf();
                inWord = true;
                wordText.clear();
                wordStart = parseTtmlTime(reader.attributes().value(QLatin1String("begin")).toString(), frameRate);
                wordEnd = parseTtmlTime(reader.attributes().value(QLatin1String("end")).toString(), frameRate);
                if (wordStart <= 0) wordStart = pBegin;
                if (wordEnd <= 0) wordEnd = pEnd;
            }
        } else if (reader.isEndElement()) {
            const QString name = reader.name().toString();
            if (name == QLatin1String("s") || name == QLatin1String("span")) {
                flushWord();
            } else if (name == QLatin1String("p")) {
                finalizeP();
            } else if (name == QLatin1String("tt")) {
                break;
            }
        } else if (reader.isCharacters() && inP) {
            if (inWord) {
                wordText += reader.text().toString();
            } else {
                textBuf += reader.text().toString();
            }
        }
    }

    // Finalize a trailing <p> that was not closed (malformed document).
    if (inP) {
        finalizeP();
    }

    std::stable_sort(result.begin(), result.end(), [](const LyricItem &a, const LyricItem &b) {
        return a.timeMs < b.timeMs;
    });

    beginResetModel();
    m_lines = result;
    m_activeIndex = -1;
    endResetModel();

    emit countChanged();
    emit hasLyricsChanged();
    if (m_hasTranslation) {
        m_hasTranslation = false;
        emit hasTranslationChanged();
    }
    emit activeIndexChanged(m_activeIndex);
}

bool LyricModel::parseTimestamp(const QString &tag, double &seconds)
{
    QStringList parts = tag.split(QLatin1Char(':'));
    if (parts.size() < 2) return false;

    bool ok = false;
    double mins = parts[0].toDouble(&ok);
    if (!ok) return false;

    double secs = 0.0;
    if (parts.size() == 2) {
        secs = parts[1].toDouble(&ok);
        if (!ok) return false;
    } else if (parts.size() == 3) {
        double s = parts[1].toDouble(&ok);
        if (!ok) return false;
        double f = parts[2].toDouble(&ok);
        if (!ok) return false;
        secs = s + f / 100.0;
    } else {
        return false;
    }

    seconds = mins * 60.0 + secs;
    return true;
}

bool LyricModel::isLikelyTranslation(const QString &str)
{
    for (const QChar &ch : str) {
        ushort u = ch.unicode();
        if (u >= 0x4E00 && u <= 0x9FFF) {
            return true;
        }
    }
    return false;
}

bool LyricModel::isLikelyRomaji(const QString &str)
{
    for (const QChar &ch : str) {
        if (ch.unicode() > 127) return false;
    }
    return true;
}

QString LyricModel::readFileWithEncoding(const QString &filePath)
{
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        return QString();
    }

    QByteArray bytes = file.readAll();
    file.close();

    if (bytes.isEmpty()) return QString();

    // Check UTF-8 BOM
    if (bytes.startsWith("\xEF\xBB\xBF")) {
        bytes = bytes.mid(3);
        return QString::fromUtf8(bytes);
    }

    // Check if valid UTF-8
    QString utf8Str = QString::fromUtf8(bytes);
    if (!utf8Str.contains(QChar::ReplacementCharacter)) {
        return utf8Str;
    }

    // Fallback: GB18030 / System codepage
#if defined(Q_OS_WIN)
    int wlen = MultiByteToWideChar(54936, 0, bytes.constData(), bytes.size(), nullptr, 0);
    if (wlen > 0) {
        std::wstring wstr(wlen, 0);
        MultiByteToWideChar(54936, 0, bytes.constData(), bytes.size(), &wstr[0], wlen);
        return QString::fromStdWString(wstr);
    }
    wlen = MultiByteToWideChar(CP_ACP, 0, bytes.constData(), bytes.size(), nullptr, 0);
    if (wlen > 0) {
        std::wstring wstr(wlen, 0);
        MultiByteToWideChar(CP_ACP, 0, bytes.constData(), bytes.size(), &wstr[0], wlen);
        return QString::fromStdWString(wstr);
    }
#endif

    return QString::fromLocal8Bit(bytes);
}
