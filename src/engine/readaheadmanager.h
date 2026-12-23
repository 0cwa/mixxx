#pragma once

#include <gsl/pointers>
#include <limits>
#include <list>

#include "audio/frame.h"
#include "engine/cachingreader/cachingreader.h"
#include "util/math.h"
#include "util/types.h"

class LoopingControl;
class CueControl;
class RateControl;

/// ReadAheadManager is a tool for keeping track of the engine's current position
/// in a file. In the case that the engine needs to read ahead of the current
/// play position (for example, to feed more samples into a library like
/// SoundTouch) then this will keep track of how many samples the engine has
/// consumed. The getNextSamples() method encapsulates the logic of determining
/// whether to take a loop or jump into a single method. Whenever the Engine
/// seeks or the current play position is invalidated somehow, the Engine must
/// call notifySeek to inform the ReadAheadManager to reset itself to the seek
/// point.
class ReadAheadManager {
  public:
    /// Length of the crossfade into a loop start or jump target, in track
    /// frames (5.8 ms at 44.1 kHz). Material that is out of phase cancels out
    /// halfway through the crossfade, so a long one is heard as a dropout and a
    /// very short one as a click.
    static constexpr SINT kCrossFadeFrames = 256;

    ReadAheadManager(); // Only for testing: ReadAheadManagerMock
    ReadAheadManager(CachingReader* reader,
            LoopingControl* pLoopingControl,
            CueControl* pCueControl);
    virtual ~ReadAheadManager();

    /// Call this method to fill buffer with requested_samples out of the
    /// lookahead buffer. Provide rate as dRate so that the manager knows the
    /// direction the audio is progressing in. Returns the total number of
    /// samples read into buffer. Note that it is very common that the total
    /// samples read is less than the requested number of samples.
    virtual SINT getNextSamples(double dRate,
            CSAMPLE* buffer,
            SINT requested_samples,
            mixxx::audio::ChannelCount channelCount);

    /// What a scaler that joins both sides of a jump on its own has to know
    /// about the samples it reads
    struct UnfadedRead {
        /// Track frame of the first sample. If it does not follow the last
        /// frame of the previous read, there was a jump in between.
        SINT startFrame = 0;
        /// Whether that jump has been crossfaded nevertheless
        bool crossFaded = false;
        /// The loop that playback will stay in after this read, if any. Rounded
        /// to frames, for playback in both directions.
        bool inLoop = false;
        SINT loopStartFrame = 0;
        SINT loopEndFrame = 0;
        /// The largest value if the length of the track is unknown
        SINT trackEndFrame = std::numeric_limits<SINT>::max();
    };

    /// Like getNextSamples(), but without the crossfade into a loop start or
    /// jump target. Only loops shorter than grainFrames are crossfaded, and
    /// jumps with less than half of it between them and the start or end of the
    /// track. Use readTrackFrames() for the samples that would have followed
    /// without the jump, and for those before the target. The reader is asked to keep
    /// contextFrames of these in the cache.
    virtual SINT getNextSamplesUnfaded(double dRate,
            CSAMPLE* pOutput,
            SINT requested_samples,
            mixxx::audio::ChannelCount channelCount,
            SINT grainFrames,
            SINT contextFrames,
            UnfadedRead* pRead);

    /// Reads from anywhere in the track without changing the read-ahead
    /// position. With reverse the frames before startFrame are returned
    /// backwards. Fills pOutput with silence if the result is UNAVAILABLE.
    virtual CachingReader::ReadResult readTrackFrames(SINT startFrame,
            SINT numFrames,
            bool reverse,
            CSAMPLE* pOutput,
            mixxx::audio::ChannelCount channelCount);

    /// Used to add a new EngineControls that ReadAheadManager will use to decide
    /// which samples to return.
    void addLoopingControl();
    void addRateControl(RateControl* pRateControl);

    /// Get the current read-ahead position in samples.
    /// unused in Mixxx, but needed for testing
    virtual inline double getPlaypos() const {
        return m_currentPosition;
    }

    virtual void notifySeek(double seekPosition);

    /// hintReader allows the ReadAheadManager to provide hints to the reader to
    /// indicate that the given portion of a song is about to be read.
    virtual void hintReader(double dRate,
            gsl::not_null<HintVector*> pHintList,
            mixxx::audio::ChannelCount channelCount);

    /// Return the position in sample
    virtual double getFilePlaypositionFromLog(
            double currentFilePlayposition,
            double numConsumedSamples);
    /// Return the position in frame
    mixxx::audio::FramePos getFilePlaypositionFromLog(
            mixxx::audio::FramePos currentPosition,
            mixxx::audio::FrameDiff_t numConsumedFrames,
            mixxx::audio::ChannelCount channelCount);

  private:
    /// An entry in the read log indicates the virtual playposition the read
    /// began at and the virtual playposition it ended at.
    struct ReadLogEntry {
        double virtualPlaypositionStart;
        double virtualPlaypositionEndNonInclusive;

        ReadLogEntry(double virtualPlaypositionStart,
                     double virtualPlaypositionEndNonInclusive) {
            this->virtualPlaypositionStart = virtualPlaypositionStart;
            this->virtualPlaypositionEndNonInclusive =
                    virtualPlaypositionEndNonInclusive;
        }

        bool direction() const {
            // NOTE(rryan): We try to avoid 0-length ReadLogEntry's when
            // possible but they have happened in the past. We treat 0-length
            // ReadLogEntry's as forward reads because this prevents them from
            // being interpreted as a seek in the common case.
            return virtualPlaypositionStart <= virtualPlaypositionEndNonInclusive;
        }

        double length() const {
            return fabs(virtualPlaypositionEndNonInclusive -
                       virtualPlaypositionStart);
        }

        /// Moves the start position forward or backward (depending on
        /// direction()) by numSamples.
        /// Caller should check if length() is 0 after consumption in
        /// order to expire the ReadLogEntry.
        double advancePlayposition(double* pNumConsumedSamples) {
            double available = math_min(*pNumConsumedSamples, length());
            virtualPlaypositionStart += (direction() ? 1 : -1) * available;
            *pNumConsumedSamples -= available;
            return virtualPlaypositionStart;
        }

        bool merge(const ReadLogEntry& other) {
            // Allow 0-length ReadLogEntry's to merge regardless of their
            // direction if they have the right start point.
            if ((other.length() == 0 || direction() == other.direction()) &&
                virtualPlaypositionEndNonInclusive == other.virtualPlaypositionStart) {
                virtualPlaypositionEndNonInclusive =
                        other.virtualPlaypositionEndNonInclusive;
                return true;
            }
            return false;
        }
    };

    /// virtualPlaypositionEnd is the first sample in the direction that was
    /// read that was NOT read as part of this log entry.
    void addReadLogEntry(double virtualPlaypositionStart,
                         double virtualPlaypositionEndNonInclusive);

    SINT readNextSamples(double dRate,
            CSAMPLE* pOutput,
            SINT requested_samples,
            mixxx::audio::ChannelCount channelCount,
            SINT unfadedGrainFrames);

    bool canJumpUnfaded(bool reverse, SINT grainFrames) const;

    /// Samples that are mixed into the output for a crossfade
    struct CrossFade {
        SINT sample = 0; // the next sample to read
        CSAMPLE_GAIN gain = CSAMPLE_GAIN_ZERO;
        bool cacheMiss = false;
    };

    /// Crossfades pOutput with the samples of pFade, from its current gain to
    /// newGain, and advances pFade.
    void crossFade(CrossFade* pFade,
            CSAMPLE* pOutput,
            SINT numSamples,
            CSAMPLE_GAIN newGain,
            bool reverse,
            mixxx::audio::ChannelCount channelCount);

    LoopingControl* m_pLoopingControl;
    CueControl* m_pCueControl;
    RateControl* m_pRateControl;
    std::list<ReadLogEntry> m_readAheadLog;
    double m_currentPosition; // In absolute samples
    CachingReader* m_pReader;
    CSAMPLE* m_pCrossFadeBuffer;
    CrossFade m_fadeIn;    // samples before the next target
    CrossFade m_fadeOut;   // samples before a target that has been given up
    SINT m_fadeOutSamples; // remaining length of m_fadeOut
    mixxx::audio::FramePos m_nextTriggerPosition;
    mixxx::audio::FramePos m_nextTargetPosition;
    SINT m_unfadedContextFrames; // 0 if all jumps are crossfaded
    bool m_jumpCrossFaded;       // whether the last jump was crossfaded
    int m_cacheMissCount;
    bool m_cacheMissExpected;
};
