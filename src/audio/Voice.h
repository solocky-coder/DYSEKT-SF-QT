#pragma once
#include <cstdint>
#include <limits>
#include "AdsrEnvelope.h"
#include <chowdsp_filters/chowdsp_filters.h>
#include <memory>
#include <vector>

// Forward declare to avoid including heavy header in every TU
namespace signalsmith { namespace stretch {
    template<typename Sample, class RandomEngine> struct SignalsmithStretch;
}}




struct Voice
{
    bool         active       = false;
    int          sliceIdx     = -1;
    double       position     = 0.0;
    double       speed        = 1.0;
    int          direction    = 1;       // 1=forward, -1=reverse
    int          midiNote     = -1;
    float        velocity     = 0.0f;
    AdsrEnvelope envelope;
    int          startSample  = 0;
    int          endSample    = 0;
    bool         pingPong     = false;
    int          muteGroup    = 1;  // default matches slice creation default; always overwritten in startVoice()
    bool         looping      = false;
    int          loopXfade    = 0;      // frames of equal-power crossfade at the loop wrap
    float        volume       = 1.0f;
    bool         releaseTail  = false;
    bool         oneShot      = false;
    bool         releasePending = false;   // note-off arrived while a one-shot head was playing (suppresses the loop-tail chain)
    int          bufferEnd    = 0;       // actual end of sample buffer (for release tail)
    int          outputBus    = 0;       // output bus index (0-15)

    // Pan — constant-power, calculated at note-on
    float        panL         = 1.0f;
    float        panR         = 1.0f;

    // Filter — 2-pole resonant low-pass (TPT state-variable). filterCoeff == 1.0 means bypass.
    float        filterCoeff  = 1.0f;
    float        filterRes    = 0.0f;
    float        filterStateL = 0.0f;   // kept for layout compatibility (unused by the SVF)
    float        filterStateR = 0.0f;
    float        filterA1 = 0.0f, filterA2 = 0.0f, filterA3 = 0.0f;   // TPT coefficients
    float        filterIc1L = 0.0f, filterIc2L = 0.0f, filterIc1R = 0.0f, filterIc2R = 0.0f;

    // ── Per-slice 3-band EQ (chowdsp SVF filters) ────────────────────────────
    // Prepared and reset at note-on. processSample(ch, x) is called per sample.
    chowdsp::SVFLowShelf<float>  eqLowShelf;
    chowdsp::SVFBell<float>      eqMid;
    chowdsp::SVFHighShelf<float> eqHighShelf;
    bool         eqActive  = false;  // true when at least one band is non-zero

    // ── Live Multisampler zone parameters (see LiveZoneParams.h) ─────────────
    // Values captured at note-on (the slice's own settings) that the live zone values are applied on top of.
    float        baseVolume = 1.0f;
    float        basePan    = 0.0f;
    double       baseSpeed  = 1.0;
    uint32_t     liveSerial = 0xFFFFFFFFu;     // last LiveZoneNote::serial applied to this voice
    bool         liveDirty  = false;           // targets differ from current values — slew them in
    float        liveTgtVol = 1.0f, liveTgtPanL = 1.0f, liveTgtPanR = 1.0f;
    double       liveTgtSpeed = 1.0;
    float        liveCutoff = -1.0f, liveRes = -1.0f;
    float        livePitchRef = std::numeric_limits<float>::quiet_NaN();   // slice pitch (st) last seen by the live refresh
    chowdsp::SVFBell<float> zEq[3];            // zone EQ: three bells (freq / gain / bandwidth), run after the slice EQ
    bool         zEqActive   = false;
    float        liveEq[5]   = { 1.0e9f, 0, 0, 0, 0 };   // Slicer live refresh: last-applied slice EQ (low/mid gain, mid freq, mid Q, high gain)
    bool         zEqPrepared = false;

    // Signalsmith stretch fields
    bool         stretchActive = false;
    std::shared_ptr<signalsmith::stretch::SignalsmithStretch<float, void>> stretcher;
    double       stretcherCfgSr = 0.0;   // sample rate the stretcher was configured for (0 = not yet)
    std::vector<float> stretchInBufL, stretchInBufR;
    std::vector<float> stretchOutBufL, stretchOutBufR;
    int          stretchOutReadPos  = 0;
    int          stretchOutAvail    = 0;
    double       stretchSrcPos      = 0.0;
    float        stretchTimeRatio   = 1.0f;
    float        stretchPitchSemis  = 0.0f;


    bool         startedViaChromaticLegato = false; // used by legato voice stealing
};
