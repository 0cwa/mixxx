#include "library/rekordbox/rekordboxconverter.h"

#include <mp3guessenc.h>

#include <QtDebug>
#include <algorithm>
#include <array>
#include <cmath>

#include "library/rekordbox/rekordboxexport.h"
#include "library/rekordbox/rekordboximporter.h"
#include "track/beats.h"
#include "track/cue.h"
#include "track/track.h"
#include "util/color/predefinedcolorpalettes.h"
#include "waveform/waveform.h"

namespace mixxx {
namespace rekordbox {

namespace {

constexpr int kMaxHotCues = 16; // A to P
constexpr std::size_t kMaxMemoryCues = 10;
constexpr int kBeatsPerBar = 4;

/// The "classic" spelling of rekordbox
QString keyName(mixxx::track::io::key::ChromaticKey key) {
    static const std::array<QString, 25> kNames = {
            QString(),
            QStringLiteral("C"),
            QStringLiteral("Db"),
            QStringLiteral("D"),
            QStringLiteral("Eb"),
            QStringLiteral("E"),
            QStringLiteral("F"),
            QStringLiteral("F#"),
            QStringLiteral("G"),
            QStringLiteral("Ab"),
            QStringLiteral("A"),
            QStringLiteral("Bb"),
            QStringLiteral("B"),
            QStringLiteral("Cm"),
            QStringLiteral("Dbm"),
            QStringLiteral("Dm"),
            QStringLiteral("Ebm"),
            QStringLiteral("Em"),
            QStringLiteral("Fm"),
            QStringLiteral("F#m"),
            QStringLiteral("Gm"),
            QStringLiteral("Abm"),
            QStringLiteral("Am"),
            QStringLiteral("Bbm"),
            QStringLiteral("Bm"),
    };
    const auto index = static_cast<std::size_t>(key);
    return index < kNames.size() ? kNames[index] : QString();
}

std::vector<Cue> convertCues(const ::Track& track, double timingOffsetMillis) {
    std::vector<Cue> hotCues;
    std::vector<Cue> memoryCues;
    std::vector<Cue> surplusHotCues;
    std::optional<Cue> mainCue;
    const double sampleRate = track.getSampleRate();
    const auto toMillis = [&](audio::FramePos position) {
        return std::max(0.0, position.value() * 1000 / sampleRate + timingOffsetMillis);
    };
    const QList<CuePointer> cuePoints = track.getCuePoints();
    for (const CuePointer& pCue : cuePoints) {
        const auto position = pCue->getStartAndEndPosition();
        if (!position.startPosition.isValid()) {
            continue;
        }
        Cue cue;
        cue.startMillis = toMillis(position.startPosition);
        cue.label = pCue->getLabel();
        cue.color = pCue->getColor();
        cue.isActiveLoop = pCue->isActiveLoop() && position.endPosition.isValid() &&
                pCue->getType() != CueType::HotCue;
        const int index = pCue->getHotCue();
        switch (pCue->getType()) {
        case CueType::MainCue:
            cue.color = std::nullopt;
            mainCue = std::move(cue);
            break;
        case CueType::Memory:
            if (position.endPosition.isValid()) {
                cue.endMillis = toMillis(position.endPosition);
            }
            if (cue.color == PredefinedColorPalettes::kDefaultMemoryCueColor) {
                cue.color = std::nullopt;
            }
            memoryCues.push_back(std::move(cue));
            break;
        case CueType::Loop:
            if (!position.endPosition.isValid()) {
                continue;
            }
            cue.endMillis = toMillis(position.endPosition);
            [[fallthrough]];
        case CueType::HotCue:
            if (index == ::Cue::kNoHotCue) {
                // The temporary loop
                continue;
            }
            if (index < kMaxHotCues) {
                cue.hotCueIndex = index;
                hotCues.push_back(std::move(cue));
            } else {
                surplusHotCues.push_back(std::move(cue));
            }
            break;
        default:
            break;
        }
    }
    if (memoryCues.empty() && mainCue && !isMainCueAtDefault(track)) {
        memoryCues.push_back(*mainCue);
    }

    // Players step through the memory cues in this order
    const auto byPosition = [](const Cue& lhs, const Cue& rhs) {
        return lhs.startMillis < rhs.startMillis;
    };
    std::stable_sort(memoryCues.begin(), memoryCues.end(), byPosition);
    std::stable_sort(surplusHotCues.begin(), surplusHotCues.end(), byPosition);
    memoryCues.insert(memoryCues.end(), surplusHotCues.begin(), surplusHotCues.end());
    if (memoryCues.size() > kMaxMemoryCues) {
        qWarning() << "Not exporting" << memoryCues.size() - kMaxMemoryCues
                   << "cues of" << track.getLocation()
                   << "because rekordbox supports only" << kMaxMemoryCues
                   << "memory cues per track";
        memoryCues.resize(kMaxMemoryCues);
    }

    std::vector<Cue> cues = std::move(hotCues);
    cues.insert(cues.end(), memoryCues.begin(), memoryCues.end());
    std::stable_sort(cues.begin(), cues.end(), byPosition);
    return cues;
}

} // anonymous namespace

double timingOffsetMillis(const QString& location) {
    // The following code accounts for timing offsets required to
    // correctly align timing information (cue points, loops, beatgrids)
    // exported from Rekordbox. This is caused by different MP3
    // decoders treating MP3s encoded in a variety of different cases
    // differently. The mp3guessenc library is used to determine which
    // case the MP3 is classified in. See the following PR for more
    // detailed information:
    // https://github.com/mixxxdj/mixxx/pull/2119

    double timingOffset = 0;

    if (location.endsWith(".mp3", Qt::CaseInsensitive)) {
        int timingShiftCase = mp3guessenc_timing_shift_case(location.toStdString().c_str());

        qDebug() << "Timing shift case:" << timingShiftCase << "for MP3 file:" << location;

        switch (timingShiftCase) {
#ifdef __COREAUDIO__
        case EXIT_CODE_CASE_A:
            timingOffset = 12;
            break;
        case EXIT_CODE_CASE_B:
            timingOffset = 13;
            break;
        case EXIT_CODE_CASE_C:
            timingOffset = 26;
            break;
        case EXIT_CODE_CASE_D:
            timingOffset = 50;
            break;
#elif defined(__MAD__)
        case EXIT_CODE_CASE_A:
        case EXIT_CODE_CASE_D:
            timingOffset = 26;
            break;
#elif defined(__FFMPEG__)
        case EXIT_CODE_CASE_D:
            timingOffset = 26;
            break;
#endif
        }
    }

#ifdef __COREAUDIO__
    if (location.toLower().endsWith(".m4a")) {
        timingOffset = 48;
    }
#endif

    return timingOffset;
}

Track convertTrack(const ::Track& track, double timingOffsetMillis) {
    const auto fileInfo = track.getFileInfo();
    Track result;
    result.id = track.getId().toVariant().toLongLong();
    result.title = track.getTitle();
    if (result.title.isEmpty()) {
        result.title = fileInfo.completeBaseName();
    }
    result.artist = track.getArtist();
    result.album = track.getAlbum();
    result.genre = track.getGenre();
    result.comment = track.getComment();
    result.key = keyName(track.getKey());
    // The year may be a complete date
    result.year = track.getYear().left(4).toInt();
    // The number may be followed by the total: "3/12"
    result.trackNumber = track.getTrackNumber().section(QChar('/'), 0, 0).toInt();
    result.durationSeconds = static_cast<int>(track.getDuration());
    result.bitrate = track.getBitrate();
    result.sampleRate = static_cast<int>(track.getSampleRate().value());
    result.fileSize = fileInfo.sizeInBytes();
    result.rating = std::clamp(track.getRating(), 0, 5);
    result.playCount = track.getTimesPlayed();
    result.dateAdded = track.getDateAdded().date();
    result.bpm = track.getBpm();
    result.color = track.getColor();
    result.location = fileInfo.location();
    if (track.getSampleRate().isValid()) {
        Analysis analysis;
        analysis.cues = convertCues(track, timingOffsetMillis);
        result.analysis = std::move(analysis);
    }
    return result;
}

std::vector<GridBeat> convertBeats(const ::Track& track, double timingOffsetMillis) {
    std::vector<GridBeat> result;
    const auto pBeats = track.getBeats();
    const double sampleRate = track.getSampleRate();
    if (!pBeats || sampleRate <= 0) {
        return result;
    }
    const auto end = audio::FramePos(track.getDuration() * sampleRate);
    auto mainCue = track.getMainCuePosition();
    if (!mainCue.isValid() || mainCue < audio::kStartFramePos) {
        mainCue = audio::kStartFramePos;
    }

    int downbeatIndex = 0;
    double downbeatDistance = end.value();
    for (auto it = pBeats->iteratorFrom(audio::kStartFramePos); *it < end; ++it) {
        const double beatLength = it.beatLengthFrames();
        if (beatLength <= 0) {
            break;
        }
        const double distance = std::abs(*it - mainCue);
        if (distance < downbeatDistance) {
            downbeatIndex = static_cast<int>(result.size());
            downbeatDistance = distance;
        }
        result.push_back({std::max(0.0, it->value() * 1000 / sampleRate + timingOffsetMillis),
                1,
                60 * sampleRate / beatLength});
    }
    const int firstBeatOffset = kBeatsPerBar - downbeatIndex % kBeatsPerBar;
    for (std::size_t i = 0; i < result.size(); ++i) {
        result[i].numberInBar =
                static_cast<int>((i + firstBeatOffset) % kBeatsPerBar) + 1;
    }
    return result;
}

std::vector<TempoMarker> toTempoMarkers(const std::vector<GridBeat>& beats) {
    // Not audible, but large enough to tolerate the rounding of the tempo
    constexpr double kMaxDeviationMillis = 5;
    std::vector<TempoMarker> markers;
    int beatsSinceMarker = 0;
    for (const GridBeat& beat : beats) {
        if (!markers.empty()) {
            const TempoMarker& marker = markers.back();
            const double expected = marker.startMillis +
                    ++beatsSinceMarker * 60000 / marker.bpm;
            if (std::abs(expected - beat.millis) <= kMaxDeviationMillis) {
                continue;
            }
        }
        // The files store two decimals
        const double bpm = std::round(beat.bpm * 100) / 100;
        if (bpm <= 0) {
            break;
        }
        markers.push_back({beat.millis, bpm, beat.numberInBar});
        beatsSinceMarker = 0;
    }
    return markers;
}

std::vector<WaveformColumn> convertWaveform(const Waveform& waveform,
        double sampleRate,
        double durationSeconds,
        double timingOffsetMillis) {
    // Left and right alternate
    constexpr int kChannels = 2;
    const int frameCount = waveform.getDataSize() / kChannels;
    if (frameCount == 0 || sampleRate <= 0 || waveform.getAudioVisualRatio() <= 0) {
        return {};
    }
    const double framesPerSecond = sampleRate / waveform.getAudioVisualRatio();
    const auto toFrame = [&](std::size_t column) {
        const double seconds = static_cast<double>(column) / kWaveformColumnsPerSecond -
                timingOffsetMillis / 1000;
        return static_cast<int>(std::clamp(
                seconds * framesPerSecond, 0.0, static_cast<double>(frameCount)));
    };

    std::vector<WaveformColumn> columns(static_cast<std::size_t>(
            std::ceil(durationSeconds * kWaveformColumnsPerSecond)));
    for (std::size_t i = 0; i < columns.size(); ++i) {
        // At least one frame, even if there are fewer of them than columns
        const int begin = toFrame(i);
        const int end = std::min(std::max(toFrame(i + 1), begin + 1), frameCount);
        for (int j = begin * kChannels; j < end * kChannels; ++j) {
            columns[i].low = std::max<quint8>(columns[i].low, waveform.getLow(j));
            columns[i].mid = std::max<quint8>(columns[i].mid, waveform.getMid(j));
            columns[i].high = std::max<quint8>(columns[i].high, waveform.getHigh(j));
            columns[i].all = std::max<quint8>(columns[i].all, waveform.getAll(j));
        }
    }
    return columns;
}

} // namespace rekordbox
} // namespace mixxx
