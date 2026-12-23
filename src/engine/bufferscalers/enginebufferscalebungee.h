#pragma once

#include <bungee/Bungee.h>

#include <array>
#include <memory>
#include <vector>

#include "engine/bufferscalers/enginebufferscale.h"
#include "engine/bufferscalers/loopjumpsearch.h"
#include "engine/readaheadmanager.h"
#include "util/samplebuffer.h"

class EngineBufferScaleBungeeBufferWindowTest;

// Uses Bungee's low-level grain API to perform time-stretching and pitch-shifting.
//
// ## Rate / position semantics
//
//   m_dBaseRate     - sample-rate ratio (input SR / output SR).
//   m_dTempoRatio   - absolute (unsigned) tempo ratio; 1.0 = original speed.
//                     Values < MIN_SEEK_SPEED are clamped to 0.0 (stopped).
//   m_bBackwards    - true when the caller requested a negative tempo ratio.
//                     ReadAheadManager delivers reversed frames when given a
//                     negative rate, so Bungee always stretches forward along
//                     the delivered input stream with positive m_request.speed.
//   m_effectiveRate - latched unsigned source-frame advance per output frame
//                     for the current grain.
//   m_outputSourceRate - exact source-frame advance per output frame derived
//                     from the synthesised Bungee OutputChunk request bounds.
//
// ## Input window / InputChunk contract
//
//   Bungee's specifyGrain() returns an InputChunk {.begin, .end} representing
//   the range of input frames it needs for the current grain. Consecutive
//   grains overlap, so this class maintains a sliding planar input window:
//
//     [m_bufferedInputBeginFrame .. m_bufferedInputEndFrame)
//
//   Before each analyseGrain() call:
//     1. discardBufferedInputBefore() removes frames no longer needed.
//     2. appendInputFrames() extends the window forward until it covers
//        inputChunk.end (or ReadAheadManager runs dry).
//     3. muteHead / muteTail are computed from the difference between the
//        requested range and what the window actually covers. When muteHead > 0,
//        active frames are copied into m_analysisBuffer at offset muteHead so
//        analyseGrain() always receives a valid buffer aligned to
//        inputChunk.begin without out-of-bounds pointer arithmetic.
//
// ## Loops and jumps
//
//   With tools/scaler_quality/bungee-splice-grain.patch, Bungee has a function
//   spliceGrain() that joins the audio before and after a jump. Without it,
//   ReadAheadManager crossfades both sides, as for all other scalers.
//
//   Request positions keep increasing across a jump. m_segments holds the
//   parts of the input between two jumps. A grain gets the audio of the segment
//   its centre is in, and nothing else: assembleGrain() replaces the buffered
//   frames of other segments with those that are next to the segment in the
//   track. The first grain of a segment is passed to Bungee twice, continued
//   from the previous segment and from the new one.
//
//   Loops shorter than a grain are still crossfaded by ReadAheadManager. Bungee
//   needs a few grains to get back to the original sound after a jump.
//   So are jumps at the start or end of the track, where one side is missing.
//
//   In a loop, LoopJumpSearch looks for the point near its end where the jump
//   is heard the least. The jump is made there, in both directions of playback,
//   once the search is complete. ReadAheadManager still wraps at the loop end,
//   so the play position and everything that depends on it does not change.
//   Only the audio is up to 50 ms ahead of or behind the jump of the position.
//
// ## Thread safety & stretcher lifetime
//
//   Not thread-safe; intended for single-threaded engine use only. A valid
//   output signal owns a configured stretcher. Real-time grain recovery paths
//   never destroy or reallocate the stretcher; only onSignalChanged() does.
class EngineBufferScaleBungee final : public EngineBufferScale {
    Q_OBJECT
  public:
    explicit EngineBufferScaleBungee(ReadAheadManager* pReadAheadManager);

    EngineBufferScaleBungee(const EngineBufferScaleBungee&) = delete;
    EngineBufferScaleBungee& operator=(const EngineBufferScaleBungee&) = delete;
    EngineBufferScaleBungee(EngineBufferScaleBungee&&) = delete;
    EngineBufferScaleBungee& operator=(EngineBufferScaleBungee&&) = delete;

    ~EngineBufferScaleBungee() override = default;

    void setScaleParameters(double base_rate,
            double* pTempoRatio,
            double* pPitchRatio) override;

    double scaleBuffer(CSAMPLE* pOutputBuffer,
            SINT iOutputBufferSize) override;

    void clear() override;

    // True if Bungee joins both sides of a loop or jump, false if
    // ReadAheadManager crossfades them.
    static bool joinsJumps();

  private:
    void onSignalChanged() override;

    // Process a single grain and return the number of output frames produced.
    SINT processGrain(CSAMPLE* pOutputBuffer, SINT maxFrames);

    bool synthesiseMutedGrain(
            const Bungee::InputChunk& inputChunk,
            Bungee::OutputChunk* pOutputChunk);

    // Deinterleave input data into the buffered planar input window for Bungee.
    void deinterleaveInput(const CSAMPLE* pBuffer, SINT destOffsetFrames, SINT frames);

    // Discard buffered input that is no longer needed by future overlapping grains.
    void discardBufferedInputBefore(SINT framePosition, double signedEffectiveRate);

    // Read up to numFrames frames from ReadAheadManager into
    // m_interleavedReadBuffer. framePosition is the position of the first one
    // in the input of Bungee, to keep track of jumps in m_segments.
    SINT readInput(double signedEffectiveRate, SINT numFrames, SINT framePosition);

    void updateSegments(const ReadAheadManager::UnfadedRead& read, SINT framePosition);

    // A part of the input without a jump, except for crossfaded ones. Maps
    // frames in the input of Bungee to frames in the track, at the first frame
    // and at the first one after the last crossfaded jump. Grains belong to the
    // segment if their centre is at firstCentre or behind it.
    struct Segment {
        SINT firstCentre;
        SINT beginFrame;
        SINT beginTrackFrame;
        SINT lastFrame;
        SINT lastTrackFrame;
    };

    // Index of the segment that a grain with this centre position belongs to
    int segmentAt(double position) const;

    // Forget all segments before the one with this index
    void discardSegmentsBefore(int index);

    // Whether the buffered window has frames of another segment in the range of
    // the current grain.
    bool needsAssembly(int segmentIndex) const;

    // Write the audio of the current grain to pDest, as if the segment was
    // never left. Audio that is missing in the cache is replaced with silence.
    void assembleGrain(int segmentIndex, CSAMPLE* pDest);

    // Consume skipped source frames from ReadAheadManager without storing them.
    SINT consumeReadAheadGap(double signedEffectiveRate, SINT framesToConsume);

    // By how many frames the audio jumps earlier (or later if negative) than the
    // position, for a jump that is read at framePosition.
    SINT jumpLead(SINT fromTrackFrame, SINT toTrackFrame, SINT framePosition) const;

    // Read more input from ReadAheadManager into the buffered planar window.
    SINT appendInputFrames(double signedEffectiveRate, SINT framesToRead);

    // Ensure the sliding input window covers m_currentInputChunk as far as available.
    SINT ensureInputForCurrentChunk(double signedEffectiveRate);

    // Copy nFrames from m_outputChunk into pDest starting at offsetInChunk.
    void copyOutputFrames(CSAMPLE* pDest, SINT offsetInChunk, SINT nFrames) const;
    bool hasValidOutputChunk() const;
    double copyFlushOutputFrames(CSAMPLE*& pOutput, SINT& remainingFrames);

    // The read-ahead manager that we use to fetch samples.
    ReadAheadManager* m_pReadAheadManager;

    // Bungee stretcher instance (using Basic edition).
    std::unique_ptr<Bungee::Stretcher<Bungee::Basic>> m_pStretcher;

    // Current Bungee request for grain processing.
    Bungee::Request m_request{};

    // Output chunk for synthesiseGrain.
    Bungee::OutputChunk m_outputChunk{};

    // Deinterleaved channel pointers into the contiguous buffered input window.
    std::vector<float*> m_channelBufferPtrs;

    // Single contiguous buffer for all channels (Bungee's planar format).
    mixxx::SampleBuffer m_contiguousChannelBuffer;

    // Preallocated planar staging buffer used when muteHead > 0 or when the
    // grain is close to a jump.
    mixxx::SampleBuffer m_analysisBuffer;

    // The same for the audio that would have followed without a jump.
    mixxx::SampleBuffer m_continuedBuffer;

    // Interleaved read buffer from ReadAheadManager.
    mixxx::SampleBuffer m_interleavedReadBuffer;

    // Playback direction.
    bool m_bBackwards;

    // Current output channel stride in frames.
    SINT m_channelStride;

    // Current grain's input chunk.
    Bungee::InputChunk m_currentInputChunk{};

    // Absolute frame range currently buffered in m_contiguousChannelBuffer.
    SINT m_bufferedInputBeginFrame;
    SINT m_bufferedInputEndFrame;

    // Whether we need to reset and preroll on the next processed grain.
    bool m_bResetNeeded;
    bool m_prerolling;

    // True between specifyGrain() and synthesiseGrain() when a transient
    // zero-length read defers analysis to a subsequent callback.
    bool m_grainPending;
    bool m_readUnavailable;

    // Per-callback read budgets to keep the audio callback bounded.
    int m_readAttempts;
    int m_zeroReadAttempts;

    // Output frames remaining from the current synthesised grain.
    SINT m_remainingOutputFrames;
    SINT m_outputChunkConsumed;
    double m_lastReadFramesProcessed;
    double m_outputSourceRate;

    // The last segment is the one that is being read. m_previousSegment is the
    // one of the previous grain, or -1.
    std::array<Segment, 16> m_segments;
    int m_segmentCount;
    int m_previousSegment;
    double m_previousCentre;

    // Null if ReadAheadManager crossfades loops
    std::unique_ptr<LoopJumpSearch> m_pJumpSearch;

    // Capacity of the buffered planar input window in frames.
    SINT m_inputBufferFrames;

    // Maximum number of frames to request from ReadAheadManager in one call.
    static constexpr SINT kMaxGrainFrames = 4096;
    static constexpr int kReadAttemptBudget = 4096;
    static constexpr int kZeroReadAttemptBudget = 64;
    static constexpr double kMinPitchRatio = 0.25;
    static constexpr double kMaxPitchRatio = 4.0;

    friend class ::EngineBufferScaleBungeeBufferWindowTest;
};
