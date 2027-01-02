#pragma once

#include <QString>
#include <vector>

#include "library/rekordbox/rekordboxanlzwriter.h"
#include "library/rekordbox/rekordboxlibrary.h"
#include "track/track_decl.h"

class Waveform;

/// Converts tracks from the Mixxx library for exporting them to rekordbox.
namespace mixxx {
namespace rekordbox {

/// How much later a sound appears in rekordbox than in Mixxx, because the
/// decoders treat the start of some files differently.
double timingOffsetMillis(const QString& location);

/// Fills in everything that is stored in the databases, including the cues.
/// The location remains the one on this computer.
///
/// The hot cues that don't fit onto the 16 pads of rekordbox become memory
/// cues if there is room for them. So does the main cue if the track has no
/// memory cues and it was moved from its default position.
Track convertTrack(const ::Track& track, double timingOffsetMillis);

/// Mixxx doesn't know which beat is the first one of a bar. The beat next to
/// the main cue is assumed to be one.
std::vector<GridBeat> convertBeats(const ::Track& track, double timingOffsetMillis);

/// Describes the beats with as few sections of constant tempo as possible.
std::vector<TempoMarker> toTempoMarkers(const std::vector<GridBeat>& beats);

std::vector<WaveformColumn> convertWaveform(const Waveform& waveform,
        double sampleRate,
        double durationSeconds,
        double timingOffsetMillis);

} // namespace rekordbox
} // namespace mixxx
