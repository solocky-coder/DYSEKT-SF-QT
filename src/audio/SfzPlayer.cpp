// =============================================================================
//  SfzPlayer.cpp  —  Real-time SF2/SFZ playback engine
//                    SF2 → FluidSynth backend
//                    SFZ → sfizz backend
// =============================================================================
#include "SfzPlayer.h"
#include <limits>
#include "../ui/ZoneEnvelopeRanges.h"
#include <cmath>   // std::log2, std::log10 — ADSR unit conversion (see applyFluidAdsrFromUi)
#include "FluidSynthGlobalLock.h"

// ── EXPERIMENTAL — isolating the Aug 11 load-time crash (see the long
// comment at the FluidSynth SF2 load site below). This tests whether
// raising synth.audio-groups to 16 crashes on its own, with reverb/chorus
// held OFF, as opposed to the audio-channels bump + effects-on combination
// that was tried and reverted last time. Leave this at 0 for normal builds.
// Flip to 1 ONLY in a debug/ASan build for a supervised test run — do not
// ship a release with this on until it's confirmed not to crash.
#ifndef XIVA_SF2_EXPERIMENTAL_MULTI_GROUP
  #define XIVA_SF2_EXPERIMENTAL_MULTI_GROUP 0
#endif

#if XIVA_HAS_SFIZZ
  // Include sfizz C API via path relative to the project root.
  // This avoids relying on target_include_directories propagation.
  #include "../../sfizz/src/sfizz.h"
#endif

// ── TEMPORARY diagnostic logging for the "SF2-PLAYER produces no audio"
// investigation. Self-contained (SfzPlayer has no back-reference to
// XivaProcessor, so it can't use processor.crashLogger) — writes to its
// own file in the same log folder as xiva_crash.log. Only called on
// note-on (rare), never per-block, so it won't glitch playback. Remove once
// the root cause is confirmed and fixed.
// Diagnostic log for the SF2/SFZ player. It opens a file, takes a lock and builds strings, so it
// must never run on the audio thread in a normal build: the SF2_DBG(...) calls compile to nothing
// (arguments are not even evaluated) unless XIVA_SF2_DEBUG_LOG is defined.
#if XIVA_SF2_DEBUG_LOG
 #define SF2_DBG(...) sf2DebugLogImpl (__VA_ARGS__)
#else
 #define SF2_DBG(...) do {} while (0)
#endif

[[maybe_unused]] static void sf2DebugLogImpl (const juce::String& msg)
{
    static juce::CriticalSection sf2DebugLogLock;
    juce::ScopedLock sl (sf2DebugLogLock);

    static std::unique_ptr<juce::FileLogger> sf2Logger;
    if (sf2Logger == nullptr)
    {
      #if JUCE_WINDOWS
        auto dir = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
                       .getChildFile ("DunSoft/XIVA");
      #elif JUCE_MAC
        auto dir = juce::File::getSpecialLocation (juce::File::userHomeDirectory)
                       .getChildFile ("Library/Logs/DunSoft/XIVA");
      #else
        auto dir = juce::File::getSpecialLocation (juce::File::userHomeDirectory)
                       .getChildFile (".config/DunSoft/XIVA");
      #endif
        dir.createDirectory();
        sf2Logger = std::make_unique<juce::FileLogger> (
            dir.getChildFile ("sf2_player_debug.log"), "SF2-PLAYER audio debug log");
    }
    sf2Logger->logMessage (msg);
}

// =============================================================================
//  Constructor / destructor
// =============================================================================

SfzPlayer::SfzPlayer()
{
    // Initialise all channel slots to "no pending change"
    for (auto& slot : pendingChannelAssignment)
        slot.store (-1, std::memory_order_relaxed);
    for (int i = 0; i < kNumSf2Tweaks; ++i)
        sf2Tweak[i].store (getSf2TweakDefaultNorm (i), std::memory_order_relaxed);
    for (auto& ch : chEnv)
        for (int k = 0; k < 4; ++k)
            ch[k].store (std::numeric_limits<float>::quiet_NaN(), std::memory_order_relaxed);
    for (int c = 0; c < 16; ++c)
    {
        chAuthValid[c].store (false, std::memory_order_relaxed);
        chAuth[c][0].store (0.001f, std::memory_order_relaxed); chAuth[c][1].store (0.001f, std::memory_order_relaxed);
        chAuth[c][2].store (100.0f, std::memory_order_relaxed); chAuth[c][3].store (0.001f, std::memory_order_relaxed);
    }

#if XIVA_HAS_FLUIDSYNTH
    // Prevent FluidSynth from spawning its own audio driver thread.
    // We only use it as an offline render engine inside processBlock.
    const char* drv[] { nullptr };
    fluid_audio_driver_register (drv);
#endif
}

SfzPlayer::~SfzPlayer()
{
    // Drain any pending load so we don't leak.
    delete pendingLoad.exchange (nullptr, std::memory_order_acq_rel);

    // Drain any pending preset list.
    delete freshPresets.exchange (nullptr, std::memory_order_acq_rel);

#if XIVA_HAS_FLUIDSYNTH
    if (synth != nullptr || settings != nullptr)
    {
        FLUIDSYNTH_LIFECYCLE_LOCK();
        if (synth    != nullptr) { delete_fluid_synth    (synth);    synth    = nullptr; }
        if (settings != nullptr) { delete_fluid_settings (settings); settings = nullptr; }
    }
#endif

#if XIVA_HAS_SFIZZ
    if (sfizzSynth != nullptr) { sfizz_free (sfizzSynth); sfizzSynth = nullptr; }
#endif
}

// =============================================================================
//  UI-thread API
// =============================================================================

void SfzPlayer::loadFile (const juce::File& f, juce::ThreadPool& pool)
{
    pendingFilePath = f.getFullPathName();   // record immediately for UI queries
    loadPool        = &pool;

    // Snapshot `f` to a private temp copy on the background pool before
    // publishing a PendingLoad, instead of handing applyPendingLoad() (audio
    // thread) the caller's own path directly. This closes the race behind
    // the SFZ-PLAYER crash-on-replace bug: applyPendingLoad() calls
    // sfizz_load_file()/fluid_synth_sfload() straight off disk at the top of
    // process(), and callers such as MultisamplerEditor::performEngineSync()
    // rewrite that exact same on-disk file from a background thread on every
    // debounced edit. A fast edit/replace could previously land the audio
    // thread's read in the middle of that rewrite, handing sfizz a torn
    // file — matching the crash log's "OK regions=1" immediately followed by
    // "FAILED regions=-1" right before the unhandled-exception crash. Once
    // this copy has been made, nothing else ever touches it, so the later
    // read on the audio thread is guaranteed to see a complete, stable file
    // no matter how fast subsequent edits arrive.
    pool.addJob ([this, f]
    {
        auto* pkg = new PendingLoad();
        pkg->shouldUnload  = false;
        pkg->originalFile  = f;   // always the real, user-facing path

        const auto tempCopy = juce::File::createTempFile (f.getFileExtension());
        if (f.existsAsFile() && f.copyFileTo (tempCopy))
        {
            pkg->file       = tempCopy;
            pkg->isTempCopy = true;
        }
        else
        {
            // Snapshot failed (source vanished, disk full, permissions...) —
            // fall back to the original path so this degrades to exactly
            // the pre-fix behaviour rather than silently dropping the load.
            tempCopy.deleteFile();
            pkg->file       = f;
            pkg->isTempCopy = false;
        }

        delete pendingLoad.exchange (pkg, std::memory_order_acq_rel);
    });
}

void SfzPlayer::unload()
{
    auto* pkg        = new PendingLoad();
    pkg->shouldUnload = true;
    delete pendingLoad.exchange (pkg, std::memory_order_acq_rel);
}

void SfzPlayer::setVolume      (float g) { volume.store (g, std::memory_order_relaxed); }
void SfzPlayer::setTranspose   (int s)   { transpose.store (s, std::memory_order_relaxed); }
void SfzPlayer::setPitchShift  (float s) { pitchShift.store (juce::jlimit (-24.0f, 24.0f, s),
                                                               std::memory_order_relaxed); }
void SfzPlayer::setMidiChannel (int c)   { midiChannel.store (c, std::memory_order_relaxed); }

// ── SFZ ADSR setters ──────────────────────────────────────────────────────────

void SfzPlayer::setSfzAttack  (float s) noexcept
{
    sfzAttackSec .store (juce::jlimit (0.0f,  30.0f, s), std::memory_order_relaxed);
    sfzAdsrDirty .store (true, std::memory_order_release);
}
void SfzPlayer::setSfzDecay   (float s) noexcept
{
    sfzDecaySec  .store (juce::jlimit (0.0f,  30.0f, s), std::memory_order_relaxed);
    sfzAdsrDirty .store (true, std::memory_order_release);
}
void SfzPlayer::setSfzSustain (float p) noexcept
{
    sfzSustainPct.store (juce::jlimit (0.0f, 100.0f, p), std::memory_order_relaxed);
    sfzAdsrDirty .store (true, std::memory_order_release);
}
void SfzPlayer::setSfzRelease (float s) noexcept
{
    sfzReleaseSec.store (juce::jlimit (0.0f,  60.0f, s), std::memory_order_relaxed);
    sfzAdsrDirty .store (true, std::memory_order_release);
}

// ── JUCE ADSR setter (Option B — post-render envelope) ───────────────────────

void SfzPlayer::setJuceAdsr (float attackSec, float decaySec,
                              float sustainLvl, float releaseSec) noexcept
{
    juceAdsrAttack .store (juce::jlimit (0.0f, 30.0f,  attackSec),  std::memory_order_relaxed);
    juceAdsrDecay  .store (juce::jlimit (0.0f, 30.0f,  decaySec),   std::memory_order_relaxed);
    juceAdsrSustain.store (juce::jlimit (0.0f,  1.0f,  sustainLvl), std::memory_order_relaxed);
    juceAdsrRelease.store (juce::jlimit (0.0f, 60.0f,  releaseSec), std::memory_order_relaxed);
    juceAdsrParamsDirty.store (true, std::memory_order_release);
}

// ── Per-zone vol/pan (SFZ only — sfizz OSC) ──────────────────────────────────

void SfzPlayer::setZoneVolume (int regionIndex, float volDb) noexcept
{
#if XIVA_HAS_SFIZZ
    if (sfizzSynth == nullptr || !isSfzFile) return;
    const int numRegions = sfizz_get_num_regions (sfizzSynth);
    if (regionIndex < 0 || regionIndex >= numRegions) return;

    char path[64];
    snprintf (path, sizeof (path), "/region%d/volume", regionIndex);
    sfizz_arg_t arg;
    arg.f = juce::jlimit (-144.0f, 6.0f, volDb);
    sfizz_send_message (sfizzSynth, nullptr, 0, path, "f", &arg);
#else
    juce::ignoreUnused (regionIndex, volDb);
#endif
}

void SfzPlayer::setZonePan (int regionIndex, float pan) noexcept
{
#if XIVA_HAS_SFIZZ
    if (sfizzSynth == nullptr || !isSfzFile) return;
    const int numRegions = sfizz_get_num_regions (sfizzSynth);
    if (regionIndex < 0 || regionIndex >= numRegions) return;

    // SFZ pan opcode is in percent: -100 (L) .. 0 (C) .. +100 (R)
    char path[64];
    snprintf (path, sizeof (path), "/region%d/pan", regionIndex);
    sfizz_arg_t arg;
    arg.f = juce::jlimit (-100.0f, 100.0f, pan * 100.0f);
    sfizz_send_message (sfizzSynth, nullptr, 0, path, "f", &arg);
#else
    juce::ignoreUnused (regionIndex, pan);
#endif
}

void SfzPlayer::setZoneTune (int regionIndex, float cents) noexcept
{
#if XIVA_HAS_SFIZZ
    if (sfizzSynth == nullptr || !isSfzFile) return;
    const int numRegions = sfizz_get_num_regions (sfizzSynth);
    if (regionIndex < 0 || regionIndex >= numRegions) return;

    char path[64];
    snprintf (path, sizeof (path), "/region%d/tune", regionIndex);
    sfizz_arg_t arg;
    arg.f = juce::jlimit (-100.0f, 100.0f, cents);
    sfizz_send_message (sfizzSynth, nullptr, 0, path, "f", &arg);
#else
    juce::ignoreUnused (regionIndex, cents);
#endif
}

void SfzPlayer::sendAdsrToSfizz()
{
#if XIVA_HAS_SFIZZ
    if (sfizzSynth == nullptr) return;
    const int numRegions = sfizz_get_num_regions (sfizzSynth);
    if (numRegions <= 0) return;

    const float attack  = sfzAttackSec .load (std::memory_order_relaxed);
    const float decay   = sfzDecaySec  .load (std::memory_order_relaxed);
    const float sustain = sfzSustainPct.load (std::memory_order_relaxed);
    const float release = sfzReleaseSec.load (std::memory_order_relaxed);

    auto sendFloat = [&] (int region, const char* opcode, float value)
    {
        char path[64];
        snprintf (path, sizeof (path), "/region%d/%s", region, opcode);
        sfizz_arg_t arg;
        arg.f = value;
        sfizz_send_message (sfizzSynth, nullptr, 0, path, "f", &arg);
    };

    for (int i = 0; i < numRegions; ++i)
    {
        sendFloat (i, "ampeg_attack",  attack);
        sendFloat (i, "ampeg_decay",   decay);
        sendFloat (i, "ampeg_sustain", sustain);
        sendFloat (i, "ampeg_release", release);
    }
#endif
}

void SfzPlayer::setPan (float p)
{
    pan.store (juce::jlimit (-1.0f, 1.0f, p), std::memory_order_relaxed);
#if XIVA_HAS_FLUIDSYNTH
    if (synth != nullptr && !isSfzFile)
    {
        // CC10 pan: 0 = hard L, 64 = centre, 127 = hard R
        const int cc10 = juce::jlimit (0, 127,
            juce::roundToInt ((p + 1.0f) * 0.5f * 127.0f));
        // Channels 0/1 (MIDI ch 1/2) are reserved for the Slicer/SFZ-Player —
        // never write CC data there, even though no note ever routes to them.
        for (int ch = 2; ch < 16; ++ch)
            fluid_synth_cc (synth, ch, 10, cc10);
    }
#endif
#if XIVA_HAS_SFIZZ
    if (sfizzSynth != nullptr && isSfzFile)
    {
        const int cc10 = juce::jlimit (0, 127,
            juce::roundToInt ((p + 1.0f) * 0.5f * 127.0f));
        sfizz_send_cc (sfizzSynth, 0, 10, cc10);
    }
#endif
}

void SfzPlayer::setFineTune (float cents)
{
    fineTune.store (juce::jlimit (-100.0f, 100.0f, cents), std::memory_order_relaxed);
#if XIVA_HAS_FLUIDSYNTH
    if (synth != nullptr && !isSfzFile)
        // Channels 0/1 (MIDI ch 1/2) are reserved for the Slicer/SFZ-Player —
        // never write generator data there, even though no note ever routes to them.
        for (int ch = 2; ch < 16; ++ch)
            fluid_synth_set_gen (synth, ch, GEN_FINETUNE, cents);
#endif
    // sfizz fine-tune is applied via pitch-bend offset on next note — no direct API
}

void SfzPlayer::setReverb (float level)
{
    reverb.store (juce::jlimit (0.0f, 1.0f, level), std::memory_order_relaxed);
    // The FluidSynth reverb level stays fixed; per-channel amounts come from the CC91 sends.
    applyFluidReverb();
}

void SfzPlayer::applyFluidReverb()
{
#if XIVA_HAS_FLUIDSYNTH
    if (synth != nullptr && ! isSfzFile)
        fluid_synth_set_reverb (synth,
            (double) reverbSize .load (std::memory_order_relaxed) * 0.01,   // room size 0..1
            (double) reverbDamp .load (std::memory_order_relaxed) * 0.01,   // damping   0..1
            (double) reverbWidth.load (std::memory_order_relaxed) * 0.01,   // width
            0.9);                                                           // FluidSynth's default level
#endif
}

void SfzPlayer::setChorus (float level)
{
    chorus.store (juce::jlimit (0.0f, 1.0f, level), std::memory_order_relaxed);
    applyFluidChorus();
}

void SfzPlayer::applyFluidChorus()
{
#if XIVA_HAS_FLUIDSYNTH
    if (synth != nullptr && !isSfzFile)
        fluid_synth_set_chorus (synth,
            3,                                                                  // voice count (1–99)
            (double) chorus.load (std::memory_order_relaxed) * 10.0,           // level       (0.0–10.0)
            (double) sf2TweakValue (TweakChorusRate,  sf2Tweak[TweakChorusRate] .load (std::memory_order_relaxed)), // speed Hz (0.29–5.0)
            (double) sf2TweakValue (TweakChorusDepth, sf2Tweak[TweakChorusDepth].load (std::memory_order_relaxed)), // depth ms (0.0–21.0)
            FLUID_CHORUS_MOD_SINE);
#endif
    // sfizz: no chorus API
}

// ── SF2 TWEAK ─────────────────────────────────────────────────────────────────
float SfzPlayer::getSf2TweakDefaultNorm (int id) noexcept
{
    switch (id)
    {
        case TweakLfoRate:       return 0.738f;                          // ~5 Hz
        case TweakChorusRate:    return (0.3f - 0.29f) / (5.0f - 0.29f); // old hard-coded 0.3 Hz
        case TweakChorusDepth:   return 8.0f / 21.0f;                    // old hard-coded 8 ms
        case TweakChorusLevel:   return 0.2f;                            // matches `chorus` default
        case TweakDelayTime:     return 0.642f;                          // ~250 ms
        case TweakDelayFeedback: return 0.333f;                          // ~30 %
        default:                 return 0.0f;                            // depths / mix / drive: neutral
    }
}

// Envelope init = the Multisampler zone defaults: instant attack, 0 decay, full sustain, 5 ms release (click guard).
static constexpr float kEnvInit[4] = { 0.0f, 0.0f, 100.0f, 0.005f };

float SfzPlayer::sf2TweakValue (int id, float n) noexcept
{
    n = juce::jlimit (0.0f, 1.0f, n);
    switch (id)
    {
        case TweakLfoRate:       return 0.1f * std::pow (200.0f, n);    // 0.1 .. 20 Hz (log)
        case TweakLfoPitch:      return n * 200.0f;                     // cents (vibrato, 0..2 semitones)
        case TweakLfoVolume:     return n * 120.0f;                     // centibels (0..12 dB tremolo)
        case TweakLfoCutoff:     return n * 2400.0f;                    // cents (0..2 octaves)
        case TweakChorusRate:    return 0.29f + n * (5.0f - 0.29f);     // Hz
        case TweakChorusDepth:   return n * 21.0f;                      // ms
        case TweakChorusLevel:   return n;
        case TweakDelayTime:     return 10.0f * std::pow (150.0f, n);   // 10 .. 1500 ms (log)
        case TweakDelayFeedback: return n * 0.90f;
        case TweakDelayMix:      return n;
        case TweakDrive:         return n;
        default:                 return 0.0f;
    }
}

void SfzPlayer::setSf2Tweak (int id, float norm) noexcept
{
    if (id < 0 || id >= kNumSf2Tweaks) return;
    if (id >= TweakEnvAttack)
    {
        // Real units: seconds (cube-tapered knob, same ranges as the other players) / sustain level %.
        // A negative norm means "back to as authored".
        const int k = id - TweakEnvAttack;
        float v = std::numeric_limits<float>::quiet_NaN();
        if (norm >= 0.0f)
        {
            norm = juce::jmin (1.0f, norm);
            v = k == 2 ? norm * 100.0f
                       : ZoneEnv::knobToTime (norm, k == 0 ? ZoneEnv::kMaxAttackSec : k == 1 ? ZoneEnv::kMaxDecaySec : ZoneEnv::kMaxReleaseSec);
        }
        chEnv[envChannel.load (std::memory_order_relaxed)][k].store (v, std::memory_order_relaxed);
        return;
    }
    norm = juce::jlimit (0.0f, 1.0f, norm);
    if (id == TweakChorusLevel) { setChorus (norm); return; }
    sf2Tweak[id].store (norm, std::memory_order_relaxed);
    if (id == TweakChorusRate || id == TweakChorusDepth)
        applyFluidChorus();
}

float SfzPlayer::getSf2Tweak (int id) const noexcept
{
    if (id < 0 || id >= kNumSf2Tweaks) return 0.0f;
    if (id >= TweakEnvAttack)
    {
        const int   ch = envChannel.load (std::memory_order_relaxed);
        const int   k  = id - TweakEnvAttack;
        float v = chEnv[ch][k].load (std::memory_order_relaxed);
        if (std::isnan (v)) v = kEnvInit[k];   // init = the other players' defaults
        return k == 2 ? juce::jlimit (0.0f, 1.0f, v * 0.01f)
                      : ZoneEnv::timeToKnob (v, k == 0 ? ZoneEnv::kMaxAttackSec : k == 1 ? ZoneEnv::kMaxDecaySec : ZoneEnv::kMaxReleaseSec);
    }
    return id == TweakChorusLevel ? chorus.load (std::memory_order_relaxed)
                                  : sf2Tweak[id].load (std::memory_order_relaxed);
}

juce::String SfzPlayer::getSf2TweakText (int id) const
{
    if (id >= TweakEnvAttack)
    {
        const float n = getSf2Tweak (id);
        if (id == TweakEnvSustain) return juce::String (juce::roundToInt (n * 100.0f)) + "%";
        const float sec = ZoneEnv::knobToTime (n, id == TweakEnvAttack ? ZoneEnv::kMaxAttackSec
                                                : id == TweakEnvDecay  ? ZoneEnv::kMaxDecaySec : ZoneEnv::kMaxReleaseSec);
        return sec < 1.0f ? juce::String (juce::roundToInt (sec * 1000.0f)) + " ms" : juce::String (sec, 2) + " s";
    }
    const float v = sf2TweakValue (id, getSf2Tweak (id));
    switch (id)
    {
        case TweakLfoRate:     return juce::String (v, v < 10.0f ? 1 : 0) + " Hz";
        case TweakLfoPitch:    return juce::String (juce::roundToInt (v)) + " c";
        case TweakLfoVolume:   return juce::String (v / 10.0f, 1) + " dB";
        case TweakLfoCutoff:   return juce::String (v / 1200.0f, 1) + " oct";
        case TweakChorusRate:  return juce::String (v, 2) + " Hz";
        case TweakChorusDepth: return juce::String (v, 1) + " ms";
        case TweakDelayTime:   return juce::String (juce::roundToInt (v)) + " ms";
        default:               return juce::String (juce::roundToInt (v * 100.0f)) + "%";   // level / feedback / mix / drive
    }
}

// Mod-LFO generators on channels 2-15 (0-based; 0/1 are Slicer/SFZ-Player). Like the filter/ADSR
// these are additive offsets on the SoundFont's own values and program changes reset them, so
// this is re-applied every block and after load. All three depths at 0 -> every offset is 0,
// i.e. the SoundFont plays exactly as authored.
void SfzPlayer::applyFluidLfoFromUi()
{
#if XIVA_HAS_FLUIDSYNTH
    if (synth == nullptr) return;

    const float pitch = sf2TweakValue (TweakLfoPitch,  sf2Tweak[TweakLfoPitch] .load (std::memory_order_relaxed));
    const float vol   = sf2TweakValue (TweakLfoVolume, sf2Tweak[TweakLfoVolume].load (std::memory_order_relaxed));
    const float cut   = sf2TweakValue (TweakLfoCutoff, sf2Tweak[TweakLfoCutoff].load (std::memory_order_relaxed));
    const bool  on    = (pitch > 0.0f || vol > 0.0f || cut > 0.0f);
    const float hz    = sf2TweakValue (TweakLfoRate,   sf2Tweak[TweakLfoRate]  .load (std::memory_order_relaxed));
    const float rateOffsetCents = on ? 1200.0f * std::log2 (hz / 8.176f) : 0.0f;   // MODLFOFREQ: 0 cents = 8.176 Hz

    for (int ch = 2; ch < 16; ++ch)
    {
        fluid_synth_set_gen (synth, ch, GEN_MODLFOFREQ,     rateOffsetCents);
        fluid_synth_set_gen (synth, ch, GEN_MODLFOTOPITCH, pitch);
        fluid_synth_set_gen (synth, ch, GEN_MODLFOTOVOL,   vol);
        fluid_synth_set_gen (synth, ch, GEN_MODLFOTOFILTERFC, cut);
    }
#endif
}

// Drive: tanh saturation blended in over the first ~12 % of the knob, so 0 % is a bit-exact
// bypass with no step as it leaves zero. Gain is matched so a 0.5-amplitude signal keeps its
// level at any setting (the change is tone, not loudness).
void SfzPlayer::applySf2Drive (float* l, float* r, int n) noexcept
{
    driveSm.setTargetValue (sf2TweakValue (TweakDrive, sf2Tweak[TweakDrive].load (std::memory_order_relaxed)));
    if (! driveSm.isSmoothing() && driveSm.getTargetValue() <= 0.0f)
        return;

    for (int i = 0; i < n; ++i)
    {
        const float a   = driveSm.getNextValue();
        const float w   = juce::jmin (1.0f, a * 8.0f);
        const float pre = 1.0f + 11.0f * a;
        const float g   = 0.5f / std::tanh (0.5f * pre);
        l[i] += w * (g * std::tanh (pre * l[i]) - l[i]);
        r[i] += w * (g * std::tanh (pre * r[i]) - r[i]);
    }
}

// Delay: stereo, send-style (dry untouched, echoes added), smoothed time (no zipper while
// turning), feedback through a gentle one-pole low-pass so repeats darken like tape. At mix 0
// the line is skipped and cleared once, so old echoes never reappear when it's turned back up.
void SfzPlayer::applySf2Delay (float* l, float* r, int n) noexcept
{
    const int size = (int) delayBufL.size();
    if (size < 8) return;

    const float mixT = sf2TweakValue (TweakDelayMix, sf2Tweak[TweakDelayMix].load (std::memory_order_relaxed));
    delayMixSm.setTargetValue (mixT);
    if (! delayMixSm.isSmoothing() && mixT <= 0.0f)
    {
        if (delayWasActive)
        {
            std::fill (delayBufL.begin(), delayBufL.end(), 0.0f);
            std::fill (delayBufR.begin(), delayBufR.end(), 0.0f);
            delayLpL = delayLpR = 0.0f;
            delayWasActive = false;
        }
        return;
    }
    delayWasActive = true;

    const float sr = (float) currentSR;
    delayTimeSm.setTargetValue (sf2TweakValue (TweakDelayTime, sf2Tweak[TweakDelayTime].load (std::memory_order_relaxed)) * 0.001f * sr);
    const float fb   = sf2TweakValue (TweakDelayFeedback, sf2Tweak[TweakDelayFeedback].load (std::memory_order_relaxed));
    const float damp = 1.0f - std::exp (-2.0f * juce::MathConstants<float>::pi * 6500.0f / sr);   // ~6.5 kHz LP in the loop

    for (int i = 0; i < n; ++i)
    {
        const float dSamp = juce::jlimit (1.0f, (float) (size - 2), delayTimeSm.getNextValue());
        float rp = (float) delayWritePos - dSamp;
        if (rp < 0.0f) rp += (float) size;
        const int   i0   = (int) rp;
        const int   i1   = (i0 + 1) % size;
        const float frac = rp - (float) i0;

        const float echoL = delayBufL[(size_t) i0] + frac * (delayBufL[(size_t) i1] - delayBufL[(size_t) i0]);
        const float echoR = delayBufR[(size_t) i0] + frac * (delayBufR[(size_t) i1] - delayBufR[(size_t) i0]);

        delayLpL += damp * (echoL - delayLpL);
        delayLpR += damp * (echoR - delayLpR);

        delayBufL[(size_t) delayWritePos] = l[i] + delayLpL * fb;
        delayBufR[(size_t) delayWritePos] = r[i] + delayLpR * fb;
        delayWritePos = (delayWritePos + 1) % size;

        const float m = delayMixSm.getNextValue();
        l[i] += echoL * m;
        r[i] += echoR * m;
    }
}

// ── Post-processing Reverb EFX setters ───────────────────────────────────────

void SfzPlayer::setReverbSize (float pct) noexcept
{
    reverbSize.store (juce::jlimit (0.0f, 100.0f, pct), std::memory_order_relaxed);
    applyFluidReverb();
}

void SfzPlayer::setReverbDamp (float pct) noexcept
{
    reverbDamp.store (juce::jlimit (0.0f, 100.0f, pct), std::memory_order_relaxed);
    applyFluidReverb();
}

void SfzPlayer::setReverbWidth (float pct) noexcept
{
    reverbWidth.store (juce::jlimit (0.0f, 100.0f, pct), std::memory_order_relaxed);
    applyFluidReverb();
}

void SfzPlayer::setReverbMix (float pct) noexcept
{
    reverbMix.store (juce::jlimit (0.0f, 100.0f, pct), std::memory_order_relaxed);
}

void SfzPlayer::setReverbFreeze (bool on) noexcept
{
    reverbFreeze.store (on, std::memory_order_relaxed);
}

// ── SF2 filter setters ───────────────────────────────────────────────────────

void SfzPlayer::setSf2FilterCutoff (float hz) noexcept
{
    sf2FilterCutoffHz.store (juce::jlimit (kSf2FilterCutoffMinHz, kSf2FilterCutoffMaxHz, hz),
                              std::memory_order_relaxed);
}

void SfzPlayer::setSf2FilterResonance (float pct) noexcept
{
    sf2FilterResonancePct.store (juce::jlimit (kSf2FilterResonanceMinPct, kSf2FilterResonanceMaxPct, pct),
                                  std::memory_order_relaxed);
}

void SfzPlayer::processPostReverb (float* l, float* r, int n)
{
    if (reverbMix.load (std::memory_order_relaxed) < 0.01f)
    {
        if (reverbWasActive)
        {
            dspReverb.reset();
            reverbWasActive = false;
        }
        // juce::Reverb multiplies the dry signal by 2 (+6 dB), and the output was tuned with that
        // in place - keep exactly the same level when the reverb is skipped.
        constexpr float kJuceReverbDryGain = 2.0f;
        for (int i = 0; i < n; ++i) { l[i] *= kJuceReverbDryGain; r[i] *= kJuceReverbDryGain; }
        return;
    }
    reverbWasActive = true;
    updateReverbParams();
    float* planes[2] = { l, r };
    juce::dsp::AudioBlock<float> block (planes, 2, (size_t) n);
    juce::dsp::ProcessContextReplacing<float> ctx (block);
    dspReverb.process (ctx);
}

void SfzPlayer::updateReverbParams()
{
    juce::dsp::Reverb::Parameters p;
    p.roomSize   = reverbSize  .load (std::memory_order_relaxed) * 0.01f;  // 0–1
    p.damping    = reverbDamp  .load (std::memory_order_relaxed) * 0.01f;  // 0–1
    p.width      = reverbWidth .load (std::memory_order_relaxed) * 0.01f;  // 0–1
    p.wetLevel   = reverbMix   .load (std::memory_order_relaxed) * 0.01f;  // 0–1
    p.dryLevel   = 1.0f - p.wetLevel;
    p.freezeMode = reverbFreeze.load (std::memory_order_relaxed) ? 1.0f : 0.0f;
    dspReverb.setParameters (p);
}

void SfzPlayer::setPresetByIndex (int idx)
{
    presetIndex.store (idx, std::memory_order_relaxed);

    // Cache the bank/program for applyProgramChange so it doesn't need to
    // re-enumerate the sfont iterator (whose order may not match postPresetList).
    {
        // Use the UI-side cached list — safe to read here since setPresetByIndex
        // is always called from the UI thread and cachedPresets is UI-thread-only.
        if (idx >= 0 && idx < (int) cachedPresets.size())
        {
            pendingBank   .store (cachedPresets[(size_t) idx].bank,   std::memory_order_relaxed);
            pendingProgram.store (cachedPresets[(size_t) idx].preset, std::memory_order_relaxed);
        }
    }

    programChangePending.store (true, std::memory_order_release);
}

void SfzPlayer::setPresetOnChannel (int channel, int bank, int preset)
{
    // Channels 0/1 (MIDI ch 1/2) are permanently reserved for the
    // Slicer/SFZ-Player. Every current caller already clamps to [2, 15],
    // but that was caller discipline only — nothing here actually stopped
    // a future call site from loading a preset onto a reserved channel.
    // Guard it here too, same as previewPreset()'s isSfzFile check.
    if (channel < 2 || channel > 15) return;
    // Pack bank + preset into a single int. Bank fits in upper 16 bits (max 16383),
    // preset in lower 16 bits (max 127 for GM, up to 16383 for extended SF2).
    const int packed = (juce::jlimit (0, 0x7FFF, bank) << 16)
                     |  juce::jlimit (0, 0xFFFF, preset);
    pendingChannelAssignment[channel].store (packed, std::memory_order_relaxed);
    anyChannelDirty.store (true, std::memory_order_release);

    // Keep liveInputChannelMask in sync so live controller MIDI (arriving on
    // ch 1) is fanned out to every FluidSynth channel that has a preset loaded.
    // Without this, assigning a preset via the grid would load it into
    // FluidSynth but incoming MIDI would never be routed there — resulting in
    // "MIDI indicator blinks but no sound."
    const uint16_t bit = uint16_t(1) << channel;
    const uint16_t mask = liveInputChannelMask.load (std::memory_order_relaxed);
    liveInputChannelMask.store (mask | bit, std::memory_order_relaxed);
}

// =============================================================================
//  Per-channel mixer strip — UI-thread setters + audio-thread applicator
// =============================================================================

// Channels 0/1 (MIDI ch 1/2) are permanently reserved for the Slicer/SFZ-Player
// throughout this file — every accessor below rejects them, not just callers.

SfzPlayer::ChannelStrip SfzPlayer::getChannelStrip (int ch) const noexcept
{
    if (ch < 2 || ch >= 16) return {};
    const auto& s = channelStrips[ch];
    ChannelStrip out;
    out.volume     = s.volume    .load (std::memory_order_relaxed);
    out.pan        = s.pan       .load (std::memory_order_relaxed);
    out.reverbSend = s.reverbSend.load (std::memory_order_relaxed);
    out.preMuteVol = s.preMuteVol.load (std::memory_order_relaxed);
    out.muted      = s.muted     .load (std::memory_order_relaxed);
    return out;
}

void SfzPlayer::setChannelVolume (int ch, float v) noexcept
{
    if (ch < 2 || ch >= 16) return;
    channelStrips[ch].volume .store (juce::jlimit (0.f, 1.f, v), std::memory_order_relaxed);
    channelStrips[ch].dirty  .store (true,                        std::memory_order_relaxed);
    anyStripDirty            .store (true,                        std::memory_order_release);
}

void SfzPlayer::setChannelPan (int ch, float p) noexcept
{
    if (ch < 2 || ch >= 16) return;
    channelStrips[ch].pan   .store (juce::jlimit (-1.f, 1.f, p), std::memory_order_relaxed);
    channelStrips[ch].dirty .store (true,                         std::memory_order_relaxed);
    anyStripDirty           .store (true,                         std::memory_order_release);
}

void SfzPlayer::setChannelReverbSend (int ch, float s) noexcept
{
    if (ch < 2 || ch >= 16) return;
    channelStrips[ch].reverbSend.store (juce::jlimit (0.f, 1.f, s), std::memory_order_relaxed);
    channelStrips[ch].dirty     .store (true,                        std::memory_order_relaxed);
    anyStripDirty               .store (true,                        std::memory_order_release);
}

void SfzPlayer::setChannelMuted (int ch, bool mute) noexcept
{
    if (ch < 2 || ch >= 16) return;
    auto& s = channelStrips[ch];
    if (mute && ! s.muted.load (std::memory_order_relaxed))
        s.preMuteVol.store (s.volume.load (std::memory_order_relaxed), std::memory_order_relaxed);
    s.muted.store (mute, std::memory_order_relaxed);
    s.dirty.store (true, std::memory_order_relaxed);
    anyStripDirty.store (true, std::memory_order_release);
}

void SfzPlayer::soloChannel (int ch) noexcept
{
    if (ch < 2 || ch >= 16) return;
    // i starts at 2 — channels 0/1 (MIDI ch 1/2) are reserved for the
    // Slicer/SFZ-Player and must never be muted/unmuted by SF2 solo logic.
    for (int i = 2; i < 16; ++i)
    {
        const bool shouldMute = (i != ch);
        auto& s = channelStrips[i];
        if (shouldMute && ! s.muted.load (std::memory_order_relaxed))
            s.preMuteVol.store (s.volume.load (std::memory_order_relaxed), std::memory_order_relaxed);
        s.muted.store (shouldMute, std::memory_order_relaxed);
        s.dirty.store (true,       std::memory_order_relaxed);
    }
    anyStripDirty.store (true, std::memory_order_release);
}

void SfzPlayer::clearSolo() noexcept
{
    for (int i = 2; i < 16; ++i)
    {
        auto& s = channelStrips[i];
        if (s.muted.load (std::memory_order_relaxed))
        {
            // Restore pre-mute volume then unmute
            s.volume.store (s.preMuteVol.load (std::memory_order_relaxed), std::memory_order_relaxed);
            s.muted.store (false, std::memory_order_relaxed);
            s.dirty.store (true,  std::memory_order_relaxed);
        }
    }
    anyStripDirty.store (true, std::memory_order_release);
}

void SfzPlayer::applyDirtyStrips()
{
#if XIVA_HAS_FLUIDSYNTH
    if (synth == nullptr) return;
    if (! anyStripDirty.load (std::memory_order_acquire)) return;
    anyStripDirty.store (false, std::memory_order_relaxed);

    // Channels 0/1 (MIDI ch 1/2) are reserved for the Slicer/SFZ-Player.
    // clearChannelPresets() marks every strip 0-15 dirty as part of its
    // reset sweep, so this loop must exclude them explicitly rather than
    // relying on the dirty flag alone.
    for (int ch = 2; ch < 16; ++ch)
    {
        auto& s = channelStrips[ch];
        if (! s.dirty.load (std::memory_order_relaxed)) continue;
        s.dirty.store (false, std::memory_order_relaxed);

        const bool  muted = s.muted      .load (std::memory_order_relaxed);
        const float vol   = muted ? 0.f : s.volume.load (std::memory_order_relaxed);
        const float pan   = s.pan        .load (std::memory_order_relaxed);
        const float rev   = s.reverbSend .load (std::memory_order_relaxed);

        // CC7 volume  0..127
        fluid_synth_cc (synth, ch, 7,  juce::roundToInt (vol * 127.f));
        // CC10 pan    0 = L, 64 = C, 127 = R
        fluid_synth_cc (synth, ch, 10, juce::roundToInt ((pan + 1.0f) * 63.5f));
        // CC91 reverb send 0..127
        fluid_synth_cc (synth, ch, 91, juce::roundToInt (rev * 127.f));
    }
#endif
}

void SfzPlayer::clearChannelPresets()
{
    for (auto& slot : pendingChannelAssignment)
        slot.store (-1, std::memory_order_relaxed);
    anyChannelDirty.store (false, std::memory_order_relaxed);
    liveInputChannelMask.store (0, std::memory_order_relaxed);

    // Reset per-channel mixer strips to defaults
    for (auto& s : channelStrips)
    {
        s.volume    .store (1.0f,  std::memory_order_relaxed);
        s.pan       .store (0.0f,  std::memory_order_relaxed);
        s.reverbSend.store (0.0f,  std::memory_order_relaxed);
        s.preMuteVol.store (1.0f,  std::memory_order_relaxed);
        s.muted     .store (false, std::memory_order_relaxed);
        s.dirty     .store (true,  std::memory_order_relaxed);  // push defaults to FluidSynth
    }
    anyStripDirty.store (true, std::memory_order_release);
}

// =============================================================================
//  Preview (audition) — channel 15 scratch slot, no MIDI-channel ownership
// =============================================================================
static constexpr int kPreviewChannel = 15;   // 0-based FluidSynth channel (MIDI ch 16)

void SfzPlayer::previewPreset (int bank, int preset)
{
    // Channel 15 is only a free scratch slot when an SF2 file is loaded.
    // SFZ playback owns channel 15 (sfizz); calling this while an SFZ is
    // active would corrupt that channel.  The UI gates this already, but
    // guard here too so a future refactor can't silently break it.
    jassert (! isSfzFile);
    if (isSfzFile) return;

    // Load onto the preview channel only.  Do NOT touch channel 0 — it may
    // hold a real user-assigned preset in multi-timbral mode, and stomping
    // it here was the root cause of presets "going silent" after previewing.
    setPresetOnChannel (kPreviewChannel, bank, preset);

    // Arm a fixed Middle-C (60) demo-note request. PluginProcessor injects
    // this as a real MIDI note-on on getPreviewMidiChannel() next block and
    // follows up with the matching note-off shortly after — no channel
    // ownership, chromatic-collision guard, Arranger selection, or keyboard
    // channel involved at any point in this path.
    previewNoteNumber.store (60, std::memory_order_relaxed);
    previewNoteOnPending.store (true, std::memory_order_release);
}

void SfzPlayer::clearPreview()
{
    // Reset the preview channel only — leave ch0 untouched so any
    // user-assigned preset on channel 1 (FluidSynth ch 0) is preserved.
    setPresetOnChannel (kPreviewChannel, 0, 0);

    // Cancel any note-on that hasn't been injected yet, and request a
    // note-off for the last-armed note in case it's still sounding.
    previewNoteOnPending.store (false, std::memory_order_relaxed);
    previewNoteOffNumber.store (previewNoteNumber.load (std::memory_order_relaxed),
                                 std::memory_order_relaxed);
    previewNoteOffPending.store (true, std::memory_order_release);
}

juce::File SfzPlayer::getLoadedFile() const
{
    // activeFile is only written on the audio thread; a torn read is harmless
    // here because we only use it for display.
    return activeFile;
}

std::vector<Sf2PresetInfo> SfzPlayer::getPresetList() const
{
    // Swap in any freshly-posted list from the audio thread.
    if (auto* p = freshPresets.exchange (nullptr, std::memory_order_acq_rel))
    {
        cachedPresets = std::move (*p);
        delete p;
    }
    return cachedPresets;
}

// =============================================================================
//  Audio-thread API
// =============================================================================

void SfzPlayer::prepare (double sampleRate, int maxBlockSize)
{
    currentSR    = sampleRate;
    currentBlock = maxBlockSize;

    scratchL.assign ((size_t) maxBlockSize, 0.0f);
    scratchR.assign ((size_t) maxBlockSize, 0.0f);

    for (auto& buf : groupBuffers)
        buf.assign ((size_t) maxBlockSize, 0.0f);

    // ── Prepare post-processing reverb ────────────────────────────────────────
    {
        juce::dsp::ProcessSpec spec;
        spec.sampleRate       = sampleRate;
        spec.maximumBlockSize = static_cast<juce::uint32> (maxBlockSize);
        spec.numChannels      = 2;
        dspReverb.prepare (spec);
        updateReverbParams();
    }

    // ── SF2 TWEAK: delay line (1.6 s max) + smoothers ───────────────────────
    {
        const int delaySize = (int) (sampleRate * 1.6) + maxBlockSize + 8;
        delayBufL.assign ((size_t) delaySize, 0.0f);
        delayBufR.assign ((size_t) delaySize, 0.0f);
        delayWritePos = 0; delayLpL = delayLpR = 0.0f; delayWasActive = false;
        delayTimeSm.reset (sampleRate, 0.05);
        delayTimeSm.setCurrentAndTargetValue (sf2TweakValue (TweakDelayTime, sf2Tweak[TweakDelayTime].load()) * 0.001f * (float) sampleRate);
        delayMixSm.reset (sampleRate, 0.03);  delayMixSm.setCurrentAndTargetValue (0.0f);
        driveSm   .reset (sampleRate, 0.03);  driveSm   .setCurrentAndTargetValue (0.0f);
    }

#if XIVA_HAS_FLUIDSYNTH
    // Keep the existing synth in sync with the new sample rate.
    if (synth != nullptr)
        fluid_synth_set_sample_rate (synth, (float) sampleRate);
#endif

#if XIVA_HAS_SFIZZ
    if (sfizzSynth != nullptr)
    {
        sfizz_set_sample_rate       (sfizzSynth, (float) sampleRate);
        sfizz_set_samples_per_block (sfizzSynth, maxBlockSize);
    }
#endif

    // Prepare JUCE ADSR with current sample rate.
    juceAdsr.setSampleRate (sampleRate);
    juceAdsrParams = { juceAdsrAttack .load (std::memory_order_relaxed),
                       juceAdsrDecay  .load (std::memory_order_relaxed),
                       juceAdsrSustain.load (std::memory_order_relaxed),
                       juceAdsrRelease.load (std::memory_order_relaxed) };
    juceAdsr.setParameters (juceAdsrParams);
}

void SfzPlayer::process (const juce::MidiBuffer& midiIn,
                          float* outL, float* outR, int numSamples)
{
    // TEMP diagnostic — unconditional, no gating whatsoever. If this line
    // never appears in sf2_player_debug.log, process() itself is not being
    // invoked by the binary being tested (stale build / plugin caching /
    // wrong instance), full stop — nothing past this point matters yet.
    {
        static bool loggedEntryOnce = false;
        if (! loggedEntryOnce)
        {
            loggedEntryOnce = true;
            SF2_DBG (juce::String::fromUTF8 ("process() ENTRY — first call reached. numSamples=") + juce::String (numSamples)
                + " midiIn.getNumEvents()=" + juce::String (midiIn.getNumEvents()));
        }
    }

    // TEMP diagnostic — NOT gated to "once": the block above only ever
    // catches the very first process() call of the session (typically
    // silent, before any note is played), so it can't show us what happens
    // on an actual note-on. This logs every block that actually carries
    // MIDI, for as long as the session runs.
    if (! midiIn.isEmpty())
        SF2_DBG (juce::String::fromUTF8 ("process(): non-empty block — ") + juce::String (midiIn.getNumEvents())
            + " event(s), loaded=" + juce::String ((int) loaded.load (std::memory_order_relaxed))
            + " isSfzFile=" + juce::String ((int) isSfzFile)
            + " sfizzSynth=" + juce::String (sfizzSynth != nullptr ? "non-null" : "NULL")
            + " midiChannel(filterCh)=" + juce::String (midiChannel.load (std::memory_order_relaxed)));

    applyPendingLoad();

    if (! loaded.load (std::memory_order_relaxed))
    {
        if (! midiIn.isEmpty())
            SF2_DBG (juce::String::fromUTF8 ("process(): loaded==false — bailing out at the very top with ")
                + juce::String (midiIn.getNumEvents()) + " MIDI event(s) discarded this block.");
        return;
    }

    const int filterCh = midiChannel.load (std::memory_order_relaxed);
    const int trans    = transpose.load   (std::memory_order_relaxed);
    const float vol    = volume.load      (std::memory_order_relaxed);

    // Ensure scratch buffers are large enough
    if ((int) scratchL.size() < numSamples)
    {
        scratchL.assign ((size_t) numSamples, 0.0f);
        scratchR.assign ((size_t) numSamples, 0.0f);
    }

    // Same growth guarantee for the 32 per-channel group buffers — numSamples
    // can exceed the maxBlockSize given to prepare() (host buffer-size change
    // without a fresh prepareToPlay, etc.), and fluid_synth_process() will
    // write numSamples frames into whatever pointers it's given regardless.
    for (auto& buf : groupBuffers)
        if ((int) buf.size() < numSamples)
            buf.assign ((size_t) numSamples, 0.0f);

#if XIVA_HAS_SFIZZ
    if (isSfzFile && sfizzSynth != nullptr)
    {
        // ── Flush pending ADSR changes via sfizz OSC messages ────────────────
        if (sfzAdsrDirty.exchange (false, std::memory_order_acquire))
            sendAdsrToSfizz();

        // ── Forward MIDI to sfizz ─────────────────────────────────────────────
        for (const auto meta : midiIn)
        {
            const auto msg = meta.getMessage();
            const int  ch  = msg.getChannel();   // 1-16

            if (msg.isNoteOn() || msg.isNoteOff())
                SF2_DBG (juce::String ("  [sfizz] msg: ch=") + juce::String (ch)
                    + " filterCh=" + juce::String (filterCh)
                    + " note=" + juce::String (msg.getNoteNumber())
                    + (msg.isNoteOn() ? " NOTE-ON" : " NOTE-OFF")
                    + ((filterCh != 0 && ch != filterCh) ? "  -> DROPPED (channel mismatch)" : "  -> forwarded to sfizz"));

            if (filterCh != 0 && ch != filterCh)
                continue;

            if (msg.isNoteOn())
            {
                // SFZ: no MIDI transpose — key zones are fixed, pitch is shifted audio-rate
                sfizz_send_note_on (sfizzSynth, meta.samplePosition,
                                    msg.getNoteNumber(), msg.getVelocity());
                // Drive the JUCE ADSR so it doesn't stay idle and multiply output by 0.
                // (juceAdsrNoteOn() is only called for UI-keyboard injections; external
                //  MIDI must trigger it here on the audio thread directly.)
                juceAdsr.noteOn();
                previewPositionSample.store (0, std::memory_order_relaxed);
                lastTriggeredNote.store (msg.getNoteNumber(), std::memory_order_relaxed);
            }
            else if (msg.isNoteOff())
            {
                sfizz_send_note_off (sfizzSynth, meta.samplePosition,
                                     msg.getNoteNumber(), msg.getVelocity());
                juceAdsr.noteOff();
            }
            else if (msg.isController())
            {
                sfizz_send_cc (sfizzSynth, meta.samplePosition,
                               msg.getControllerNumber(),
                               msg.getControllerValue());
            }
            else if (msg.isPitchWheel())
            {
                // sfizz expects -8192..+8191; JUCE provides 0..16383
                sfizz_send_pitch_wheel (sfizzSynth, meta.samplePosition,
                                        msg.getPitchWheelValue() - 8192);
            }
            else if (msg.isChannelPressure())
            {
                sfizz_send_channel_aftertouch (sfizzSynth, meta.samplePosition,
                                               msg.getChannelPressureValue());
            }
            else if (msg.isAftertouch())
            {
                sfizz_send_poly_aftertouch (sfizzSynth, meta.samplePosition,
                                            msg.getNoteNumber(),
                                            msg.getAfterTouchValue());
            }
            else if (msg.isAllNotesOff() || msg.isAllSoundOff())
            {
                sfizz_all_sound_off (sfizzSynth);
            }
        }

        // ── Render sfizz with optional audio-rate pitch shift ─────────────────
        // If pitch shift is active, sfizz renders into pitchBufL/R at a larger or
        // smaller block size, then pitchShiftBlock() resamples into scratchL/R at
        // numSamples via linear interpolation.  At 0 semitones we skip the extra
        // buffer entirely.
        //
        // Ratio = 2^(semi/12).  Pitch up (ratio>1) → sfizz renders MORE frames
        // which we compress into numSamples.  Pitch down → fewer frames stretched.
        const float pitchSemi  = pitchShift.load (std::memory_order_relaxed);
        const float pitchRatio = std::pow (2.0f, pitchSemi / 12.0f);
        const int   srcLen     = (pitchSemi == 0.0f)
                                 ? numSamples
                                 : juce::jmax (1, (int) std::roundf ((float) numSamples * pitchRatio));

        if (pitchSemi == 0.0f)
        {
            // Fast path — no pitch shift, render straight into scratch buffers
            std::fill (scratchL.begin(), scratchL.begin() + numSamples, 0.0f);
            std::fill (scratchR.begin(), scratchR.begin() + numSamples, 0.0f);

            float* sfzPlanes[2] = { scratchL.data(), scratchR.data() };
            sfizz_render_block (sfizzSynth, sfzPlanes, 2, numSamples);
        }
        else
        {
            // Grow pitch buffers if needed
            if ((int) pitchBufL.size() < srcLen)
            {
                pitchBufL.assign ((size_t) srcLen, 0.0f);
                pitchBufR.assign ((size_t) srcLen, 0.0f);
            }
            std::fill (pitchBufL.begin(), pitchBufL.begin() + srcLen, 0.0f);
            std::fill (pitchBufR.begin(), pitchBufR.begin() + srcLen, 0.0f);

            float* srcPlanes[2] = { pitchBufL.data(), pitchBufR.data() };
            sfizz_render_block (sfizzSynth, srcPlanes, 2, srcLen);

            std::fill (scratchL.begin(), scratchL.begin() + numSamples, 0.0f);
            std::fill (scratchR.begin(), scratchR.begin() + numSamples, 0.0f);

            pitchShiftBlock (pitchBufL.data(), scratchL.data(), srcLen, numSamples);
            pitchShiftBlock (pitchBufR.data(), scratchR.data(), srcLen, numSamples);
        }

        // Apply volume
        for (int i = 0; i < numSamples; ++i)
        {
            scratchL[(size_t) i] *= vol;
            scratchR[(size_t) i] *= vol;
        }

        // Apply post-processing reverb
        processPostReverb (scratchL.data(), scratchR.data(), numSamples);

        // ── Apply JUCE ADSR (Option B) ────────────────────────────────────────
        // Flush param changes first, then handle note-on/off atomics.
        if (juceAdsrParamsDirty.exchange (false, std::memory_order_acquire))
        {
            juceAdsrParams = { juceAdsrAttack .load (std::memory_order_relaxed),
                               juceAdsrDecay  .load (std::memory_order_relaxed),
                               juceAdsrSustain.load (std::memory_order_relaxed),
                               juceAdsrRelease.load (std::memory_order_relaxed) };
            juceAdsr.setParameters (juceAdsrParams);
        }
        if (juceAdsrNoteOnPending .exchange (false, std::memory_order_acquire))
        {
            juceAdsr.noteOn();
            previewPositionSample.store (0, std::memory_order_relaxed);
            const int n = pendingTriggeredNote.exchange (-1, std::memory_order_relaxed);
            if (n >= 0)
                lastTriggeredNote.store (n, std::memory_order_relaxed);
        }
        if (juceAdsrNoteOffPending.exchange (false, std::memory_order_acquire))
            juceAdsr.noteOff();

        {
            // Apply envelope to L and R using per-sample loop
            for (int i = 0; i < numSamples; ++i)
            {
                const float env = juceAdsr.getNextSample();
                scratchL[(size_t) i] *= env;
                scratchR[(size_t) i] *= env;
            }
        }
        juceAdsrActive.store (juceAdsr.isActive(), std::memory_order_relaxed);
        if (juceAdsr.isActive())
            previewPositionSample.fetch_add (numSamples, std::memory_order_relaxed);
        else
            previewPositionSample.store (0, std::memory_order_relaxed);

        // Mix into output
        for (int i = 0; i < numSamples; ++i)
        {
            outL[i] += scratchL[(size_t) i];
            outR[i] += scratchR[(size_t) i];
        }
        return;
    }
#endif

#if XIVA_HAS_FLUIDSYNTH
    if (synth == nullptr)
    {
        static bool loggedNullSynthOnce = false;
        if (! loggedNullSynthOnce)
        {
            loggedNullSynthOnce = true;
            SF2_DBG (juce::String::fromUTF8 ("process(): synth == nullptr — bailing out before any FluidSynth ")
                         "call. isSfzFile=" + juce::String ((int) isSfzFile)
                         + " loaded=" + juce::String ((int) loaded.load (std::memory_order_relaxed)));
        }
        return;
    }

    // Apply any pending preset assignments — multi-timbral first, then single-preset legacy.
    applyDirtyStrips();

    if (anyChannelDirty.load (std::memory_order_acquire))
        applyPendingChannelChanges();

    if (programChangePending.load (std::memory_order_acquire))
        applyProgramChange();

    // Unconditional per-block reapply. fluid_synth_set_gen() is a plain array
    // write with no allocation, so this is cheap enough to call every block
    // rather than tracking a dirty flag — which matters because
    // fluid_synth_program_select()/_program_change() (just above, and also
    // possible mid-block below on an incoming program-change message) both
    // reset a channel's generators back to the SoundFont's own defaults,
    // silently reverting the UI-driven envelope if not reapplied.
    juceAdsrParamsDirty.exchange (false, std::memory_order_acquire);   // clear; consumed here instead of the old post-mix block
    applyFluidAdsrFromUi();
    applyFluidFilterFromUi();
    applyFluidLfoFromUi();

    // ── Forward MIDI to FluidSynth ────────────────────────────────────────────
    // Multi-timbral mode: route each message to its own FluidSynth channel (0-based).
    // Channels 1 and 2 are reserved (Slicer / SFZ-Player respectively) and are
    // filtered out below before any note/CC/etc. processing occurs. Every other
    // channel (3-16) passes through so each sequencer track fires on the channel
    // its preset was assigned to via setPresetOnChannel().
    //
    // NOTE: the previous "ch-1 fan-out" behaviour (remapping ch-1 messages to
    // every channel in liveInputChannelMask) has been removed — it directly
    // contradicted the channel-1 reservation. liveMask is retained only for
    // debug logging below.

    const uint16_t liveMask = liveInputChannelMask.load (std::memory_order_relaxed);
    bool sf2DebugHadNoteOnThisBlock = false;   // TEMP diagnostic — see note below

    if (! midiIn.isEmpty())
        SF2_DBG ("process(): FluidSynth branch reached with " + juce::String (midiIn.getNumEvents())
            + " MIDI event(s) this block. loaded=" + juce::String ((int) loaded.load (std::memory_order_relaxed))
            + " sfontId=" + juce::String (sfontId)
            + " liveMask=0x" + juce::String::toHexString ((int) liveMask));

    // ── Segmented rendering (Phase 2: sample-accurate MIDI timing) ───────────
    // fluid_synth_process() has no notion of "apply this event at sample N
    // within the block" — timing has to be achieved by rendering in pieces,
    // advancing a cursor to each event's sample position before dispatching
    // it. See SF2_PLAYER_PHASE2_SAMPLE_ACCURATE_TIMING.md for the full design.
    //
    // fluid_synth_process ACCUMULATES — must zero before the first call.
    // Render now targets the 32 per-channel group buffers instead of
    // scratchL/R directly (real per-channel audio, not a summed pair) — all
    // 32 must be zeroed, not just 2.
    for (auto& buf : groupBuffers)
        std::fill (buf.begin(), buf.begin() + numSamples, 0.0f);

    int renderCursor  = 0;
    int lastProcessRc = 0;   // last segment's rc, kept only for the debug log below

    auto renderSegment = [&] (int uptoSample)
    {
        const int span = uptoSample - renderCursor;
        if (span <= 0)
            return;

#if XIVA_SF2_EXPERIMENTAL_MULTI_GROUP
        // EXPERIMENTAL — matches the audio-groups=16 load-time setting
        // above. All 32 group buffers now get real, distinct per-channel
        // audio (assuming FluidSynth's default channel%groups mapping),
        // so measureChannelPeaks()'s groupBuffers[2*ch]/[2*ch+1] reads
        // become meaningful for every channel, not just ch==0. UNTESTED —
        // see macro comment up top before enabling outside a debug run.
        //
        // Gated a second time at runtime by experimentalMultiGroupEnabled:
        // the CMake option makes this path exist in the binary at all, but
        // the synth actually loaded (see the load site below) only used
        // audio-groups=16 if the runtime toggle was ON at load time — read
        // it again here (rather than caching a decision) purely so the two
        // branches stay obviously symmetric; loaded is what actually
        // determines synth's layout, not this flag by itself.
        if (experimentalMultiGroupEnabled.load (std::memory_order_relaxed))
        {
            float* groupPtrs[32];
            for (int i = 0; i < 32; ++i)
                groupPtrs[i] = groupBuffers[(size_t) i].data() + renderCursor;

            lastProcessRc = fluid_synth_process (synth, span, 0, nullptr, 32, groupPtrs);
        }
        else
        {
            float* pair[2] = { groupBuffers[0].data() + renderCursor,
                                groupBuffers[1].data() + renderCursor };

            lastProcessRc = fluid_synth_process (synth, span, 0, nullptr, 2, pair);
        }
#else
        // nout=2 matches FluidSynth's default synth.audio-channels=1, the
        // same call shape the preview path already uses safely. All voices
        // across every channel mix down into this one pair; only
        // groupBuffers[0]/[1] are written, [2..31] are left at the zero-fill
        // from just above, so sumToMaster() below is unaffected.
        float* pair[2] = { groupBuffers[0].data() + renderCursor,
                            groupBuffers[1].data() + renderCursor };

        lastProcessRc = fluid_synth_process (synth, span, 0, nullptr, 2, pair);
#endif
        renderCursor = uptoSample;
    };

    for (const auto meta : midiIn)
    {
        const auto msg    = meta.getMessage();
        const int  midiCh = msg.getChannel();   // 1-16

        // Hard reservation boundary: MIDI channel 1 is owned by the Slicer and
        // channel 2 is owned by the SFZ-Player. The SF2/FluidSynth player must
        // never react to either channel, regardless of mask/UI state upstream.
        if (midiCh < 3 || midiCh > 16)
            continue;

        // Render up to this event's position BEFORE applying it, so FluidSynth
        // hears the event at the correct offset instead of at the top of the
        // block. Clamp defensively — a host may (rarely, due to rounding) hand
        // us an event timestamped at or past numSamples.
        renderSegment (juce::jlimit (0, numSamples, meta.samplePosition));

        // TEMP diagnostic: log every message unconditionally, before any
        // channel/velocity filtering, so we can catch cases where isNoteOn()
        // or the targetMask computation silently drops something.
        {
            const uint16_t previewTargetMask = (uint16_t) (1u << (midiCh - 1));
            SF2_DBG ("  msg: ch=" + juce::String (midiCh)
                + " desc=\"" + msg.getDescription() + "\""
                + " isNoteOn(false)=" + juce::String ((int) msg.isNoteOn (false))
                + " isNoteOn(true)=" + juce::String ((int) msg.isNoteOn (true))
                + " vel=" + juce::String (msg.getVelocity())
                + " targetMask=0x" + juce::String::toHexString ((int) previewTargetMask));
        }

        if (msg.isNoteOn())
        {
            sf2DebugHadNoteOnThisBlock = true;
            previewPositionSample.store (0, std::memory_order_relaxed);
            lastTriggeredNote.store (juce::jlimit (0, 127, msg.getNoteNumber() + trans),
                                     std::memory_order_relaxed);
            // FluidSynth shapes this voice's envelope itself now (see
            // applyFluidAdsrFromUi) — no shared envelope to drive here.
            // sf2ActiveNoteCount just tracks whether any note is currently
            // held, for the UI playhead (see field doc comment in the header).
            sf2ActiveNoteCount.fetch_add (1, std::memory_order_relaxed);
        }
        else if (msg.isNoteOff())
        {
            // Clamp at 0 defensively — a stray note-off with no matching
            // note-on (e.g. host transport jump) shouldn't go negative and
            // leave the playhead permanently "stuck active".
            int prev = sf2ActiveNoteCount.load (std::memory_order_relaxed);
            while (prev > 0 && ! sf2ActiveNoteCount.compare_exchange_weak (
                       prev, prev - 1, std::memory_order_relaxed))
            {}
        }

        // Determine the set of FluidSynth channels to address.
        // Channels 1 and 2 are filtered out above (reserved for Slicer / SFZ-Player),
        // so every message reaching this point targets its own channel directly —
        // no fan-out. (liveInputChannelMask-based ch-1 fan-out has been removed:
        // it directly contradicted the channel-1/2 reservation.)
        const uint16_t targetMask = (uint16_t) (1u << (midiCh - 1));

        for (int fch = 0; fch < 16; ++fch)
        {
            if (! (targetMask & (1u << fch))) continue;

            if (msg.isNoteOn())
            {
                const int note = juce::jlimit (0, 127, msg.getNoteNumber() + trans);
                const int rc = fluid_synth_noteon (synth, fch, note, msg.getVelocity());
                SF2_DBG ("noteOn: incomingCh=" + juce::String (midiCh)
                    + " fch=" + juce::String (fch)
                    + " note=" + juce::String (note)
                    + " vel=" + juce::String (msg.getVelocity())
                    + " targetMask=0x" + juce::String::toHexString ((int) targetMask)
                    + " liveMask=0x" + juce::String::toHexString ((int) liveMask)
                    + " fluid_synth_noteon rc=" + juce::String (rc)
                    + " (0=FLUID_OK, -1=FLUID_FAILED)");
            }
            else if (msg.isNoteOff())
            {
                const int note = juce::jlimit (0, 127, msg.getNoteNumber() + trans);
                fluid_synth_noteoff (synth, fch, note);
            }
            else if (msg.isController())
            {
                fluid_synth_cc (synth, fch,
                                msg.getControllerNumber(),
                                msg.getControllerValue());
            }
            else if (msg.isPitchWheel())
            {
                fluid_synth_pitch_bend (synth, fch, msg.getPitchWheelValue());
            }
            else if (msg.isChannelPressure())
            {
                fluid_synth_channel_pressure (synth, fch,
                                              msg.getChannelPressureValue());
            }
            else if (msg.isAftertouch())
            {
                fluid_synth_key_pressure (synth, fch,
                                          msg.getNoteNumber(),
                                          msg.getAfterTouchValue());
            }
            else if (msg.isProgramChange())
            {
                fluid_synth_program_change (synth, fch,
                                            msg.getProgramChangeNumber());
                // Program change resets this channel's generators to the
                // SoundFont's own defaults — reapply immediately so a
                // note-on later in this same block still gets the UI's
                // envelope/filter shape rather than the raw SoundFont one.
                applyFluidAdsrFromUi();
                applyFluidFilterFromUi();
                applyFluidLfoFromUi();
            }
            else if (msg.isAllNotesOff() || msg.isAllSoundOff())
            {
                fluid_synth_all_notes_off (synth, fch);
            }
        }

        // SysEx is not channel-specific — send once regardless of fan-out
        if (msg.isSysEx())
        {
            fluid_synth_sysex (synth,
                               reinterpret_cast<const char*> (msg.getSysExData()),
                               msg.getSysExDataSize(),
                               nullptr, nullptr, nullptr, 0);
        }
    }

    // ── Render FluidSynth (remainder) ─────────────────────────────────────────
    // Every event above already rendered its preceding segment via
    // renderSegment() at the correct sample offset; this call renders
    // whatever's left between the last event and the end of the block. With
    // an empty/all-filtered midiIn this is the only call made, and it renders
    // the full block in one go — same as the old single-call path.
    renderSegment (numSamples);

    // ── Scope B-Internal: per-channel mixing stage sums groups to master ─────
    // Same net effect as Scope A's inline sum (plugin output is still one
    // summed stereo pair — everything downstream of this point is unchanged),
    // but now goes through Sf2ChannelMixer, which is where a future
    // per-channel insert would plug in. No inserts are installed today, so
    // this is bit-identical to a plain sum.
    channelMixer.sumToMaster (groupBuffers, numSamples, scratchL.data(), scratchR.data());

    if (sf2DebugHadNoteOnThisBlock)
    {
        float peak = 0.0f;
        for (int i = 0; i < numSamples; ++i)
            peak = std::max (peak, std::abs (scratchL[(size_t) i]));
        SF2_DBG ("post-render (note-on this block): fluid_synth_process rc=" + juce::String (lastProcessRc)
            + " outputPeakL=" + juce::String (peak, 6)
            + " sfontId=" + juce::String (sfontId)
            + " gain=" + juce::String (fluid_synth_get_gain (synth), 3));
    }

    // Measure per-channel peaks from active voices before volume scaling
    measureChannelPeaks (numSamples);

    // Apply volume
    for (int i = 0; i < numSamples; ++i)
    {
        scratchL[(size_t) i] *= vol;
        scratchR[(size_t) i] *= vol;
    }

    // SF2 TWEAK — drive sits before the reverb, delay after it (SF2 bus only).
    applySf2Drive (scratchL.data(), scratchR.data(), numSamples);

    // Apply post-processing reverb
    processPostReverb (scratchL.data(), scratchR.data(), numSamples);

    applySf2Delay (scratchL.data(), scratchR.data(), numSamples);

    // ── Playhead tracking (replaces the old post-mix shared-envelope block) ──
    // FluidSynth has already shaped each voice's envelope internally via the
    // per-channel generators written above/in applyFluidAdsrFromUi() — no
    // post-mix gain stage needed here. Just advance the UI playhead position
    // while any note is held.
    //
    // fluid_synth_get_active_voice_count() is used here instead of
    // sf2ActiveNoteCount: the note-on/off counter alone hits 0 the instant the
    // *last note-off message* is seen, with no idea whether that voice is
    // still ringing out its release tail. fluid_synth_get_active_voice_count()
    // reports true voice lifetime — it stays > 0 for a voice that received a
    // note-off but hasn't finished its release (or is held by sustain/
    // sostenuto) — so the playhead now keeps animating through the tail,
    // matching the old juceAdsr.isActive()-driven behaviour exactly. Calling
    // it here, immediately after this block's render, satisfies FluidSynth's
    // documented requirement that the count be read synchronously with audio
    // synthesis for an accurate value. sf2ActiveNoteCount is retained (see its
    // doc comment) for other bookkeeping that only cares about note-on/off,
    // not full voice lifetime.
    if (fluid_synth_get_active_voice_count (synth) > 0)
        previewPositionSample.fetch_add (numSamples, std::memory_order_relaxed);
    else
        previewPositionSample.store (0, std::memory_order_relaxed);

    // Mix into output
    for (int i = 0; i < numSamples; ++i)
    {
        outL[i] += scratchL[(size_t) i];
        outR[i] += scratchR[(size_t) i];
    }
#else
    juce::ignoreUnused (midiIn, outL, outR, numSamples);
#endif
}

// ─────────────────────────────────────────────────────────────────────────────
//  measureChannelPeaks
//
//  Real per-channel peak metering. Each SF2 MIDI channel is rendered into its
//  own FluidSynth audio-group (synth.audio-groups=16, default channel%groups
//  mapping — a clean 1:1 with 16 channels), so groupBuffers[2*ch]/[2*ch+1]
//  are that channel's actual, already-panned L/R audio for this block. This
//  replaces the old voice-list-scanning proxy (peak_ch = max over active
//  voices on ch of velocity/127 * CC7_vol, with pan unmodelled / L≈R) with a
//  real max-abs-sample measurement, so pan (CC10) and reverb/chorus tails now
//  show up correctly per channel instead of being invisible or assumed L≈R.
//  A fast exponential decay is applied so the needle falls when voices stop —
//  same decay contract as before, so MixerPanel's meter drawing is unchanged.
// ─────────────────────────────────────────────────────────────────────────────
void SfzPlayer::measureChannelPeaks (int numSamples)
{
    if (synth == nullptr) return;

    static constexpr float kDecay = 0.85f;

    for (int ch = 0; ch < 16; ++ch)
    {
        const float* gl = groupBuffers[2 * ch].data();
        const float* gr = groupBuffers[2 * ch + 1].data();

        float pkL = 0.0f, pkR = 0.0f;
        for (int i = 0; i < numSamples; ++i)
        {
            pkL = std::max (pkL, std::abs (gl[i]));
            pkR = std::max (pkR, std::abs (gr[i]));
        }

        channelPeakL[ch].store (
            std::max (channelPeakL[ch].load (std::memory_order_relaxed) * kDecay, pkL),
            std::memory_order_relaxed);
        channelPeakR[ch].store (
            std::max (channelPeakR[ch].load (std::memory_order_relaxed) * kDecay, pkR),
            std::memory_order_relaxed);
    }
}

// ── ADSR unit conversion (seconds/percent UI values -> SF2 generator units) ──
//  FluidSynth/SoundFont generators use timecents for the time stages and
//  centibels of attenuation for sustain — not the seconds/percent the UI
//  works in, so every write needs converting.
//    time_sec = 2^(timecents/1200)  =>  timecents = 1200 * log2(time_sec)
//    FluidSynth's usable floor is -12000 timecents (~1 ms).
//    GEN_VOLENVSUSTAIN is attenuation in centibels: 0 = full level (0 dB),
//    1000 = silence (-100 dB) — inverse of the UI's 0-100% *level* meaning,
//    so it needs a sign flip as well as a unit conversion.
// ─────────────────────────────────────────────────────────────────────────────
namespace
{
    float secondsToTimecents (float sec) noexcept
    {
        sec = juce::jmax (0.001f, sec);   // avoid log2(0); ~1 ms floor
        return juce::jlimit (-12000.0f, 8000.0f, 1200.0f * std::log2 (sec));
    }

    float levelPercentToSustainCentibels (float pct) noexcept
    {
        pct = juce::jlimit (0.0f, 100.0f, pct);
        // 0% is the envelope floor (-100 dB); avoid log10(0) while preserving
        // the full UI range. Positive values map to attenuation in centibels.
        if (pct <= 0.0f)
            return 1000.0f;

        const float level = pct * 0.01f;
        return juce::jlimit (0.0f, 1000.0f, -200.0f * std::log10 (level));
    }
}

// ── Filter unit conversion (UI Hz/percent -> SF2 generator units) ────────────
//  GEN_FILTERFC is absolute cents referenced to 8.176 Hz (MIDI note 0):
//    hz = 8.176 * 2^(cents/1200)  =>  cents = 1200 * log2(hz / 8.176)
//  GEN_FILTERQ is resonance in centibels above the SoundFont spec's 0 dB
//  floor (no resonant peak); the spec's usable range runs 0-960 cB, but the
//  conversion here is bounded well short of that ceiling to keep the control
//  in a musically useful range rather than self-oscillating.
// ─────────────────────────────────────────────────────────────────────────────
namespace
{
    float hzToAbsoluteCents (float hz) noexcept
    {
        hz = juce::jmax (1.0f, hz);   // guard log2() against zero/negative input
        return juce::jlimit (1500.0f, 13500.0f, 1200.0f * std::log2 (hz / 8.176f));
    }

    float resonancePercentToCentibels (float pct) noexcept
    {
        const float p = juce::jlimit (0.0f, 100.0f, pct);
        return juce::jlimit (0.0f, 720.0f, p * 7.2f);   // 0-100% -> 0-720 cB (~0-72 dB)
    }
}

std::vector<SfzLayer> SfzPlayer::scanLayers (const juce::File& sfzFile, int* droppedCount)
{
    if (droppedCount != nullptr) *droppedCount = 0;
    if (! sfzFile.existsAsFile()) return {};
    return SfzLayerScanner::scan (sfzFile.loadFileAsString().toStdString(), droppedCount);
}

// ── applyFluidAdsrFromUi ──────────────────────────────────────────────────────
//  Applies the UI A/D/S/R values (juceAdsrAttack/Decay/Sustain/Release —
//  the same atomics the envelope graph reads) as per-channel generator values
//  on channels 2-15. NOTE: the public fluid_synth_set_gen() is additive (an
//  offset on top of the preset/zone envelope). FluidSynth has no public
//  absolute-override call (fluid_synth_set_gen2 does not exist in 2.6.1), so
//  true absolute override would need a different approach (e.g. modifying the
//  SoundFont preset zones or a custom modulator).
//  FluidSynth then shapes each voice independently, so releasing one note does
//  not fade other notes. Reapply after load/program changes and UI edits.
// ─────────────────────────────────────────────────────────────────────────────
void SfzPlayer::applyFluidAdsrFromUi()
{
#if XIVA_HAS_FLUIDSYNTH
    if (synth == nullptr) return;

    // Per-channel (= per-preset) envelope offsets, plus the global fine tune: both are plain
    // generator writes that a program change resets, so they are re-applied every block.
    const float fine = fineTune.load (std::memory_order_relaxed);
    for (int ch = 2; ch < 16; ++ch)
    {
        // The audition/preview channel (15) plays whichever preset is selected, so it mirrors the
        // envelope currently being edited; every other channel uses its own preset's values.
        const int src = (ch == 15) ? envChannel.load (std::memory_order_relaxed) : ch;
        const bool av = chAuthValid[src].load (std::memory_order_relaxed);
        // The user edits real values; FluidSynth only takes offsets, so send (wanted - authored).
        // Not edited (NaN) or authored values unknown -> 0 = the SoundFont plays as authored.
        auto offset = [this, src, av] (int k) -> float
        {
            float u = chEnv[src][k].load (std::memory_order_relaxed);
            if (std::isnan (u)) u = kEnvInit[k];   // untouched knob = init values (same as the other players)
            if (! av) return 0.0f;
            const float a = chAuth[src][k].load (std::memory_order_relaxed);
            if (k == 2)
            {
                auto cb = [] (float pct) { return -200.0f * std::log10 (juce::jlimit (0.01f, 100.0f, pct) * 0.01f); };
                return cb (u) - cb (a);                                        // centibels of attenuation
            }
            return 1200.0f * std::log2 (juce::jmax (0.001f, u) / juce::jmax (0.001f, a));   // timecents
        };
        fluid_synth_set_gen (synth, ch, GEN_VOLENVATTACK,  offset (0));
        fluid_synth_set_gen (synth, ch, GEN_VOLENVDECAY,   offset (1));
        fluid_synth_set_gen (synth, ch, GEN_VOLENVSUSTAIN, offset (2));
        fluid_synth_set_gen (synth, ch, GEN_VOLENVRELEASE, offset (3));
        fluid_synth_set_gen (synth, ch, GEN_FINETUNE,      fine);
    }
#endif
}

// ── applyFluidFilterFromUi ─────────────────────────────────────────────────────
//  Writes the current UI cutoff/resonance values (sf2FilterCutoffHz/
//  sf2FilterResonancePct — the same atomics the Column 2 FILTER tab reads/
//  writes) into FluidSynth's per-channel GEN_FILTERFC/GEN_FILTERQ generators
//  on channels 2-15 (0-based; channels 0/1 are reserved for the Slicer/
//  SFZ-Player and are never touched). Mirrors applyFluidAdsrFromUi() exactly:
//  called after load, after every program/preset change (both reset a
//  channel's generators back to the SoundFont's own defaults), and whenever
//  the UI values change.
// ─────────────────────────────────────────────────────────────────────────────
void SfzPlayer::applyFluidFilterFromUi()
{
#if XIVA_HAS_FLUIDSYNTH
    if (synth == nullptr) return;

    const float cutoffCents = hzToAbsoluteCents (sf2FilterCutoffHz.load (std::memory_order_relaxed));
    const float resCb       = resonancePercentToCentibels (sf2FilterResonancePct.load (std::memory_order_relaxed));

    // One-pole smoothing at block rate so knob moves don't zipper.
    if (! filterSmInit) { filterCutSm = cutoffCents; filterResSm = resCb; filterSmInit = true; }
    else
    {
        filterCutSm += (cutoffCents - filterCutSm) * 0.3f;
        filterResSm += (resCb       - filterResSm) * 0.3f;
        if (std::abs (cutoffCents - filterCutSm) < 1.0f) filterCutSm = cutoffCents;
        if (std::abs (resCb       - filterResSm) < 0.5f) filterResSm = resCb;
    }

    for (int ch = 2; ch < 16; ++ch)
    {
        fluid_synth_set_gen (synth, ch, GEN_FILTERFC, filterCutSm);
        fluid_synth_set_gen (synth, ch, GEN_FILTERQ,  filterResSm);
    }
#endif
}

// =============================================================================
//  Private helpers
// =============================================================================

void SfzPlayer::applyPendingLoad()
{
    auto* pkg = pendingLoad.exchange (nullptr, std::memory_order_acq_rel);
    if (pkg == nullptr)
        return;

    std::unique_ptr<PendingLoad> owner (pkg);

    // owner->file may be a private temp snapshot loadFile() made just for
    // this load (see PendingLoad::isTempCopy / loadFile()'s doc comment) —
    // schedule its deletion on the background pool once this function is
    // done with it, however it returns below. Deleting on loadPool rather
    // than right here keeps file-system I/O for the throwaway copy off the
    // audio thread, same reasoning as the snapshot copy itself.
    struct TempCopyCleanup
    {
        juce::ThreadPool* pool;
        juce::File        file;
        bool              active;
        ~TempCopyCleanup()
        {
            if (active && pool != nullptr)
                pool->addJob ([toDelete = file] { toDelete.deleteFile(); });
        }
    } tempCopyCleanup { loadPool, owner->file, owner->isTempCopy };

    // ── Tear down whatever is currently loaded ────────────────────────────────
    loaded.store (false, std::memory_order_release);
    activeFile = juce::File();
    isSfzFile  = false;

#if XIVA_HAS_FLUIDSYNTH
    if (synth != nullptr || settings != nullptr)
    {
        FLUIDSYNTH_LIFECYCLE_LOCK();
        if (synth != nullptr)
        {
            fluid_synth_all_notes_off (synth, 0);
            delete_fluid_synth    (synth);    synth    = nullptr;
        }
        if (settings != nullptr)
        {
            delete_fluid_settings (settings); settings = nullptr;
        }
    }
    sfontId = -1;
#endif

#if XIVA_HAS_SFIZZ
    if (sfizzSynth != nullptr)
    {
        sfizz_all_sound_off (sfizzSynth);
        sfizz_free (sfizzSynth);
        sfizzSynth = nullptr;
    }
#endif

    // Post an empty preset list so the UI clears.
    delete freshPresets.exchange (new std::vector<Sf2PresetInfo>(),
                                  std::memory_order_acq_rel);

    // Clear any stale per-channel preset assignments from a previous load.
    clearChannelPresets();

    if (owner->shouldUnload)
        return;

    const auto ext = owner->file.getFileExtension().toLowerCase();

    // ── SFZ path (sfizz) ─────────────────────────────────────────────────────
#if XIVA_HAS_SFIZZ
    if (ext == ".sfz")
    {
        isSfzFile  = true;
        sfizzSynth = sfizz_create_synth();
        sfizz_set_sample_rate       (sfizzSynth, (float) currentSR);
        sfizz_set_samples_per_block (sfizzSynth, currentBlock);

        if (! sfizz_load_file (sfizzSynth, owner->file.getFullPathName().toRawUTF8()))
        {
            sfizz_free (sfizzSynth);
            sfizzSynth = nullptr;
            isSfzFile  = false;
            return;
        }

        activeFile = owner->originalFile;
        loaded.store (true, std::memory_order_release);

        // Re-apply pan (sfizz responds to CC10)
        setPan (pan.load (std::memory_order_relaxed));

        // Post a single dummy preset entry so the UI shows "loaded"
        auto* list = new std::vector<Sf2PresetInfo>();
        list->push_back ({ 0, 0, owner->originalFile.getFileNameWithoutExtension() });
        delete freshPresets.exchange (list, std::memory_order_acq_rel);

        return;
    }
#endif

    // ── SF2 path (FluidSynth) ─────────────────────────────────────────────────
#if XIVA_HAS_FLUIDSYNTH
    {
        FLUIDSYNTH_LIFECYCLE_LOCK();

        settings = new_fluid_settings();

#if JUCE_DEBUG
        fluid_settings_setint (settings, "synth.verbose", 0);
#endif

#if XIVA_SF2_EXPERIMENTAL_MULTI_GROUP
        // EXPERIMENTAL — reverb/chorus held OFF deliberately, isolating
        // audio-groups as the only variable that changed vs. the known-good
        // nout=2 path below. If this crashes, the groups+effects interaction
        // theory is wrong and it's back to a debugger session per the note
        // below. If it loads clean, re-test with effects back on one at a
        // time before trusting it. UNTESTED — see macro comment up top.
        //
        // Now runtime-gated on top of the compile-time option: the CMake
        // flag compiles this path in, but it only actually fires when
        // experimentalMultiGroupEnabled was switched on before this load —
        // default is a normal audio-groups=1, reverb/chorus-on load, same
        // as a build compiled with the option off. Flipping the toggle
        // after a file is already loaded has no effect until the next load
        // (these fluid_settings_setint calls only run here, at construction).
        if (experimentalMultiGroupEnabled.load (std::memory_order_relaxed))
        {
            fluid_settings_setint (settings, "synth.reverb.active", 0);
            fluid_settings_setint (settings, "synth.chorus.active", 0);
            fluid_settings_setint (settings, "synth.audio-groups",  16);
        }
        else
        {
            fluid_settings_setint (settings, "synth.reverb.active", 1);
            fluid_settings_setint (settings, "synth.chorus.active", 1);
        }
#else
        fluid_settings_setint (settings, "synth.reverb.active", 1);
        fluid_settings_setint (settings, "synth.chorus.active", 1);
#endif

        // ── REVERTED (see crash dump analysis, Aug 11) ───────────────────────
        // Raising synth.audio-channels to 16 (to match the 32-wide groupSeg
        // render below) did fix the silence — fluid_synth_process() stopped
        // returning FLUID_FAILED — but introduced an immediate load-time
        // crash: 0xC0000005 write access violation at address 0x8 (a
        // near-null pointer write). FluidSynthGlobalLock.h already documents
        // an unresolved race between this synth's construction and
        // SoundFontLoader's throwaway preview synth's construction on a
        // separate thread, warning it can cause "silent heap corruption that
        // only crashes later, at an unrelated allocation/free" — exactly the
        // crash-on-clean-shutdown pattern every debug log showed even before
        // this change. Increasing audio-channels/audio-groups substantially
        // increases FluidSynth's internal per-instance allocations, which
        // plausibly shifted that same pre-existing corruption from "crashes
        // after shutdown" to "crashes on load" rather than introducing a new
        // bug of its own. Rather than keep chasing a moving heap-corruption
        // target, fall back to the plain 2-buffer render below (nout=2) —
        // the exact call pattern SoundFontLoader's preview path already uses
        // without crashing — routed into groupBuffers[0]/[1] so
        // Sf2ChannelMixer::sumToMaster() (which sums all 32 buffers; the
        // other 30 stay zeroed) still produces correct master output
        // untouched. Real per-channel metering (Scope B-Internal) is
        // temporarily lost as a result — channelPeakL/R will read 0 for
        // every channel except index 0 — and needs a separate, non-nout-
        // expansion approach later if it's wanted back.
        //
        // UPDATE (this pass): the audio-channels bump was never actually
        // needed for output routing — audio-channels affects MIDI-channel-
        // to-preset-bank handling, not which group a channel's audio lands
        // in. The XIVA_SF2_EXPERIMENTAL_MULTI_GROUP path above only
        // touches audio-groups, and holds reverb/chorus off, to test
        // whether the groups+active-effects combination (not the threading
        // race this comment originally suspected) was the actual trigger.
        // Still needs a debug/ASan run to confirm — do not trust this
        // comment as proof it's fixed.

        synth = new_fluid_synth (settings);
        fluid_synth_set_sample_rate (synth, (float) currentSR);
        fluid_synth_set_gain        (synth, 2.0f);

        sfontId = fluid_synth_sfload (synth,
                      owner->file.getFullPathName().toRawUTF8(), 1);

        {   // authored volume envelopes of every preset, for the real-unit envelope knobs
            auto m = sf2env::parse (owner->file);
            const juce::ScopedLock sl (authoredEnvLock);
            authoredEnvMap = std::move (m);
        }

        if (sfontId == FLUID_FAILED)
        {
            delete_fluid_synth    (synth);    synth    = nullptr;
            delete_fluid_settings (settings); settings = nullptr;
            return;
        }
    }

    activeFile = owner->originalFile;
    loaded.store (true, std::memory_order_release);

    // Re-apply user params that FluidSynth loses when synth is recreated.
    setPan      (pan.load      (std::memory_order_relaxed));
    setFineTune (fineTune.load (std::memory_order_relaxed));
    setReverb   (reverb.load   (std::memory_order_relaxed));
    setChorus   (chorus.load   (std::memory_order_relaxed));

    presetIndex.store (0, std::memory_order_relaxed);
    postPresetList();

    // ── SF2 loop points are extracted by SoundFontLoader via SHDR binary parse ──
    // (see SoundFontLoader.cpp: parseSf2LoopPoints)
    // SfzPlayer::setLoopPoints() is called from there after the render job
    // completes so Sf2WaveformLcd can display the loop overlay.
    // Reset them here so a reload of a non-looping SF2 clears old markers.
    sfzLoopStartSample.store (-1, std::memory_order_relaxed);
    sfzLoopEndSample  .store (-1, std::memory_order_relaxed);

    // Seed bank/program for the initial program change (preset 0).
    // We can't use cachedPresets here (audio thread), so read directly from FluidSynth.
    {
        fluid_sfont_t* sfont = fluid_synth_get_sfont_by_id (synth, sfontId);
        if (sfont != nullptr)
        {
            fluid_sfont_iteration_start (sfont);
            fluid_preset_t* first = fluid_sfont_iteration_next (sfont);
            if (first != nullptr)
            {
                pendingBank   .store (fluid_preset_get_banknum (first), std::memory_order_relaxed);
                pendingProgram.store (fluid_preset_get_num     (first), std::memory_order_relaxed);
            }
        }
    }

    // Assign first preset (bank 0, preset 0) to channel 0 as default.
    // The sequencer will call setPresetOnChannel() to populate other channels.
    applyPendingChannelChanges();  // all slots are -1 at this point; no-op but clears dirty flag
    setPresetByIndex (0);          // triggers applyProgramChange() on next process() tick

    // Apply the current UI ADSR values as FluidSynth's own per-voice envelope,
    // so loaded notes are shaped independently instead of via a shared post-mix
    // envelope (see applyFluidAdsrFromUi doc comment).
    applyFluidAdsrFromUi();

    // Same reasoning for the SF2 filter controls — a fresh synth/sfont load
    // starts every channel at the SoundFont's own filter defaults, so reapply
    // the UI-owned cutoff/resonance immediately (see applyFluidFilterFromUi
    // doc comment).
    applyFluidFilterFromUi();
    applyFluidLfoFromUi();

    // Switch to omni so all incoming MIDI reaches FluidSynth without needing
    // the host to route on a specific channel.  In VST3, processMidi() already
    // blocks the slicer/VoicePool when SF-Player mode is active, so omni is
    // safe in both standalone and plugin builds.
    midiChannel.store (0, std::memory_order_relaxed);

#else
    juce::ignoreUnused (owner);
#endif
}

void SfzPlayer::applyPendingChannelChanges()
{
    anyChannelDirty.store (false, std::memory_order_relaxed);

#if XIVA_HAS_FLUIDSYNTH
    if (synth == nullptr || sfontId == FLUID_FAILED)
        return;

    const int offset = fluid_synth_get_bank_offset (synth, sfontId);

    // Channels 0/1 (MIDI ch 1/2) are reserved for the Slicer/SFZ-Player.
    // setPresetOnChannel() already refuses to populate pendingChannelAssignment[0/1],
    // but starting this sweep at 2 keeps that invariant visible here too rather
    // than depending solely on the write-side guard.
    for (int ch = 2; ch < 16; ++ch)
    {
        const int packed = pendingChannelAssignment[ch].exchange (
                               -1, std::memory_order_acq_rel);

        if (packed == -1)
            continue;   // nothing pending on this channel

        const int bank   = (packed >> 16) & 0x7FFF;
        const int preset = packed & 0xFFFF;

        fluid_synth_program_select (synth, ch,
                                    static_cast<unsigned int> (sfontId),
                                    static_cast<unsigned int> (offset + bank),
                                    static_cast<unsigned int> (preset));
    }
#endif
}

void SfzPlayer::applyProgramChange()
{
    programChangePending.store (false, std::memory_order_release);

#if XIVA_HAS_FLUIDSYNTH
    if (synth == nullptr || sfontId == FLUID_FAILED)
        return;

    const int bank    = pendingBank   .load (std::memory_order_relaxed);
    const int program = pendingProgram.load (std::memory_order_relaxed);
    const int offset  = fluid_synth_get_bank_offset (synth, sfontId);

    fluid_synth_program_select (synth, 0, sfontId,
                                (unsigned int)(offset + bank),
                                (unsigned int) program);
#endif
}

void SfzPlayer::postPresetList()
{
#if XIVA_HAS_FLUIDSYNTH
    if (synth == nullptr || sfontId == FLUID_FAILED)
        return;

    fluid_sfont_t* sfont = fluid_synth_get_sfont_by_id (synth, sfontId);
    if (sfont == nullptr)
        return;

    auto* list = new std::vector<Sf2PresetInfo>();

    fluid_sfont_iteration_start (sfont);
    for (fluid_preset_t* p = fluid_sfont_iteration_next (sfont);
         p != nullptr;
         p = fluid_sfont_iteration_next (sfont))
    {
        Sf2PresetInfo info;
        info.bank   = fluid_preset_get_banknum (p);
        info.preset = fluid_preset_get_num     (p);
        info.name   = juce::String::fromUTF8   (fluid_preset_get_name (p));
        list->push_back (info);
    }

    // Discard any previous unread list and post the fresh one.
    delete freshPresets.exchange (list, std::memory_order_acq_rel);
#endif
}

// ── Pitch shift helper ────────────────────────────────────────────────────────

void SfzPlayer::pitchShiftBlock (const float* src, float* dst,
                                   int srcLen, int dstLen) noexcept
{
    // Linear interpolating resampler.
    // Maps dstLen output samples from srcLen input samples.
    // ratio = srcLen / dstLen:  >1 compresses (pitch up), <1 stretches (pitch down).
    //
    // For each output sample i, the corresponding source position is:
    //   srcPos = i * (srcLen - 1) / (dstLen - 1)
    // We split into integer index + fractional part and lerp.

    if (srcLen == 0 || dstLen == 0) return;

    if (srcLen == dstLen)
    {
        // Exact 1:1 — just copy
        for (int i = 0; i < dstLen; ++i)
            dst[i] = src[i];
        return;
    }

    const float step = (float)(srcLen - 1) / (float)(dstLen - 1);
    float pos = 0.0f;

    for (int i = 0; i < dstLen; ++i, pos += step)
    {
        const int   idx  = (int) pos;
        const float frac = pos - (float) idx;

        const int   idx1 = juce::jmin (idx,     srcLen - 1);
        const int   idx2 = juce::jmin (idx + 1, srcLen - 1);

        dst[i] = src[idx1] + frac * (src[idx2] - src[idx1]);
    }
}

bool SfzPlayer::getAuthoredEnv (int bank, int preset, sf2env::Authored& out) const
{
    const juce::ScopedLock sl (authoredEnvLock);
    const auto it = authoredEnvMap.find (sf2env::key (bank, preset));
    if (it == authoredEnvMap.end()) return false;
    out = it->second;
    return true;
}

void SfzPlayer::setChannelAuthored (int ch, const sf2env::Authored& a) noexcept
{
    if (ch < 0 || ch > 15) return;
    chAuth[ch][0].store (a.attackSec,  std::memory_order_relaxed);
    chAuth[ch][1].store (a.decaySec,   std::memory_order_relaxed);
    chAuth[ch][2].store (a.sustainPct, std::memory_order_relaxed);
    chAuth[ch][3].store (a.releaseSec, std::memory_order_relaxed);
    chAuthValid[ch].store (true, std::memory_order_relaxed);
}

void SfzPlayer::clearChannelEnv (int ch) noexcept
{
    if (ch < 0 || ch > 15) return;
    for (int k = 0; k < 4; ++k)
        chEnv[ch][k].store (std::numeric_limits<float>::quiet_NaN(), std::memory_order_relaxed);
}


// ── Project persistence: SF2 tweaks (LFO/chorus/delay/drive), filter, per-channel envelopes ──
void SfzPlayer::writeTweakState (juce::OutputStream& out) const
{
    out.writeInt (TweakEnvAttack);                       // number of plain tweak knobs stored
    for (int i = 0; i < TweakEnvAttack; ++i)
        out.writeFloat (getSf2Tweak (i));
    out.writeFloat (getSf2FilterCutoff());
    out.writeFloat (getSf2FilterResonance());
    for (int ch = 2; ch < 16; ++ch)
        for (int k = 0; k < 4; ++k)
            out.writeFloat (chEnv[ch][k].load (std::memory_order_relaxed));
}

void SfzPlayer::readTweakState (juce::InputStream& in)
{
    const int n = in.readInt();
    for (int i = 0; i < n; ++i)
    {
        const float v = in.readFloat();
        if (i < TweakEnvAttack && std::isfinite (v))
            setSf2Tweak (i, juce::jlimit (0.0f, 1.0f, v));
    }
    const float fc = in.readFloat(), fr = in.readFloat();
    if (std::isfinite (fc)) setSf2FilterCutoff (fc);
    if (std::isfinite (fr)) setSf2FilterResonance (fr);
    for (int ch = 2; ch < 16; ++ch)
        for (int k = 0; k < 4; ++k)
            chEnv[ch][k].store (in.readFloat(), std::memory_order_relaxed);   // NaN = not edited
}
