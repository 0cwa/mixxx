// The layout and the scaling of the waveforms were derived from the
// documentation and source code of rbxport
// (https://github.com/chrisle/rbxport), copyright (c) 2026 Chris Le, which is
// licensed under the GNU General Public License, version 2 or later.

#include "library/rekordbox/rekordboxanlzwriter.h"

#include <QtEndian>
#include <algorithm>
#include <cmath>

#include "library/rekordbox/rekordboxexport.h"

namespace mixxx {
namespace rekordbox {

namespace {

constexpr int kMaxBasicHotCues = 3; // A to C
constexpr int kMaxHotCues = 16;     // A to P

QByteArray u32(quint32 value) {
    QByteArray bytes(4, '\0');
    qToBigEndian(value, bytes.data());
    return bytes;
}

QByteArray u16(quint16 value) {
    QByteArray bytes(2, '\0');
    qToBigEndian(value, bytes.data());
    return bytes;
}

QByteArray u8(int value) {
    return QByteArray(1, static_cast<char>(value));
}

QByteArray toUtf16(const QString& text) {
    QByteArray bytes;
    bytes.reserve(2 * (text.size() + 1));
    for (const QChar c : text) {
        bytes += u16(c.unicode());
    }
    return bytes + u16(0);
}

quint32 toMillis(double millis) {
    return static_cast<quint32>(std::max(0LL, std::llround(millis)));
}

QByteArray section(const char* tag, const QByteArray& header, const QByteArray& body) {
    constexpr int kFrameSize = 12;
    const auto headerSize = static_cast<quint32>(kFrameSize + header.size());
    return QByteArray(tag) + u32(headerSize) +
            u32(headerSize + static_cast<quint32>(body.size())) + header + body;
}

QByteArray file(const QList<QByteArray>& sections) {
    constexpr quint32 kHeaderSize = 28;
    const QByteArray body = sections.join();
    return QByteArrayLiteral("PMAI") + u32(kHeaderSize) +
            u32(kHeaderSize + static_cast<quint32>(body.size())) +
            u32(1) + u32(0x10000) + u32(0x10000) + u32(0) + body;
}

QByteArray pathSection(const QString& audioPath) {
    const QByteArray path = toUtf16(audioPath);
    return section("PPTH", u32(static_cast<quint32>(path.size())), path);
}

/// The seek table for files with a variable bitrate. Zeros mean that there is
/// none, but rekordbox requires the section.
QByteArray seekTableSection() {
    return section("PVBR", u32(0), QByteArray(401 * 4, '\0'));
}

QByteArray beatGridSection(const std::vector<GridBeat>& beats) {
    QByteArray body;
    for (const GridBeat& beat : beats) {
        body += u16(static_cast<quint16>(beat.numberInBar));
        body += u16(static_cast<quint16>(std::clamp<long>(
                std::lround(beat.bpm * 100), 0, 0xffff)));
        body += u32(toMillis(beat.millis));
    }
    return section("PQTZ",
            u32(0) + u32(0x80000) + u32(static_cast<quint32>(beats.size())),
            body);
}

////////////////////////////////////////////////////////////////////////////
// Cues
////////////////////////////////////////////////////////////////////////////

constexpr quint32 kMemoryCueList = 0;
constexpr quint32 kHotCueList = 1;
constexpr quint32 kActiveLoopStatus = 4;

QByteArray cueTypeAndPosition(const Cue& cue) {
    return u8(cue.endMillis ? 2 : 1) + QByteArray("\x00\x03\xe8", 3) +
            u32(toMillis(cue.startMillis)) +
            u32(cue.endMillis ? toMillis(*cue.endMillis) : 0xffffffff);
}

quint32 cueSlot(const Cue& cue) {
    return cue.hotCueIndex ? static_cast<quint32>(*cue.hotCueIndex) + 1 : 0;
}

QByteArray basicCueSection(quint32 type, const std::vector<Cue>& cues) {
    QByteArray body;
    const auto count = static_cast<int>(cues.size());
    for (int i = 0; i < count; ++i) {
        // Memory cues are linked to their neighbors
        quint16 previous = 0xffff;
        quint16 next = 0xffff;
        if (type == kMemoryCueList) {
            if (i > 0) {
                previous = static_cast<quint16>(i - 1);
            }
            if (i + 1 < count) {
                next = static_cast<quint16>(i + 1);
            }
        }
        body += QByteArrayLiteral("PCPT") + u32(28) + u32(56) + u32(cueSlot(cues[i])) +
                u32(cues[i].isActiveLoop ? kActiveLoopStatus : 0) +
                u32(0x10000) + u16(previous) + u16(next) +
                cueTypeAndPosition(cues[i]) + QByteArray(16, '\0');
    }
    const quint32 lastMemoryCue = type == kMemoryCueList && count > 0
            ? static_cast<quint32>(count - 1)
            : 0xffffffff;
    return section("PCOB",
            u32(type) + u16(0) + u16(static_cast<quint16>(count)) + u32(lastMemoryCue),
            body);
}

QByteArray extendedCueSection(quint32 type, const std::vector<Cue>& cues) {
    QByteArray body;
    for (const Cue& cue : cues) {
        const QByteArray label = cue.label.isEmpty()
                ? QByteArray()
                : toUtf16(truncated(cue.label));
        const bool isHotCue = cue.hotCueIndex.has_value();
        const int colorIndex = isHotCue ? hotCueColorToIndex(cue.color) : 0;
        QRgb color = 0;
        if (isHotCue) {
            const int displayIndex = colorIndex != 0
                    ? colorIndex
                    : defaultHotCueColorIndex(*cue.hotCueIndex, cue.endMillis.has_value());
            color = hotCueColorFromIndex(displayIndex).value_or(RgbColor(0));
        }
        body += QByteArrayLiteral("PCP2") + u32(16) +
                u32(88 + static_cast<quint32>(label.size())) + u32(cueSlot(cue)) +
                cueTypeAndPosition(cue) +
                u8(isHotCue ? 0 : colorToId(cue.color)) + u8(1) + QByteArray(6, '\0') +
                u32(0) + // length of the loop in beats
                u32(static_cast<quint32>(label.size())) + label +
                u8(colorIndex) + u8(qRed(color)) + u8(qGreen(color)) + u8(qBlue(color)) +
                QByteArray(40, '\0');
    }
    return section("PCO2",
            u32(type) + u16(static_cast<quint16>(cues.size())) + u16(0),
            body);
}

////////////////////////////////////////////////////////////////////////////
// Waveforms
////////////////////////////////////////////////////////////////////////////

constexpr int kPreviewColumns = 400;
constexpr int kTinyPreviewColumns = 100;
constexpr int kOverviewColumns = 1200;

/// The values rekordbox reaches for the loudest tracks.
constexpr int kMaxPreviewHeight = 25;
constexpr int kMaxTinyPreviewHeight = 15;
constexpr int kMaxDetailHeight = 31;
constexpr int kMaxOverviewBand = 44;

/// Players discard a preview with lower values as incomplete.
constexpr int kMinPreviewHeight = 2;
constexpr int kMinTinyPreviewHeight = 1;

/// Reduces the waveform to a fixed number of columns, each with the peaks of
/// the columns it replaces.
std::vector<WaveformColumn> resample(const std::vector<WaveformColumn>& columns, int count) {
    std::vector<WaveformColumn> result(count);
    const auto size = static_cast<qint64>(columns.size());
    if (size == 0) {
        return result;
    }
    for (int i = 0; i < count; ++i) {
        const qint64 begin = i * size / count;
        const qint64 end = std::max(begin + 1, (i + 1) * size / count);
        for (qint64 j = begin; j < end; ++j) {
            result[i].low = std::max(result[i].low, columns[j].low);
            result[i].mid = std::max(result[i].mid, columns[j].mid);
            result[i].high = std::max(result[i].high, columns[j].high);
            result[i].all = std::max(result[i].all, columns[j].all);
        }
    }
    return result;
}

int previewHeight(const WaveformColumn& column, int maxHeight) {
    // The peak of the unfiltered signal is close to the maximum for most of
    // a loud track, so use the loudest band.
    return std::max({column.low, column.mid, column.high}) * maxHeight / 255;
}

int detailHeight(const WaveformColumn& column) {
    constexpr int kMaxSquared = 255 * 255;
    return (kMaxDetailHeight * column.all * column.all + kMaxSquared / 2) / kMaxSquared;
}

/// The share of the high band is displayed as whiteness in 3 bits, above the
/// 5 bits for the height.
QByteArray monochrome(const WaveformColumn& column, int height) {
    const int sum = column.low + column.mid + column.high;
    const int whiteness = sum == 0 ? 0 : (column.high * 7 + sum / 2) / sum;
    return u8((whiteness << 5) | height);
}

QByteArray previewSection(const std::vector<WaveformColumn>& waveform) {
    QByteArray body;
    for (const auto& column : resample(waveform, kPreviewColumns)) {
        body += monochrome(column,
                std::max(kMinPreviewHeight, previewHeight(column, kMaxPreviewHeight)));
    }
    return section("PWAV", u32(kPreviewColumns) + u32(0x10000), body);
}

QByteArray tinyPreviewSection(const std::vector<WaveformColumn>& waveform) {
    QByteArray body;
    for (const auto& column : resample(waveform, kTinyPreviewColumns)) {
        // Some players reject the preview if it contains whiteness
        body += u8(std::max(kMinTinyPreviewHeight,
                previewHeight(column, kMaxTinyPreviewHeight)));
    }
    return section("PWV2", u32(kTinyPreviewColumns) + u32(0x10000), body);
}

QByteArray waveformHeader(int bytesPerColumn, std::size_t columns) {
    return u32(static_cast<quint32>(bytesPerColumn)) + u32(static_cast<quint32>(columns));
}

QByteArray detailSection(const std::vector<WaveformColumn>& waveform) {
    QByteArray body;
    body.reserve(static_cast<qsizetype>(waveform.size()));
    for (const auto& column : waveform) {
        body += monochrome(column, detailHeight(column));
    }
    return section("PWV3", waveformHeader(1, waveform.size()) + u32(0x960000), body);
}

QByteArray colorOverviewSection(const std::vector<WaveformColumn>& waveform) {
    QByteArray body;
    for (const auto& column : resample(waveform, kOverviewColumns)) {
        // Weights that match the colors of rekordbox
        body += u8(column.all / 2) + u8(255) + u8(127) + u8(column.low / 2) +
                u8(column.mid / 2 * 4 / 5) + u8(column.high / 2 * 13 / 20);
    }
    return section("PWV4", waveformHeader(6, kOverviewColumns) + u32(0), body);
}

QByteArray colorDetailSection(const std::vector<WaveformColumn>& waveform) {
    QByteArray body;
    body.reserve(static_cast<qsizetype>(2 * waveform.size()));
    for (const auto& column : waveform) {
        // The color only expresses the balance of the bands. It is white for
        // silence.
        int red = 7;
        int green = 7;
        int blue = 7;
        const int low = 2 * column.low;
        const int mid = 2 * column.mid;
        const int high = 3 * column.high;
        const int loudest = std::max({low, mid, high});
        if (loudest > 0) {
            const auto share = [loudest](int band, int maximum) {
                return (2 * maximum * band + loudest) / (2 * loudest);
            };
            red = share(low, 7);
            green = share(mid, 5);
            blue = share(high, 7);
        }
        body += u16(static_cast<quint16>((red << 13) | (green << 10) |
                (blue << 7) | (detailHeight(column) << 2)));
    }
    return section("PWV5", waveformHeader(2, waveform.size()) + u32(0x960305), body);
}

QByteArray bandOverviewSection(const std::vector<WaveformColumn>& waveform) {
    QByteArray body;
    for (const auto& column : resample(waveform, kOverviewColumns)) {
        for (const int band : {column.low, column.mid, column.high}) {
            body += u8(band * kMaxOverviewBand / 255);
        }
    }
    return section("PWV6", waveformHeader(3, kOverviewColumns), body);
}

QByteArray bandDetailSection(const std::vector<WaveformColumn>& waveform) {
    QByteArray body;
    body.reserve(static_cast<qsizetype>(3 * waveform.size()));
    for (const auto& column : waveform) {
        body += u8(column.low / 2) + u8(column.mid / 2) + u8(column.high / 2);
    }
    return section("PWV7", waveformHeader(3, waveform.size()) + u32(0x960000), body);
}

} // anonymous namespace

AnlzFiles writeAnlz(const QString& audioPath,
        const std::vector<GridBeat>& beats,
        const std::vector<Cue>& cues,
        const std::vector<WaveformColumn>& waveform) {
    std::vector<Cue> memoryCues;
    std::vector<Cue> hotCues;
    std::vector<Cue> firstHotCues;
    std::vector<Cue> remainingHotCues;
    for (const Cue& cue : cues) {
        if (!cue.hotCueIndex) {
            memoryCues.push_back(cue);
        } else if (*cue.hotCueIndex >= 0 && *cue.hotCueIndex < kMaxHotCues) {
            hotCues.push_back(cue);
            (*cue.hotCueIndex < kMaxBasicHotCues ? firstHotCues : remainingHotCues)
                    .push_back(cue);
        }
    }

    const QByteArray path = pathSection(audioPath);
    return {file({path,
                    seekTableSection(),
                    beatGridSection(beats),
                    previewSection(waveform),
                    tinyPreviewSection(waveform),
                    basicCueSection(kHotCueList, firstHotCues),
                    basicCueSection(kMemoryCueList, memoryCues)}),
            file({path,
                    detailSection(waveform),
                    basicCueSection(kHotCueList, remainingHotCues),
                    basicCueSection(kMemoryCueList, {}),
                    extendedCueSection(kHotCueList, hotCues),
                    extendedCueSection(kMemoryCueList, memoryCues),
                    colorDetailSection(waveform),
                    colorOverviewSection(waveform)}),
            file({path,
                    bandDetailSection(waveform),
                    bandOverviewSection(waveform)})};
}

} // namespace rekordbox
} // namespace mixxx
