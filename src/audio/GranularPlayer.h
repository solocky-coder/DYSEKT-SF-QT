#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <array>
#include <atomic>
#include "GrainWindow.h"
#include <cmath>
#include <memory>

//==============================================================================
//  GranularPlayer
//
//  A polyphonic granular sampler. Each held note is a voice that continuously spawns short
//  windowed grains from one source sample; the note sets the pitch of the cloud.
//
//  Core controls (all atomic, safe to change while playing):
//    position   0..1   where in the source grains start
//    scan      -2..2   speed the read position moves through the source after note-on (1 = original speed, 0 = frozen)
//    jitter     0..1   random scatter of that start position
//    grainMs    5..500 grain length
//    density    1..100 grains per second, per voice
//    tuneSemis  -24..24
//    spread     0..1   random pitch scatter per grain (curve: spread^2 * kMaxSpreadCents, so the low end is fine-grained)
//    shape      0..1   grain window: 0 = smooth (Hann), 1 = nearly rectangular (hard edges)
//    stereo     0..1   random pan per grain
//    volumeDb, pan, attackMs, releaseMs   (note envelope)
//
//  Threading: noteOn/noteOff/process run on the audio thread. setSource() may be called from
//  any thread (a lock that process() only try-locks, so it never blocks audio).
//==============================================================================
class GranularPlayer
{
public:
    static constexpr int   kMaxVoices         = 16;
    static constexpr int   kMaxGrainsPerVoice = 96;
    static constexpr float kMaxSpreadCents    = 1200.0f;

    struct Params
    {
        std::atomic<float> position   { 0.25f };
        std::atomic<float> scan       { 0.0f };    // -2..2: read position travels through the source at this x real-time speed (0 = frozen)
        std::atomic<float> jitter     { 0.05f };
        std::atomic<float> grainMs    { 80.0f };
        std::atomic<float> density    { 20.0f };
        std::atomic<float> tuneSemis  { 0.0f };
        std::atomic<float> spread     { 0.0f };
        std::atomic<float> shape      { 0.0f };
        std::atomic<float> stereo     { 0.3f };
        std::atomic<float> volumeDb   { -6.0f };
        std::atomic<float> pan        { 0.0f };
        std::atomic<float> attackMs   { 10.0f };
        std::atomic<float> releaseMs  { 250.0f };

        // Editable grain window (see GrainWindow.h). winCustom=false keeps the classic SHAPE (Tukey) window,
        // so projects saved before the editor existed sound the same.
        std::atomic<bool>     winCustom { false };
        std::atomic<float>    winX[3] { { 0.4f }, { 0.5f }, { 0.6f } };
        std::atomic<float>    winY[3] { { 1.0f }, { 1.0f }, { 1.0f } };
        std::atomic<uint32_t> winSerial { 0 };    // bumped by the UI after every edit
    };

    Params params;

    void prepare (double sampleRate)
    {
        sr = sampleRate > 0 ? sampleRate : 44100.0;
        allNotesOff (true);
    }

    /** Replaces the source sample. `buffer` is shared and never modified afterwards. */
    void setSource (std::shared_ptr<const juce::AudioBuffer<float>> buffer, double bufferSampleRate)
    {
        const juce::ScopedLock sl (sourceLock);
        source = std::move (buffer);
        sourceRate = bufferSampleRate > 0 ? bufferSampleRate : 44100.0;
        hasSource.store (source != nullptr && source->getNumSamples() > 1, std::memory_order_release);
    }

    bool hasSampleLoaded() const noexcept { return hasSource.load (std::memory_order_acquire); }
    int  getSourceLength() const
    {
        const juce::ScopedLock sl (sourceLock);
        return source != nullptr ? source->getNumSamples() : 0;
    }

    //── MIDI ──────────────────────────────────────────────────────────────────
    void noteOn (int note, float velocity01)
    {
        Voice* v = nullptr;
        for (auto& c : voices)  if (! c.active) { v = &c; break; }
        if (v == nullptr)       // steal the oldest
        {
            v = &voices[0];
            for (auto& c : voices) if (c.age > v->age) v = &c;
        }
        *v = Voice();
        v->active   = true;
        v->note     = note;
        v->velocity = juce::jlimit (0.0f, 1.0f, velocity01);
        v->spawnAcc = 1.0e9;      // spawn the first grain right away
        v->spawnThresh = 1.0;
        v->envState = Voice::Attack;
    }

    void noteOff (int note)
    {
        for (auto& v : voices)
            if (v.active && v.note == note && v.envState != Voice::Release)
                v.envState = Voice::Release;
    }

    void allNotesOff (bool immediate = false)
    {
        for (auto& v : voices)
            if (v.active)
            {
                if (immediate) v.active = false;
                else           v.envState = Voice::Release;
            }
    }

    int getActiveVoiceCount() const noexcept
    {
        int n = 0;
        for (auto& v : voices) if (v.active) ++n;
        return n;
    }

    //── UI hooks (lock-free) ──────────────────────────────────────────────────
    /** Message thread: ask for a note on/off; the audio thread applies it at the start of the next block. */
    void uiNote (int note, bool on)
    {
        const uint32_t h = qHead.load (std::memory_order_relaxed);
        qBuf[h & 31].store (on ? note + 1 : -(note + 1), std::memory_order_relaxed);
        qHead.store (h + 1, std::memory_order_release);
    }

    int   getVoiceNote  (int i) const noexcept { return uiVoiceNote[(size_t) i].load (std::memory_order_relaxed); }   // -1 = idle
    float getVoiceLevel (int i) const noexcept { return uiVoiceLevel[(size_t) i].load (std::memory_order_relaxed); }
    uint32_t getGrainStamp() const noexcept { return grainStamp.load (std::memory_order_relaxed); }
    /** Recent grain log (32 entries): start position and length as fractions of the source, plus its sequence number. */
    bool getGrainLog (int idx, float& pos, float& lenFrac, uint32_t& seq) const noexcept
    {
        seq = grainSeq[(size_t) idx].load (std::memory_order_relaxed);
        pos = grainPos[(size_t) idx].load (std::memory_order_relaxed);
        lenFrac = grainLenLog[(size_t) idx].load (std::memory_order_relaxed);
        return seq != 0;
    }

    /** Playback position (0..1) of the most recent grain start, for the UI. */
    float getDisplayPosition() const noexcept { return displayPos.load (std::memory_order_relaxed); }

    //── Audio ─────────────────────────────────────────────────────────────────
    /** Adds the granular output to `out` (does not clear it). */
    void process (juce::AudioBuffer<float>& out, int startSample, int numSamples)
    {
        drainUiNotes();
        publishUi();
        if (numSamples <= 0 || out.getNumChannels() < 1) return;
        if (getActiveVoiceCount() == 0) return;
        if (! hasSource.load (std::memory_order_acquire)) { allNotesOff (true); return; }

        const juce::ScopedTryLock sl (sourceLock);
        if (! sl.isLocked() || source == nullptr) return;

        const float* srcL = source->getReadPointer (0);
        const float* srcR = source->getNumChannels() > 1 ? source->getReadPointer (1) : srcL;
        const int    srcN = source->getNumSamples();
        const double rateRatio = sourceRate / sr;

        const float position  = params.position.load (std::memory_order_relaxed);
        const float scan      = juce::jlimit (-2.0f, 2.0f, params.scan.load (std::memory_order_relaxed));
        const double scanInc  = (double) scan * rateRatio / (double) juce::jmax (1, srcN);   // source fraction per output sample
        const float jitter    = params.jitter.load   (std::memory_order_relaxed);
        const float grainMs   = juce::jlimit (5.0f, 500.0f, params.grainMs.load (std::memory_order_relaxed));
        const float density   = juce::jlimit (1.0f, 100.0f, params.density.load (std::memory_order_relaxed));
        const float tune      = params.tuneSemis.load (std::memory_order_relaxed);
        const float spread    = params.spread.load   (std::memory_order_relaxed);
        const float shape     = params.shape.load    (std::memory_order_relaxed);
        const float stereo    = params.stereo.load   (std::memory_order_relaxed);
        const float vol       = juce::Decibels::decibelsToGain (params.volumeDb.load (std::memory_order_relaxed));
        const float panMain   = juce::jlimit (-1.0f, 1.0f, params.pan.load (std::memory_order_relaxed));
        const float attackInc = 1.0f / (float) juce::jmax (1.0, 0.001 * params.attackMs.load  (std::memory_order_relaxed) * sr);
        const float relDec    = 1.0f / (float) juce::jmax (1.0, 0.001 * params.releaseMs.load (std::memory_order_relaxed) * sr);

        const int    grainLen   = juce::jmax (16, (int) (0.001 * (double) grainMs * sr));
        const double spawnEvery = sr / (double) density;
        // keep overall level roughly steady as density / grain length change
        const float overlapGain = 1.0f / std::sqrt (juce::jmax (1.0f, density * grainMs * 0.001f));
        const float tukeyAlpha  = juce::jmap (shape, 1.0f, 0.08f);
        const bool customWin = params.winCustom.load (std::memory_order_relaxed);
        if (customWin)
        {
            const uint32_t ser = params.winSerial.load (std::memory_order_acquire);
            if (ser != lutSerial) { rebuildWindowLut(); lutSerial = ser; }
        }

        const float mainPanL = std::cos ((panMain + 1.0f) * 0.25f * juce::MathConstants<float>::pi);
        const float mainPanR = std::sin ((panMain + 1.0f) * 0.25f * juce::MathConstants<float>::pi);

        float* outL = out.getWritePointer (0, startSample);
        float* outR = out.getNumChannels() > 1 ? out.getWritePointer (1, startSample) : nullptr;

        for (auto& v : voices)
        {
            if (! v.active) continue;
            ++v.age;

            const double noteRatio = std::pow (2.0, ((double) (v.note - 60) + (double) tune) / 12.0);

            for (int i = 0; i < numSamples; ++i)
            {
                // ── note envelope ──
                if (v.envState == Voice::Attack)
                {
                    v.env += attackInc;
                    if (v.env >= 1.0f) { v.env = 1.0f; v.envState = Voice::Sustain; }
                }
                else if (v.envState == Voice::Release)
                {
                    v.env -= relDec;
                    if (v.env <= 0.0f) { v.active = false; break; }
                }

                // ── spawn ──
                if (scan != 0.0f) v.scanOff += scanInc; else v.scanOff = 0.0;

                // grains are spawned at slightly irregular intervals (+-25%, same average rate): perfectly even
                // spawning makes a pitched buzz at the density rate and deep amplitude ripple when overlap is low
                v.spawnAcc += 1.0;
                if (v.spawnAcc >= v.spawnThresh)
                {
                    v.spawnAcc = 0.0;
                    v.spawnThresh = spawnEvery * (0.75 + 0.5 * (double) rand01());
                    float posNow = position;
                    if (scan != 0.0f)
                    {
                        double e = (double) position + v.scanOff;
                        e -= std::floor (e);                 // wrap around the source
                        posNow = (float) e;
                    }
                    spawnGrain (v, srcN, posNow, jitter, grainLen, noteRatio * rateRatio, spread, stereo);
                }

                // ── mix grains ──
                float l = 0.0f, r = 0.0f;
                for (auto& g : v.grains)
                {
                    if (! g.active) continue;

                    const double idx  = g.pos;
                    const int    i0   = (int) idx;
                    const float  frac = (float) (idx - (double) i0);
                    const int    i1   = i0 + 1;
                    if (i0 < 0 || i1 >= srcN) { g.active = false; continue; }

                    // 4-point cubic (Catmull-Rom): much less harsh than linear when grains are pitched up
                    const int im = juce::jmax (0, i0 - 1), i2 = juce::jmin (srcN - 1, i0 + 2);
                    auto cubic = [frac] (float y0, float y1, float y2, float y3)
                    {
                        const float c1 = 0.5f * (y2 - y0);
                        const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
                        const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
                        return ((c3 * frac + c2) * frac + c1) * frac + y1;
                    };
                    const float sL = cubic (srcL[im], srcL[i0], srcL[i1], srcL[i2]);
                    const float sR = (srcR == srcL) ? sL : cubic (srcR[im], srcR[i0], srcR[i1], srcR[i2]);

                    const float t = (float) g.age / (float) g.length;
                    const float w = customWin ? lutAt (t) : windowAt (t, tukeyAlpha);

                    l += sL * w * g.gainL;
                    r += sR * w * g.gainR;

                    g.pos += g.inc;
                    if (++g.age >= g.length) g.active = false;
                }

                const float gain = vol * overlapGain * v.velocity * v.env;
                const float oL = l * gain, oR = r * gain;
                outL[i] += oL * mainPanL * 1.41421356f;
                if (outR != nullptr) outR[i] += oR * mainPanR * 1.41421356f;
            }
        }
    }

private:
    void drainUiNotes()
    {
        uint32_t t = qTail;
        const uint32_t h = qHead.load (std::memory_order_acquire);
        while (t != h)
        {
            const int v = qBuf[t & 31].load (std::memory_order_relaxed);
            if (v > 0) noteOn (v - 1, 0.8f); else if (v < 0) noteOff (-v - 1);
            ++t;
        }
        qTail = t;
    }

    void publishUi()
    {
        for (size_t i = 0; i < voices.size(); ++i)
        {
            const auto& v = voices[i];
            uiVoiceNote[i].store (v.active ? v.note : -1, std::memory_order_relaxed);
            uiVoiceLevel[i].store (v.active ? v.env * v.velocity : 0.0f, std::memory_order_relaxed);
        }
    }

    struct Grain
    {
        bool   active = false;
        double pos = 0.0, inc = 1.0;
        int    age = 0, length = 0;
        float  gainL = 1.0f, gainR = 1.0f;
    };

    struct Voice
    {
        enum EnvState { Attack, Sustain, Release };
        bool   active = false;
        int    note = 60, age = 0;
        float  velocity = 1.0f, env = 0.0f;
        EnvState envState = Attack;
        double spawnAcc = 0.0, spawnThresh = 1.0;
        double scanOff = 0.0;     // source-fraction travelled since note-on
        int    nextGrain = 0;
        std::array<Grain, kMaxGrainsPerVoice> grains {};
    };

    float rand01()
    {
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
        return (float) (rng & 0xFFFFFF) / (float) 0x1000000;
    }

    static constexpr int kLut = 256;
    std::array<float, kLut + 1> windowLut {};
    uint32_t lutSerial = 0xFFFFFFFFu;

    void rebuildWindowLut() noexcept
    {
        float xi[3], yi[3];
        for (int i = 0; i < 3; ++i)
        {
            xi[i] = params.winX[i].load (std::memory_order_relaxed);
            yi[i] = params.winY[i].load (std::memory_order_relaxed);
        }
        for (int i = 0; i <= kLut; ++i)
            windowLut[(size_t) i] = grainwin::curveAt ((float) i / (float) kLut, xi, yi);
    }
    float lutAt (float t) const noexcept
    {
        const float f = juce::jlimit (0.0f, 1.0f, t) * (float) kLut;
        const int   i = juce::jmin ((int) f, kLut - 1);
        const float a = f - (float) i;
        return windowLut[(size_t) i] + a * (windowLut[(size_t) i + 1] - windowLut[(size_t) i]);
    }

    static float windowAt (float t, float alpha) noexcept
    {
        const float h = alpha * 0.5f;
        if (t < h)         return 0.5f * (1.0f - std::cos (juce::MathConstants<float>::pi * t / h));
        if (t > 1.0f - h)  return 0.5f * (1.0f - std::cos (juce::MathConstants<float>::pi * (1.0f - t) / h));
        return 1.0f;
    }

    void spawnGrain (Voice& v, int srcN, float position, float jitter, int grainLen,
                     double ratio, float spread, float stereo)
    {
        auto& g = v.grains[(size_t) v.nextGrain];
        v.nextGrain = (v.nextGrain + 1) % kMaxGrainsPerVoice;

        const float jit = (rand01() * 2.0f - 1.0f) * jitter;
        const float p   = juce::jlimit (0.0f, 1.0f, position + jit);
        const float cents = (rand01() * 2.0f - 1.0f) * spread * spread * kMaxSpreadCents;
        const double inc = ratio * std::pow (2.0, (double) cents / 1200.0);

        // make sure the grain can play to its end inside the source
        const double span = inc * (double) grainLen;
        const double maxStart = juce::jmax (0.0, (double) (srcN - 2) - span);
        g.pos    = juce::jmin ((double) p * (double) (srcN - 2), maxStart);
        g.inc    = inc;
        g.age    = 0;
        g.length = grainLen;

        const float pan = (rand01() * 2.0f - 1.0f) * stereo;
        g.gainL  = std::cos ((pan + 1.0f) * 0.25f * juce::MathConstants<float>::pi) * 1.41421356f;
        g.gainR  = std::sin ((pan + 1.0f) * 0.25f * juce::MathConstants<float>::pi) * 1.41421356f;
        g.active = true;

        displayPos.store ((float) (g.pos / (double) juce::jmax (1, srcN)), std::memory_order_relaxed);
        const uint32_t s = grainStamp.fetch_add (1, std::memory_order_relaxed) + 1;
        const size_t gi = (size_t) (s & 31u);
        grainPos[gi].store ((float) (g.pos / (double) juce::jmax (1, srcN)), std::memory_order_relaxed);
        grainLenLog[gi].store ((float) (span / (double) juce::jmax (1, srcN)), std::memory_order_relaxed);
        grainSeq[gi].store (s, std::memory_order_relaxed);
    }

    double sr = 44100.0, sourceRate = 44100.0;
    std::shared_ptr<const juce::AudioBuffer<float>> source;
    mutable juce::CriticalSection sourceLock;
    std::atomic<bool>  hasSource { false };
    std::atomic<float> displayPos { 0.0f };
    std::array<std::atomic<int>,   kMaxVoices> uiVoiceNote  {};
    std::array<std::atomic<float>, kMaxVoices> uiVoiceLevel {};
    std::atomic<uint32_t> grainStamp { 0 };
    std::array<std::atomic<float>,    32> grainPos {}, grainLenLog {};
    std::array<std::atomic<uint32_t>, 32> grainSeq {};
    std::array<std::atomic<int>, 32> qBuf {};
    std::atomic<uint32_t> qHead { 0 };
    uint32_t qTail = 0;
    std::array<Voice, kMaxVoices> voices {};
    uint32_t rng = 0x9E3779B9u;
};
