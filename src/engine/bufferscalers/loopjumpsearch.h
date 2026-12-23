#pragma once

#include <memory>
#include <optional>
#include <vector>

#include "audio/types.h"
#include "util/types.h"

class FFT;
class ReadAheadManager;

/// Finds the point where the jump from a loop end to the loop start is heard
/// the least.
///
/// The jump may be made up to 50 ms before or behind the loop end, if the
/// target is moved by the same distance. The loop keeps its length and timing.
/// For every candidate, the spectrum around the point that is left is compared
/// with the one around the point that is reached. The complex difference is
/// used, so both the tones and their phases have to match.
///
/// All candidates together take too long for one audio callback. They are
/// compared one after another by calling searchStep(). There is no other
/// thread and no lock involved. searchStep() does not allocate.
class LoopJumpSearch final {
  public:
    /// Length of the audio that is compared, in frames of the track
    static constexpr SINT kGrainFrames = 4096;

    LoopJumpSearch();
    ~LoopJumpSearch();

    /// Starts a new search, unless this is still the same loop. The distance
    /// to the loop end is limited to maxOffsetFrames, a quarter of the loop, and
    /// to where all of the compared audio is inside of the track.
    void setLoop(SINT startFrame,
            SINT endFrame,
            SINT trackEndFrame,
            SINT maxOffsetFrames);

    /// Forgets the loop and the result
    void clear();

    /// Compares the next candidate. Tries the same one again with the next call
    /// if the audio is not cached. pBuffer needs space for bufferFrames.
    void searchStep(ReadAheadManager* pReadAheadManager,
            CSAMPLE* pBuffer,
            SINT bufferFrames,
            mixxx::audio::ChannelCount channelCount);

    /// Number of frames before the loop end where the jump should be made.
    /// Negative for a jump behind it. Empty until the search is complete.
    std::optional<SINT> offsetFrames() const;

    /// Whether this is a jump between the ends of the loop, in either direction
    bool isLoopJump(SINT fromFrame, SINT toFrame, bool reverse) const;

  private:
    // Writes the windowed sum of all channels around centerFrame
    bool readWindowed(ReadAheadManager* pReadAheadManager,
            SINT centerFrame,
            CSAMPLE* pBuffer,
            SINT bufferFrames,
            mixxx::audio::ChannelCount channelCount,
            std::vector<double>* pOutput) const;

    const std::unique_ptr<FFT> m_pFft;
    std::vector<double> m_window;
    std::vector<double> m_binWeights;
    std::vector<double> m_loopEndAudio;
    std::vector<double> m_loopStartAudio;
    std::vector<double> m_real;
    std::vector<double> m_imag;

    bool m_hasLoop;
    SINT m_loopStartFrame;
    SINT m_loopEndFrame;
    SINT m_lastCandidate;
    SINT m_nextCandidate;
    SINT m_bestCandidate;
    double m_bestDifference;
};
