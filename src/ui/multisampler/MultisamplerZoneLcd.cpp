#include "MultisamplerZoneLcd.h"
#include "../SharpCorners.h"
#include "../XivaLookAndFeel.h"
#include "../UIHelpers.h"
#include "../ZoneEnvelopeRanges.h"
#include "../EnvelopeDisplay.h"
#include "../../MidiLearnManager.h"
#include <cmath>

namespace
{
    // Same "hold Shift to fine-tune" convention SliceControlBar's drag cells
    // already use elsewhere in the plugin — kept identical here rather than
    // inventing a second modifier for the same idea.
    constexpr float kFineModeScale = 0.15f;

    // Identical sweep to SliceControlBar's kKnobStart/kKnobEnd (1.25π..2.75π,
    // i.e. a 270° sweep starting at 7:30) — kept as the same literal values
    // rather than a shared header so this component still doesn't take a
    // dependency on SliceControlBar (see this file's header doc comment).
    constexpr float kKnobStart = juce::MathConstants<float>::pi * 1.25f;
    constexpr float kKnobEnd   = juce::MathConstants<float>::pi * 2.75f;

    // Envelope field -> EnvDisplay segment (-1 for every non-envelope field).
    int envSegmentForField (MultisamplerZoneField f) noexcept
    {
        switch (f)
        {
            case MultisamplerZoneField::attack:  return EnvDisplay::SegAttack;
            case MultisamplerZoneField::decay:   return EnvDisplay::SegDecay;
            case MultisamplerZoneField::sustain: return EnvDisplay::SegSustain;
            case MultisamplerZoneField::release: return EnvDisplay::SegRelease;
            default:                             return EnvDisplay::SegNone;
        }
    }
}

MultisamplerZoneLcd::MultisamplerZoneLcd()
{
    setInterceptsMouseClicks (true, true);

    // Always running, same as SliceControlBar's constructor — timerCallback()
    // below only actually repaints while something is armed, so this is
    // cheap the rest of the time.
    startTimerHz (30);
}

void MultisamplerZoneLcd::timerCallback()
{
    // Advance pulse at ~1.2 Hz (full cycle every ~0.85s) — identical rate to
    // SliceControlBar::timerCallback().
    pulsePhase += 1.0f / (30.0f / 1.2f);
    if (pulsePhase >= 1.0f) pulsePhase -= 1.0f;

    if (midiLearn != nullptr && midiLearn->isArmed())
        repaint();
}

// ── Display ──────────────────────────────────────────────────────────────

void MultisamplerZoneLcd::setZoneForDisplay (const SampleZone* zone, int displayIndex,
                                              bool isPreview, bool isAuditioning)
{
    if (zone == nullptr)
    {
        clearZone();
        return;
    }

    // Required snapshot copy — see this method's doc comment in the header.
    // Every field read here happens synchronously within this call; nothing
    // below retains `zone` itself.
    snapshot.valid          = true;
    snapshot.name           = (zone->name.isNotEmpty() || zone->sampleFile.getFileName().isNotEmpty())
                                   ? zone->displayName()
                                   : juce::String ("(no sample)");
    snapshot.displayIndex   = displayIndex;
    snapshot.lowKey         = zone->lowKey;
    snapshot.highKey        = zone->highKey;
    snapshot.rootKey        = zone->rootKey;
    snapshot.group          = zone->group;
    snapshot.outputBus      = zone->outputBus;
    snapshot.tuneCents      = zone->tuneCents;
    snapshot.pan            = zone->pan;
    snapshot.gainDb         = zone->gainDb;
    snapshot.attackSeconds  = zone->attackSeconds;
    snapshot.decaySeconds   = zone->decaySeconds;
    snapshot.sustainLevel   = zone->sustainLevel;
    snapshot.releaseSeconds = zone->releaseSeconds;
    snapshot.loopOn         = zone->loopMode != LoopMode::noLoop;
    snapshot.loopModeIdx    = (int) zone->loopMode;
    snapshot.lowVelocity    = zone->lowVelocity;
    snapshot.highVelocity   = zone->highVelocity;
    snapshot.filterCutoffHz = zone->filterCutoffHz;
    snapshot.filterResonance = zone->filterResonance;
    snapshot.eq1Freq = zone->eq1Freq;
    snapshot.eq1Gain = zone->eq1Gain;
    snapshot.eq1Bw   = zone->eq1Bw;
    snapshot.eq2Freq = zone->eq2Freq;
    snapshot.eq2Gain = zone->eq2Gain;
    snapshot.eq2Bw   = zone->eq2Bw;
    snapshot.eq3Freq = zone->eq3Freq;
    snapshot.eq3Gain = zone->eq3Gain;
    snapshot.eq3Bw   = zone->eq3Bw;
    snapshot.showInMixer    = zone->showInMixer;
    snapshot.envelopeOn     = zone->envelopeOn;
    snapshot.loopOnly       = zone->loopOnly;
    snapshot.reverse        = zone->reverse;
    snapshot.loopPingPong   = zone->loopPingPong;
    snapshot.loopCrossfade  = zone->loopCrossfade;
    {
        const double lo = (double) zone->loopWindowStart(), span = juce::jmax (1.0, (double) zone->loopWindowEnd() - lo);
        snapshot.loopStartPct = zone->loopStart >= 0 ? juce::jlimit (0.0f, 100.0f, (float) (100.0 * ((double) zone->loopStart - lo) / span)) : 0.0f;
        snapshot.loopEndPct   = zone->loopEnd   >  0 ? juce::jlimit (0.0f, 100.0f, (float) (100.0 * ((double) zone->loopEnd   - lo) / span)) : 100.0f;
    }
    snapshot.isPreview      = isPreview;
    snapshot.isAuditioning  = isAuditioning;

    repaint();
}

void MultisamplerZoneLcd::clearZone()
{
    snapshot = Snapshot{};
    repaint();
}

juce::String MultisamplerZoneLcd::getZoneTitleText() const
{
    if (! snapshot.valid)
        return {};

    return "ZONE " + juce::String (snapshot.displayIndex + 1) + "   " + snapshot.name;
}

void MultisamplerZoneLcd::setEditable (bool shouldEdit)
{
    if (editable == shouldEdit) return;
    editable = shouldEdit;
    repaint();
}

void MultisamplerZoneLcd::setOutputBusVisible (bool shouldShow)
{
    if (outputBusVisible == shouldShow) return;
    outputBusVisible = shouldShow;
    repaint();
}

// ── Field metadata ───────────────────────────────────────────────────────

juce::String MultisamplerZoneLcd::labelFor (MultisamplerZoneField field) const
{
    switch (field)
    {
        case MultisamplerZoneField::lowKey:      return "LO";
        case MultisamplerZoneField::highKey:     return "HI";
        case MultisamplerZoneField::rootKey:     return "ROOT";
        case MultisamplerZoneField::group:       return "GROUP";
        case MultisamplerZoneField::tune:        return "TUNE";
        case MultisamplerZoneField::pan:         return "PAN";
        case MultisamplerZoneField::gain:        return "VOL";
        case MultisamplerZoneField::loopEnabled: return "LOOP";
        case MultisamplerZoneField::attack:      return "ATTACK";
        case MultisamplerZoneField::decay:       return "DECAY";
        case MultisamplerZoneField::sustain:     return "SUSTAIN";
        case MultisamplerZoneField::release:     return "RELEASE";
        case MultisamplerZoneField::cutoff:      return "CUTOFF";
        case MultisamplerZoneField::resonance:   return "RES";
        case MultisamplerZoneField::outputBus:   return "OUT";
        case MultisamplerZoneField::showInMixer: return "MIX";
        case MultisamplerZoneField::envelopeOn:  return "ADSR";
        case MultisamplerZoneField::loopOnly:    return "L.ONLY";
        case MultisamplerZoneField::reverse:     return "REVERSE";
        case MultisamplerZoneField::loopPingPong: return "P-PONG";
        case MultisamplerZoneField::loopXfade:   return "XFADE";
        case MultisamplerZoneField::loopStartPos: return "L.START";
        case MultisamplerZoneField::loopEndPos:   return "L.END";
        case MultisamplerZoneField::eq1Freq:     return "FREQ 1";
        case MultisamplerZoneField::eq1Gain:     return "GAIN 1";
        case MultisamplerZoneField::eq1Bw:       return "BW 1";
        case MultisamplerZoneField::eq2Freq:     return "FREQ 2";
        case MultisamplerZoneField::eq2Gain:     return "GAIN 2";
        case MultisamplerZoneField::eq2Bw:       return "BW 2";
        case MultisamplerZoneField::eq3Freq:     return "FREQ 3";
        case MultisamplerZoneField::eq3Gain:     return "GAIN 3";
        case MultisamplerZoneField::eq3Bw:       return "BW 3";
        case MultisamplerZoneField::lowVelocity:  return "V LO";
        case MultisamplerZoneField::highVelocity: return "V HI";
        case MultisamplerZoneField::loopAuto:     return "A.LOOP";
        case MultisamplerZoneField::kCount:      break;   // sentinel, never a real field
    }
    return {};
}

float MultisamplerZoneLcd::getFieldValue (MultisamplerZoneField field) const
{
    switch (field)
    {
        case MultisamplerZoneField::lowKey:      return (float) snapshot.lowKey;
        case MultisamplerZoneField::highKey:     return (float) snapshot.highKey;
        case MultisamplerZoneField::rootKey:     return (float) snapshot.rootKey;
        case MultisamplerZoneField::group:       return (float) snapshot.group;
        case MultisamplerZoneField::tune:        return snapshot.tuneCents;
        case MultisamplerZoneField::pan:         return snapshot.pan;
        case MultisamplerZoneField::gain:        return snapshot.gainDb;
        case MultisamplerZoneField::loopEnabled: return (float) snapshot.loopModeIdx;
        case MultisamplerZoneField::attack:      return snapshot.attackSeconds;
        case MultisamplerZoneField::decay:       return snapshot.decaySeconds;
        case MultisamplerZoneField::sustain:     return snapshot.sustainLevel;
        case MultisamplerZoneField::release:     return snapshot.releaseSeconds;
        case MultisamplerZoneField::cutoff:      return snapshot.filterCutoffHz;
        case MultisamplerZoneField::resonance:   return snapshot.filterResonance;
        case MultisamplerZoneField::outputBus:   return (float) snapshot.outputBus;
        case MultisamplerZoneField::showInMixer: return snapshot.showInMixer ? 1.0f : 0.0f;
        case MultisamplerZoneField::envelopeOn:  return snapshot.envelopeOn ? 1.0f : 0.0f;
        case MultisamplerZoneField::loopOnly:    return snapshot.loopOnly ? 1.0f : 0.0f;
        case MultisamplerZoneField::reverse:     return snapshot.reverse ? 1.0f : 0.0f;
        case MultisamplerZoneField::loopPingPong: return snapshot.loopPingPong ? 1.0f : 0.0f;
        case MultisamplerZoneField::loopXfade:   return snapshot.loopCrossfade;
        case MultisamplerZoneField::loopStartPos: return snapshot.loopStartPct;
        case MultisamplerZoneField::loopEndPos:   return snapshot.loopEndPct;
        case MultisamplerZoneField::eq1Freq:     return snapshot.eq1Freq;
        case MultisamplerZoneField::eq1Gain:     return snapshot.eq1Gain;
        case MultisamplerZoneField::eq1Bw:       return snapshot.eq1Bw;
        case MultisamplerZoneField::eq2Freq:     return snapshot.eq2Freq;
        case MultisamplerZoneField::eq2Gain:     return snapshot.eq2Gain;
        case MultisamplerZoneField::eq2Bw:       return snapshot.eq2Bw;
        case MultisamplerZoneField::eq3Freq:     return snapshot.eq3Freq;
        case MultisamplerZoneField::eq3Gain:     return snapshot.eq3Gain;
        case MultisamplerZoneField::eq3Bw:       return snapshot.eq3Bw;
        case MultisamplerZoneField::lowVelocity:  return (float) snapshot.lowVelocity;
        case MultisamplerZoneField::highVelocity: return (float) snapshot.highVelocity;
        case MultisamplerZoneField::loopAuto:     return 0.0f;
        case MultisamplerZoneField::kCount:      break;   // sentinel, never a real field
    }
    return 0.0f;
}

// Native value → 0-1 for the knob arc — see this method's doc comment in
// the header for where each range comes from.
float MultisamplerZoneLcd::normForField (MultisamplerZoneField field) const
{
    const float v = getFieldValue (field);
    switch (field)
    {
        case MultisamplerZoneField::lowKey:
        case MultisamplerZoneField::highKey:
        case MultisamplerZoneField::rootKey: return juce::jlimit (0.0f, 1.0f, v / 127.0f);
        case MultisamplerZoneField::group:   return juce::jlimit (0.0f, 1.0f, v / 32.0f);
        case MultisamplerZoneField::tune:    return juce::jlimit (0.0f, 1.0f, (v + 1200.0f) / 2400.0f);
        case MultisamplerZoneField::pan:     return juce::jlimit (0.0f, 1.0f, (v + 1.0f) * 0.5f);
        // Matches SliceControlBar::toNorm's FieldVolume mapping (-100..+24dB)
        // so a gain knob sweeps the same visual arc everywhere in the app.
        case MultisamplerZoneField::gain:    return juce::jlimit (0.0f, 1.0f, (v + 60.0f) / 72.0f);
        case MultisamplerZoneField::attack:  return ZoneEnv::timeToKnob (v, ZoneEnv::kMaxAttackSec);
        case MultisamplerZoneField::decay:   return ZoneEnv::timeToKnob (v, ZoneEnv::kMaxDecaySec);
        case MultisamplerZoneField::sustain: return juce::jlimit (0.0f, 1.0f, v);
        // Inverted on purpose: release is measured from the right edge in the envelope graph,
        // so 0 s = knob hard right = node hard right; more release turns the knob left.
        case MultisamplerZoneField::release: return 1.0f - ZoneEnv::timeToKnob (v, ZoneEnv::kMaxReleaseSec);
        case MultisamplerZoneField::cutoff:
            return juce::jlimit (0.0f, 1.0f,
                (std::log2 (juce::jmax (20.0f, v)) - std::log2 (20.0f))
                    / (std::log2 (20000.0f) - std::log2 (20.0f)));
        case MultisamplerZoneField::resonance: return juce::jlimit (0.0f, 1.0f, v);
        case MultisamplerZoneField::loopEnabled: return v; // unused — LOOP draws as a toggle, not a knob
        // 0-15 range matches SampleZone::outputBus's own documented range
        // (0 = Main, 1-15 = Aux).
        case MultisamplerZoneField::outputBus: return juce::jlimit (0.0f, 1.0f, v / 15.0f);
        case MultisamplerZoneField::showInMixer: return v; // unused — MIX draws as a toggle, not a knob
        case MultisamplerZoneField::envelopeOn:  return v; // toggle
        case MultisamplerZoneField::loopOnly:
        case MultisamplerZoneField::reverse:
        case MultisamplerZoneField::loopPingPong: return v; // toggle
        case MultisamplerZoneField::loopXfade:   return juce::jlimit (0.0f, 1.0f, v / 0.5f);
        case MultisamplerZoneField::loopStartPos:
        case MultisamplerZoneField::loopEndPos:  return juce::jlimit (0.0f, 1.0f, v / 100.0f);
        // Per-zone EQ — freq bands use the same log-frequency mapping as
        // `cutoff` above (each over its own documented range from
        // SampleZone.h); gain/bandwidth are linear over their documented
        // ranges, same idea as `tune`/`pan` above.
        case MultisamplerZoneField::eq1Freq:
            return juce::jlimit (0.0f, 1.0f,
                (std::log2 (juce::jmax (20.0f, v)) - std::log2 (20.0f))
                    / (std::log2 (1000.0f) - std::log2 (20.0f)));
        case MultisamplerZoneField::eq2Freq:
            return juce::jlimit (0.0f, 1.0f,
                (std::log2 (juce::jmax (100.0f, v)) - std::log2 (100.0f))
                    / (std::log2 (10000.0f) - std::log2 (100.0f)));
        case MultisamplerZoneField::eq3Freq:
            return juce::jlimit (0.0f, 1.0f,
                (std::log2 (juce::jmax (1000.0f, v)) - std::log2 (1000.0f))
                    / (std::log2 (20000.0f) - std::log2 (1000.0f)));
        case MultisamplerZoneField::eq1Gain:
        case MultisamplerZoneField::eq2Gain:
        case MultisamplerZoneField::eq3Gain:
            return juce::jlimit (0.0f, 1.0f, (v + 12.0f) / 24.0f);
        case MultisamplerZoneField::eq1Bw:
        case MultisamplerZoneField::eq2Bw:
        case MultisamplerZoneField::eq3Bw:
            return juce::jlimit (0.0f, 1.0f, (v - 0.1f) / 3.9f);
        case MultisamplerZoneField::lowVelocity:
        case MultisamplerZoneField::highVelocity: return juce::jlimit (0.0f, 1.0f, (v - 1.0f) / 126.0f);
        case MultisamplerZoneField::loopAuto:     return 0.0f;
        case MultisamplerZoneField::kCount:
            break;   // sentinel, never a real field
    }
    return 0.5f;
}

// Algebraic inverse of normForField() above, case for case — kept as its own
// function (not a "pass a flag to invert" branch bolted onto normForField)
// since normForField needs an instance (getFieldValue()) and this doesn't;
// see its doc comment in the header for why that split matters for
// MultisamplerEditor::applyMidiLearnCc()'s absolute-CC case.
float MultisamplerZoneLcd::nativeFromNorm (MultisamplerZoneField field, float norm) noexcept
{
    norm = juce::jlimit (0.0f, 1.0f, norm);
    switch (field)
    {
        case MultisamplerZoneField::lowKey:
        case MultisamplerZoneField::highKey:
        case MultisamplerZoneField::rootKey:   return norm * 127.0f;
        case MultisamplerZoneField::group:     return norm * 32.0f;
        case MultisamplerZoneField::tune:      return norm * 2400.0f - 1200.0f;
        case MultisamplerZoneField::pan:       return norm * 2.0f - 1.0f;
        case MultisamplerZoneField::gain:      return norm * 72.0f - 60.0f;
        case MultisamplerZoneField::attack:    return ZoneEnv::knobToTime (norm, ZoneEnv::kMaxAttackSec);
        case MultisamplerZoneField::decay:     return ZoneEnv::knobToTime (norm, ZoneEnv::kMaxDecaySec);
        case MultisamplerZoneField::sustain:   return norm;
        case MultisamplerZoneField::release:   return ZoneEnv::knobToTime (1.0f - norm, ZoneEnv::kMaxReleaseSec);   // inverted - see normForField
        case MultisamplerZoneField::cutoff:
            return std::exp2 (std::log2 (20.0f) + norm * (std::log2 (20000.0f) - std::log2 (20.0f)));
        case MultisamplerZoneField::resonance: return norm;
        // Toggles — never reach this path; MultisamplerEditor::
        // applyMidiLearnCc() handles loopEnabled/showInMixer itself before
        // calling here. Returned as a harmless passthrough, not asserted,
        // in case a future caller queries them for some other reason.
        case MultisamplerZoneField::loopEnabled:   return norm;
        case MultisamplerZoneField::outputBus:     return norm * 15.0f;
        case MultisamplerZoneField::showInMixer:   return norm;
        case MultisamplerZoneField::envelopeOn:    return norm;
        case MultisamplerZoneField::loopOnly:
        case MultisamplerZoneField::reverse:
        case MultisamplerZoneField::loopPingPong:  return norm;
        case MultisamplerZoneField::loopXfade:     return norm * 0.5f;
        case MultisamplerZoneField::loopStartPos:
        case MultisamplerZoneField::loopEndPos:    return norm * 100.0f;
        case MultisamplerZoneField::eq1Freq:
            return std::exp2 (std::log2 (20.0f) + norm * (std::log2 (1000.0f) - std::log2 (20.0f)));
        case MultisamplerZoneField::eq2Freq:
            return std::exp2 (std::log2 (100.0f) + norm * (std::log2 (10000.0f) - std::log2 (100.0f)));
        case MultisamplerZoneField::eq3Freq:
            return std::exp2 (std::log2 (1000.0f) + norm * (std::log2 (20000.0f) - std::log2 (1000.0f)));
        case MultisamplerZoneField::eq1Gain:
        case MultisamplerZoneField::eq2Gain:
        case MultisamplerZoneField::eq3Gain:
            return norm * 24.0f - 12.0f;
        case MultisamplerZoneField::eq1Bw:
        case MultisamplerZoneField::eq2Bw:
        case MultisamplerZoneField::eq3Bw:
            return norm * 3.9f + 0.1f;
        case MultisamplerZoneField::lowVelocity:
        case MultisamplerZoneField::highVelocity: return 1.0f + norm * 126.0f;
        case MultisamplerZoneField::loopAuto:     return 0.0f;
        case MultisamplerZoneField::kCount: break;   // sentinel, never a real field
    }
    return norm;
}

// Double-click reset targets — matches the model's own struct defaults in
// SampleZone.h so "reset" means "back to what a freshly added zone would
// have", not an arbitrary editor-chosen number.
float MultisamplerZoneLcd::defaultValueFor (MultisamplerZoneField field) const
{
    switch (field)
    {
        case MultisamplerZoneField::lowKey:      return 0.0f;
        case MultisamplerZoneField::highKey:     return 127.0f;
        case MultisamplerZoneField::rootKey:     return 60.0f;
        case MultisamplerZoneField::group:       return 0.0f;
        case MultisamplerZoneField::tune:        return 0.0f;
        case MultisamplerZoneField::pan:         return 0.0f;
        case MultisamplerZoneField::gain:        return 0.0f;
        case MultisamplerZoneField::loopEnabled: return 0.0f;
        case MultisamplerZoneField::attack:      return 0.0f;
        case MultisamplerZoneField::decay:       return 0.0f;
        case MultisamplerZoneField::sustain:     return 1.0f;
        case MultisamplerZoneField::release:     return 0.005f;
        case MultisamplerZoneField::cutoff:      return 20000.0f;
        case MultisamplerZoneField::resonance:   return 0.0f;
        case MultisamplerZoneField::outputBus:   return 0.0f;   // Main
        case MultisamplerZoneField::showInMixer: return 0.0f;   // hidden
        case MultisamplerZoneField::envelopeOn:  return 1.0f;   // on
        case MultisamplerZoneField::loopOnly:
        case MultisamplerZoneField::reverse:
        case MultisamplerZoneField::loopPingPong: return 0.0f;
        case MultisamplerZoneField::loopXfade:   return 0.0f;
        case MultisamplerZoneField::loopStartPos: return 0.0f;
        case MultisamplerZoneField::loopEndPos:   return 100.0f;
        case MultisamplerZoneField::eq1Freq:     return 100.0f;
        case MultisamplerZoneField::eq1Gain:     return 0.0f;
        case MultisamplerZoneField::eq1Bw:       return 1.0f;
        case MultisamplerZoneField::eq2Freq:     return 1000.0f;
        case MultisamplerZoneField::eq2Gain:     return 0.0f;
        case MultisamplerZoneField::eq2Bw:       return 1.0f;
        case MultisamplerZoneField::eq3Freq:     return 8000.0f;
        case MultisamplerZoneField::eq3Gain:     return 0.0f;
        case MultisamplerZoneField::eq3Bw:       return 1.0f;
        case MultisamplerZoneField::lowVelocity:  return 1.0f;
        case MultisamplerZoneField::highVelocity: return 127.0f;
        case MultisamplerZoneField::loopAuto:     return 0.0f;
        case MultisamplerZoneField::kCount:      break;   // sentinel, never a real field
    }
    return 0.0f;
}

// Native units moved per pixel of vertical drag — same scale-per-field idea
// SliceControlBar::mouseDrag already used for the old SCB zone cells (see
// its ZonePan/ZoneVolume/etc. branches), carried over so drag feel doesn't
// change for anyone used to the old bar.
float MultisamplerZoneLcd::dragScaleFor (MultisamplerZoneField field, bool fineMode) noexcept
{
    float scale = 1.0f;
    switch (field)
    {
        case MultisamplerZoneField::lowKey:
        case MultisamplerZoneField::highKey:
        case MultisamplerZoneField::rootKey:     scale = 1.0f;   break;
        case MultisamplerZoneField::group:       scale = 1.0f;   break;
        case MultisamplerZoneField::tune:        scale = 1.0f;   break;
        case MultisamplerZoneField::pan:         scale = 0.01f;  break;
        case MultisamplerZoneField::gain:        scale = 0.5f;   break;
        case MultisamplerZoneField::attack:      scale = ZoneEnv::kAttackDragStep;  break;
        case MultisamplerZoneField::decay:       scale = ZoneEnv::kDecayDragStep;   break;
        case MultisamplerZoneField::sustain:     scale = 0.01f;  break;
        case MultisamplerZoneField::release:     scale = -ZoneEnv::kReleaseDragStep; break;   // inverted: drag up (clockwise) = shorter release
        case MultisamplerZoneField::cutoff:      scale = 50.0f;  break;
        case MultisamplerZoneField::resonance:   scale = 0.01f;  break;
        case MultisamplerZoneField::loopEnabled: scale = 0.0f;   break; // toggle, not a drag
        case MultisamplerZoneField::outputBus:   scale = 0.25f;  break; // ~4px per bus step
        case MultisamplerZoneField::showInMixer: scale = 0.0f;   break; // toggle, not a drag
        case MultisamplerZoneField::envelopeOn:  scale = 0.0f;   break; // toggle
        case MultisamplerZoneField::loopOnly:
        case MultisamplerZoneField::reverse:
        case MultisamplerZoneField::loopPingPong: scale = 0.0f;  break; // toggle
        case MultisamplerZoneField::loopXfade:   scale = 0.002f; break; // 2 ms per px
        case MultisamplerZoneField::loopStartPos:
        case MultisamplerZoneField::loopEndPos:  scale = 0.25f;  break; // 0.25 % per px
        // Scaled to each field's own documented range (see SampleZone.h) —
        // roughly the same "full sweep over ~150-400px" feel as cutoff/pan
        // above, proportioned to how wide each range is.
        case MultisamplerZoneField::eq1Freq:     scale = 5.0f;   break; // 20..1000 Hz
        case MultisamplerZoneField::eq2Freq:     scale = 25.0f;  break; // 100..10000 Hz
        case MultisamplerZoneField::eq3Freq:     scale = 50.0f;  break; // 1000..20000 Hz
        case MultisamplerZoneField::eq1Gain:
        case MultisamplerZoneField::eq2Gain:
        case MultisamplerZoneField::eq3Gain:     scale = 0.2f;   break; // -24..+24 dB
        case MultisamplerZoneField::eq1Bw:
        case MultisamplerZoneField::eq2Bw:
        case MultisamplerZoneField::eq3Bw:       scale = 0.03f;  break; // 0.1..4.0 octaves
        case MultisamplerZoneField::lowVelocity:
        case MultisamplerZoneField::highVelocity: scale = 0.5f;  break; // ~2px per velocity step
        case MultisamplerZoneField::loopAuto:     scale = 0.0f;  break; // momentary button
        case MultisamplerZoneField::kCount:      break;   // sentinel, never a real field
    }
    return fineMode ? scale * kFineModeScale : scale;
}

juce::String MultisamplerZoneLcd::formatFieldValue (MultisamplerZoneField field) const
{
    const auto note = [] (int n) { return UIHelpers::midiNoteToName (juce::jlimit (0, 127, n)); };
    switch (field)
    {
        case MultisamplerZoneField::lowKey:    return note (snapshot.lowKey);
        case MultisamplerZoneField::highKey:   return note (snapshot.highKey);
        case MultisamplerZoneField::rootKey:   return note (snapshot.rootKey);
        case MultisamplerZoneField::group:     return juce::String (snapshot.group);
        case MultisamplerZoneField::tune:
        {
            const int cents = juce::roundToInt (snapshot.tuneCents);
            return (cents >= 0 ? "+" : "") + juce::String (cents) + "ct";
        }
        case MultisamplerZoneField::pan:
            if (snapshot.pan == 0.0f) return "C";
            return (snapshot.pan < 0.0f ? "L" : "R") + juce::String (juce::roundToInt (std::abs (snapshot.pan) * 100.0f));
        case MultisamplerZoneField::gain:      return juce::String (snapshot.gainDb, 1) + "dB";
        case MultisamplerZoneField::loopEnabled:
            switch (snapshot.loopModeIdx)
            {
                case 1:  return "1-SHOT";
                case 2:  return "LOOP";
                case 3:  return "SUSTAIN";
                default: return "OFF";
            }
        case MultisamplerZoneField::attack:    return EnvDisplay::formatTime (snapshot.attackSeconds);
        case MultisamplerZoneField::decay:     return EnvDisplay::formatTime (snapshot.decaySeconds);
        case MultisamplerZoneField::sustain:   return juce::String (juce::roundToInt (snapshot.sustainLevel * 100.0f)) + "%";
        case MultisamplerZoneField::release:   return EnvDisplay::formatTime (snapshot.releaseSeconds);
        case MultisamplerZoneField::cutoff:
            return snapshot.filterCutoffHz >= 1000.0f
                       ? juce::String (snapshot.filterCutoffHz / 1000.0f, 1) + "kHz"
                       : juce::String (snapshot.filterCutoffHz, 0) + "Hz";
        case MultisamplerZoneField::resonance: return juce::String (snapshot.filterResonance, 2);
        case MultisamplerZoneField::outputBus:
            return snapshot.outputBus == 0 ? juce::String ("MAIN")
                                            : "AUX " + juce::String (snapshot.outputBus);
        case MultisamplerZoneField::showInMixer: // A zone routed to an Aux bus always gets a mixer row, whatever this pin says.
            return snapshot.showInMixer ? "SHOWN" : (snapshot.outputBus > 0 ? "AUTO" : "HIDDEN");
        case MultisamplerZoneField::envelopeOn: return snapshot.envelopeOn ? "ON" : "OFF";
        case MultisamplerZoneField::loopOnly:   return snapshot.loopOnly ? "ON" : "OFF";
        case MultisamplerZoneField::reverse:    return snapshot.reverse ? "ON" : "OFF";
        case MultisamplerZoneField::loopPingPong: return snapshot.loopPingPong ? "ON" : "OFF";
        case MultisamplerZoneField::loopXfade:  return EnvDisplay::formatTime (snapshot.loopCrossfade);
        case MultisamplerZoneField::loopStartPos: return juce::String (snapshot.loopStartPct, 1) + "%";
        case MultisamplerZoneField::loopEndPos:   return juce::String (snapshot.loopEndPct, 1) + "%";
        case MultisamplerZoneField::eq1Freq:
            return snapshot.eq1Freq >= 1000.0f
                       ? juce::String (snapshot.eq1Freq / 1000.0f, 1) + "kHz"
                       : juce::String (snapshot.eq1Freq, 0) + "Hz";
        case MultisamplerZoneField::eq2Freq:
            return snapshot.eq2Freq >= 1000.0f
                       ? juce::String (snapshot.eq2Freq / 1000.0f, 1) + "kHz"
                       : juce::String (snapshot.eq2Freq, 0) + "Hz";
        case MultisamplerZoneField::eq3Freq:
            return snapshot.eq3Freq >= 1000.0f
                       ? juce::String (snapshot.eq3Freq / 1000.0f, 1) + "kHz"
                       : juce::String (snapshot.eq3Freq, 0) + "Hz";
        case MultisamplerZoneField::eq1Gain:
            return (snapshot.eq1Gain >= 0.0f ? "+" : "") + juce::String (snapshot.eq1Gain, 1) + "dB";
        case MultisamplerZoneField::eq2Gain:
            return (snapshot.eq2Gain >= 0.0f ? "+" : "") + juce::String (snapshot.eq2Gain, 1) + "dB";
        case MultisamplerZoneField::eq3Gain:
            return (snapshot.eq3Gain >= 0.0f ? "+" : "") + juce::String (snapshot.eq3Gain, 1) + "dB";
        case MultisamplerZoneField::eq1Bw: return juce::String (snapshot.eq1Bw, 2);
        case MultisamplerZoneField::eq2Bw: return juce::String (snapshot.eq2Bw, 2);
        case MultisamplerZoneField::eq3Bw: return juce::String (snapshot.eq3Bw, 2);
        case MultisamplerZoneField::lowVelocity:  return juce::String (snapshot.lowVelocity);
        case MultisamplerZoneField::highVelocity: return juce::String (snapshot.highVelocity);
        case MultisamplerZoneField::loopAuto:     return "RUN";
        case MultisamplerZoneField::kCount: break;   // sentinel, never a real field
    }
    return {};
}

// ── Layout / paint ───────────────────────────────────────────────────────

void MultisamplerZoneLcd::resized()
{
    // Cell rects are (re)built in paint() against the current bounds, same
    // pattern SliceControlBar uses for its own ParamCell/SfzZoneCell hit
    // areas — resized() only needs to trigger a repaint.
    repaint();
}

void MultisamplerZoneLcd::paint (juce::Graphics& g)
{
    const auto& theme = getTheme();
    auto bounds = getLocalBounds();

    g.setColour (theme.darkBar.darker (0.15f));
    xivaSharp::fill (g, bounds.toFloat(), 4.0f);
    g.setColour (theme.separator);
    xivaSharp::draw (g, bounds.toFloat().reduced (0.5f), 4.0f, 1.0f);

    cells.clear();

    if (! snapshot.valid)
    {
        g.setColour (theme.foreground.withAlpha (0.55f));
        g.setFont (XivaLookAndFeel::makeFont (12.0f * uiScale, false));
        g.drawText ("NO ZONE SELECTED", bounds, juce::Justification::centred);
        return;
    }

    auto content = bounds.reduced (8, 4);

    // Title row (name/index, PREVIEW/AUDITIONING badge) no longer drawn
    // here — it moved out to MultisamplerEditor's header toolbar
    // (zoneTagLabel/zoneBadgeLabel, kept in sync from getZoneTitleText()/
    // isShowingPreview()/isShowingAuditioning() via refreshZoneLcdDisplay()).
    // All of `content` now goes straight to the knob grid.

    // One strip of titled modules, left to right:
    //   KEY RANGE | TUNE / LEVEL | ENVELOPE | FILTER | PLAYBACK | EQUALIZER
    // Every knob cell has the same fixed width (shrunk uniformly only if the
    // strip would overflow), laid out vertically: label, knob, value. The
    // EQUALIZER module holds the three bands as divided sub-groups.
    const float sc = uiScale;
    const int kModGap  = juce::roundToInt (10.0f * sc);
    const int modPadX  = juce::roundToInt (8.0f * sc);
    const int groupGap = modPadX;
    const int titleH   = juce::roundToInt (15.0f * sc);
    const int padBot   = juce::roundToInt (4.0f * sc);

    using Fields = std::vector<MultisamplerZoneField>;
    struct Module { const char* title; std::vector<Fields> groups; int leadCells = 0; };

    std::vector<Module> modules;
    auto addModule = [&] (const char* title, std::vector<Fields> groups)
    {
        modules.push_back ({ title, std::move (groups) });
    };

    // OUT is only meaningful when something downstream can actually honour
    // an AUX 1-15 choice - see setOutputBusVisible()'s doc comment in the
    // header for why the standalone build can't.
    Fields playback { MultisamplerZoneField::loopEnabled, MultisamplerZoneField::reverse };
    if (snapshot.loopModeIdx >= 2)   // LOOP / SUSTAIN: loop-point knobs
    {
        playback.push_back (MultisamplerZoneField::loopStartPos);
        playback.push_back (MultisamplerZoneField::loopEndPos);
        playback.push_back (MultisamplerZoneField::loopOnly);
        playback.push_back (MultisamplerZoneField::loopPingPong);
        playback.push_back (MultisamplerZoneField::loopAuto);
    }
    if (outputBusVisible)
        playback.push_back (MultisamplerZoneField::outputBus);
    playback.push_back (MultisamplerZoneField::loopXfade);
    playback.push_back (MultisamplerZoneField::showInMixer);

    addModule ("KEY / VELOCITY", { Fields { MultisamplerZoneField::lowKey, MultisamplerZoneField::highKey,
                                            MultisamplerZoneField::rootKey },
                                   Fields { MultisamplerZoneField::lowVelocity, MultisamplerZoneField::highVelocity } });
    addModule ("TUNE / LEVEL", { Fields { MultisamplerZoneField::tune, MultisamplerZoneField::pan,
                                          MultisamplerZoneField::gain } });
    addModule ("ENVELOPE",     { Fields { MultisamplerZoneField::attack, MultisamplerZoneField::decay,
                                          MultisamplerZoneField::sustain, MultisamplerZoneField::release,
                                          MultisamplerZoneField::envelopeOn } });
    modules.back().leadCells = 2;   // ENVELOPE: live ADSR curve, two cells wide, ahead of the knobs
    addModule ("FILTER",       { Fields { MultisamplerZoneField::cutoff, MultisamplerZoneField::resonance } });
    addModule ("PLAYBACK",     { playback });
    addModule ("EQUALIZER",    { Fields { MultisamplerZoneField::eq1Freq, MultisamplerZoneField::eq1Gain,
                                          MultisamplerZoneField::eq1Bw },
                                 Fields { MultisamplerZoneField::eq2Freq, MultisamplerZoneField::eq2Gain,
                                          MultisamplerZoneField::eq2Bw },
                                 Fields { MultisamplerZoneField::eq3Freq, MultisamplerZoneField::eq3Gain,
                                          MultisamplerZoneField::eq3Bw } });

    auto moduleWidth = [&] (const Module& m, int cw)
    {
        int n = 0;
        for (const auto& gr : m.groups)
            n += (int) gr.size();
        return 2 * modPadX + (n + m.leadCells) * cw + ((int) m.groups.size() - 1) * groupGap;
    };
    // Two rows so the strip fits the panel (a single row needed ~1390 px). Row 1: KEY RANGE,
    // TUNE / LEVEL, FILTER, PLAYBACK. Row 2: ENVELOPE, EQUALIZER. All cells share one width.
    const std::vector<std::vector<size_t>> rows { { 0, 1, 3, 4 }, { 2, 5 } };
    const int rowGap = juce::roundToInt (4.0f * sc);
    const int rowH   = (content.getHeight() - rowGap) / 2;

    auto rowFixedWidth = [&] (const std::vector<size_t>& row, int cw)
    {
        int t = ((int) row.size() - 1) * kModGap;
        for (auto mi : row)
            t += moduleWidth (modules[mi], cw);
        return t;
    };
    auto rowCells = [&] (const std::vector<size_t>& row)
    {
        int n = 0;
        for (auto mi : row)
        {
            n += modules[mi].leadCells;
            for (const auto& gr : modules[mi].groups)
                n += (int) gr.size();
        }
        return n;
    };

    // Cells share all the width left after module padding/gaps in the tightest row, down to a floor.
    const int minCellW = juce::roundToInt (48.0f * sc);
    int cellW = 1 << 20;
    for (const auto& row : rows)
        cellW = juce::jmin (cellW, (content.getWidth() - rowFixedWidth (row, 0)) / juce::jmax (1, rowCells (row)));
    cellW = juce::jmax (minCellW, cellW);

    for (size_t ri = 0; ri < rows.size(); ++ri)
    {
    const auto& row = rows[ri];
    const int rowY = content.getY() + (int) ri * (rowH + rowGap);
    // Rounding leftover goes to the last module so the right edge lines up with the panel.
    const int leftover = juce::jmax (0, content.getWidth() - rowFixedWidth (row, cellW));

    int x = content.getX();
    for (auto mi : row)
    {
        const auto& m = modules[mi];
        const bool isLast = (mi == row.back());
        const int w = moduleWidth (m, cellW) + (isLast ? leftover : 0);
        const juce::Rectangle<int> mb (x, rowY, w, rowH);

        g.setColour (theme.darkBar.brighter (0.06f));
        xivaSharp::fill (g, mb.toFloat(), 4.0f);
        g.setColour (theme.separator);
        xivaSharp::draw (g, mb.toFloat().reduced (0.5f), 4.0f, 1.0f);

        // Title: small accent tick + bold caps.
        const float tickH = 10.0f * sc;
        g.setColour (theme.accent);
        xivaSharp::fill (g, (float) (mb.getX() + modPadX),
                                (float) mb.getY() + 3.0f + ((float) titleH - 3.0f - tickH) * 0.5f,
                                3.0f, tickH, 1.5f);
        g.setFont (XivaLookAndFeel::makeFont (11.0f * sc, true));
        g.drawText (m.title, mb.getX() + modPadX + juce::roundToInt (8.0f * sc), mb.getY() + 3,
                    juce::jmax (0, w - 2 * modPadX - juce::roundToInt (8.0f * sc)), titleH - 3,
                    juce::Justification::centredLeft);

        const int cellsY = mb.getY() + titleH;
        const int cellsH = mb.getHeight() - titleH - padBot;
        int cx = mb.getX() + modPadX;

        if (m.leadCells > 0)
        {
            const int leadW = m.leadCells * cellW;
            const EnvDisplay::CurveParams cp { snapshot.attackSeconds, snapshot.decaySeconds,
                                               snapshot.sustainLevel, snapshot.releaseSeconds,
                                               ZoneEnv::kMaxAttackSec, ZoneEnv::kMaxDecaySec,
                                               ZoneEnv::kMaxReleaseSec };
            const int hl = haveActiveDrag ? envSegmentForField (activeField) : (int) EnvDisplay::SegNone;
            const bool envDim = ! snapshot.envelopeOn;
            if (envDim) g.beginTransparencyLayer (0.28f);
            EnvDisplay::drawCurve (g,
                                   juce::Rectangle<float> ((float) cx, (float) cellsY + 2.0f * sc,
                                                           (float) leadW - 6.0f * sc, (float) cellsH - 2.0f * sc),
                                   cp, hl, true, sc,
                                   theme.darkBar.darker (0.15f), theme.separator);
            if (envDim) g.endTransparencyLayer();
            cx += leadW;
        }

        for (size_t gi = 0; gi < m.groups.size(); ++gi)
        {
            const auto& group = m.groups[gi];
            const int groupW = (int) group.size() * cellW;

            if (gi > 0)
            {
                g.setColour (theme.separator);
                g.drawVerticalLine (cx - groupGap / 2, (float) (cellsY + 2), (float) (cellsY + cellsH - 2));
            }

            if (m.groups.size() > 1)
            {
                g.setColour (theme.foreground.withAlpha (0.4f));
                g.setFont (XivaLookAndFeel::makeFont (9.5f * sc, false));
                g.drawText ("BAND " + juce::String ((int) gi + 1), cx, mb.getY() + 3, groupW, titleH - 3,
                            juce::Justification::centredRight);
            }

            for (auto f : group)
            {
                const juce::Rectangle<int> cellBounds (cx, cellsY, cellW, cellsH);
                cells.push_back ({ cellBounds, f });
                drawCell (g, cellBounds, f);
                cx += cellW;
            }
            cx += groupGap;
        }

        x += w + kModGap;
    }
    }   // rows
}

static bool isEnvelopeKnob (MultisamplerZoneField f)
{
    return f == MultisamplerZoneField::attack || f == MultisamplerZoneField::decay
        || f == MultisamplerZoneField::sustain || f == MultisamplerZoneField::release;
}

void MultisamplerZoneLcd::drawCell (juce::Graphics& g, juce::Rectangle<int> bounds, MultisamplerZoneField field)
{
    // cells.back() at this point is exactly this cell (paint()'s layoutRow()
    // pushes it just before calling drawCell()) — used to resolve this
    // cell's own index for the hover/drag comparisons below.
    const int idx = (int) cells.size() - 1;

    // midiLearn is null until MultisamplerEditor calls setMidiLearnManager()
    // (see that method's doc comment); until then armed/mapped are both
    // false and this whole block is a no-op.
    const int  slot   = midiLearn != nullptr ? midiLearnSlotFor (field) : -1;
    const bool mapped = midiLearn != nullptr && midiLearn->isMapped (slot);
    const bool armed   = midiLearn != nullptr && midiLearn->getArmedSlot() == slot;

    // ── Pulsating arm-highlight frame ──────────────────────────────────────
    // Drawn first, as a background wash + border across the whole cell,
    // before the knob/toggle content on top of it — identical treatment to
    // SliceControlBar::drawKnobCell's armed block (same alpha ranges, same
    // sine-driven stroke width, same flat square-cornered rect rather than
    // rounded), just expressed against this cell's Rectangle instead of raw
    // x/y/cellW/cellH.
    if (armed)
    {
        const float pulse = 0.5f + 0.5f * std::sin (pulsePhase * juce::MathConstants<float>::twoPi);
        auto fb = bounds.toFloat();
        g.setColour (getTheme().accent.withAlpha (0.08f + 0.10f * pulse));
        g.fillRect (fb);
        g.setColour (getTheme().accent.withAlpha (0.55f + 0.45f * pulse));
        g.drawRect (fb.reduced (0.5f), 1.0f + 1.0f * pulse);
    }

    const bool dimCell = ! snapshot.envelopeOn && isEnvelopeKnob (field);
    if (dimCell) g.beginTransparencyLayer (0.28f);

    if (isNoteDropdownField (field))
        drawDropdownField (g, bounds, field, idx);
    else if (field == MultisamplerZoneField::loopEnabled)
        drawLoopToggleCell (g, bounds, idx);
    else if (field == MultisamplerZoneField::showInMixer)
        drawMixerToggleCell (g, bounds, idx);
    else if (field == MultisamplerZoneField::envelopeOn)
        drawEnvToggleCell (g, bounds, idx);
    else if (field == MultisamplerZoneField::loopOnly)
        drawTogglePill (g, bounds, field, snapshot.loopOnly, idx);
    else if (field == MultisamplerZoneField::loopAuto)
        drawTogglePill (g, bounds, field, false, idx);
    else if (field == MultisamplerZoneField::reverse)
        drawTogglePill (g, bounds, field, snapshot.reverse, idx);
    else if (field == MultisamplerZoneField::loopPingPong)
        drawTogglePill (g, bounds, field, snapshot.loopPingPong, idx);
    else
        drawKnobField (g, bounds, field, idx);

    if (dimCell) g.endTransparencyLayer();

    // ── MIDI Learn CC label overlay ──────────────────────────────────────
    // Drawn one level up, after the dispatch above, rather than threaded
    // into drawKnobField/drawLoopToggleCell/drawMixerToggleCell individually
    // — every field type gets it uniformly from one place. Text matches
    // SliceControlBar's convention exactly: "ARM" while armed, the mapped
    // CC's label text otherwise.
    if (mapped || armed)
    {
        g.setFont (XivaLookAndFeel::makeMonoFont (8.0f * uiScale));
        g.setColour (armed ? getTheme().accent
                            : getTheme().foreground.withAlpha (0.6f));
        g.drawText (armed ? juce::String ("ARM") : midiLearn->getLabelText (slot),
                    bounds.removeFromTop (juce::roundToInt (10.0f * uiScale))
                          .reduced (juce::roundToInt (2.0f * uiScale), 0),
                    juce::Justification::topRight);
    }
}

// =============================================================================
// drawKnobArc — small rotary arc. Same shape as SliceControlBar::drawKnob:
// thin arc track, single accent fill arc, plain indicator line, flat centre
// dot — no gradient, no rounded rect, no glow. Deliberately doesn't take
// SliceControlBar::drawKnob's locked/armed/mapped/tintOverride params —
// none of those concepts exist for a multisampler zone field.
// =============================================================================
void MultisamplerZoneLcd::drawKnobArc (juce::Graphics& g, int cx, int cy, int r,
                                        float normVal, bool hovered, bool dragging, juce::Colour tint) const
{
    const auto& theme = getTheme();

    // Hover ring: same radius offset (r+3.5) and stroke (1.2f) as
    // SliceControlBar::drawKnob's hover ring — was r+3.0, close enough to
    // pass at a glance but visibly a different ring size next to an actual
    // SCB knob at the same radius.
    if (hovered && ! dragging)
    {
        const float fr2 = (float) r + 3.5f;
        g.setColour (theme.accent.withAlpha (0.18f));
        g.drawEllipse ((float) cx - fr2, (float) cy - fr2, fr2 * 2.0f, fr2 * 2.0f, 1.2f);
    }

    const float angle = kKnobStart + normVal * (kKnobEnd - kKnobStart);
    const float fcx = (float) cx, fcy = (float) cy, fr = (float) r;

    juce::Path track;
    track.addCentredArc (fcx, fcy, fr, fr, 0.0f, kKnobStart, kKnobEnd, true);
    g.setColour (theme.darkBar.brighter (0.22f));
    g.strokePath (track, juce::PathStrokeType (1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    // Resting/editable alpha (0.55) matches SliceControlBar::drawKnob's own
    // default arcCol for an unarmed/unmapped/unlocked knob
    // (base.withAlpha(0.55f)) — was 0.7f, visibly brighter than the same
    // knob drawn on the SCB even at identical radius and normVal. Disabled
    // (not editable) keeps the same proportional dimming it had before
    // relative to the corrected resting value.
    // Envelope knobs pass their ADSR colour (same lime/yellow/ice/orange as the
    // Slicer's ADSR knobs); everything else keeps the theme accent.
    const juce::Colour base = tint.isTransparent() ? theme.accent : tint;
    const float restAlpha   = tint.isTransparent() ? 0.55f : 0.85f;
    const juce::Colour arcCol = dragging ? base
                                          : editable ? base.withAlpha (restAlpha)
                                                     : base.withAlpha (0.32f);

    juce::Path arc;
    arc.addCentredArc (fcx, fcy, fr, fr, 0.0f, kKnobStart, angle, true);
    g.setColour (arcCol);
    // Stroke width matches SliceControlBar::drawKnob's arc (2.2f) — was 2.0f.
    g.strokePath (arc, juce::PathStrokeType (2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    const float lineAngle = angle - juce::MathConstants<float>::halfPi;
    const float lineR = fr - 2.5f;
    g.setColour (arcCol.brighter (0.15f));
    g.drawLine (fcx, fcy, fcx + lineR * std::cos (lineAngle), fcy + lineR * std::sin (lineAngle), 1.5f);

    // Centre dot alpha matches SliceControlBar::drawKnob's default (unlocked)
    // dot (foreground.withAlpha(0.25f)) — was 0.35f for the editable case.
    g.setColour (theme.foreground.withAlpha (editable ? 0.25f : 0.15f));
    g.fillEllipse (fcx - 2.0f, fcy - 2.0f, 4.0f, 4.0f);
}

// Draws `text` centred in `area`; shrinks the font (down to 70%) when the text would not fit,
// so a wide label is never clipped/ellipsised off-centre relative to its knob.
static void drawFittedCentred (juce::Graphics& g, const juce::String& text, juce::Rectangle<int> area)
{
    auto f = g.getCurrentFont();
    const float avail = (float) area.getWidth() - 2.0f;
    juce::GlyphArrangement ga;
    ga.addLineOfText (f, text, 0.0f, 0.0f);
    const float w = ga.getBoundingBox (0, -1, true).getWidth();
    if (w > avail && w > 0.0f)
        f.setHeight (juce::jmax (f.getHeight() * 0.7f, f.getHeight() * avail / w));
    g.setFont (f);
    g.drawText (text, area.toFloat(), juce::Justification::centred, false);
}

// =============================================================================
// drawKnobField - vertical knob cell: LABEL on top, rotary knob in the middle,
// VALUE underneath, all centred in the cell. (MIDI Learn pulse/lock-icon
// machinery from SliceControlBar::drawKnobCell doesn't apply here.)
// =============================================================================
void MultisamplerZoneLcd::drawKnobField (juce::Graphics& g, juce::Rectangle<int> bounds,
                                          MultisamplerZoneField field, int cellIdx)
{
    const auto& theme = getTheme();
    auto r = bounds.reduced (1, 0);

    const bool hoveredNow  = editable && (cellIdx == hoveredCellIdx);
    const bool draggingNow = haveActiveDrag && activeField == field;

    const int labelH = juce::roundToInt (16.0f * uiScale);
    const int valueH = juce::roundToInt (14.0f * uiScale);
    auto labelRow = r.removeFromTop (labelH);
    auto valueRow = r.removeFromBottom (valueH);

    // Knob radius: nominal kKnobR * scale, but never larger than what the
    // remaining middle band can hold (leaves room for the 3.5px hover ring).
    const int knobR = juce::jmin (juce::roundToInt ((float) kKnobR * uiScale),
                                  juce::jmax (4, r.getHeight() / 2 - 4));

    // Envelope fields: ADSR-coloured arc + label, bigger label/value.
    const int envSeg = envSegmentForField (field);
    const juce::Colour tint = envSeg >= 0 ? EnvDisplay::colourForSegment (envSeg) : juce::Colour();

    drawKnobArc (g, r.getCentreX(), r.getCentreY(), knobR, normForField (field), hoveredNow, draggingNow, tint);

    if (envSeg >= 0)
    {
        g.setColour (editable ? tint.brighter (0.25f) : tint.withAlpha (0.4f));
        g.setFont (XivaLookAndFeel::makeFont (12.5f * uiScale, true));
    }
    else
    {
        g.setColour (editable ? theme.foreground.withAlpha (0.95f) : theme.foreground.withAlpha (0.35f));
        g.setFont (XivaLookAndFeel::makeFont (12.0f * uiScale, true));
    }
    drawFittedCentred (g, labelFor (field), labelRow);

    g.setColour (editable ? theme.foreground.withAlpha (envSeg >= 0 ? 0.95f : 0.88f) : theme.foreground.withAlpha (0.4f));
    g.setFont (XivaLookAndFeel::makeMonoFont ((envSeg >= 0 ? 12.0f : 11.5f) * uiScale, true));
    drawFittedCentred (g, formatFieldValue (field), valueRow);
}

// =============================================================================
// Key-range fields (LO / HI / ROOT) are note pickers, not continuous values -
// drawn as a dropdown box (note name + chevron) and edited through a popup
// menu of notes grouped by octave.
// =============================================================================
bool MultisamplerZoneLcd::isNoteDropdownField (MultisamplerZoneField field) noexcept
{
    return field == MultisamplerZoneField::lowKey
        || field == MultisamplerZoneField::highKey
        || field == MultisamplerZoneField::rootKey;
}

void MultisamplerZoneLcd::drawDropdownField (juce::Graphics& g, juce::Rectangle<int> bounds,
                                              MultisamplerZoneField field, int cellIdx)
{
    const auto& theme = getTheme();
    auto r = bounds.reduced (1, 0);

    const bool hoveredNow = editable && (cellIdx == hoveredCellIdx);

    const int labelH = juce::roundToInt (16.0f * uiScale);
    auto labelRow = r.removeFromTop (labelH);

    g.setColour (editable ? theme.foreground.withAlpha (0.95f) : theme.foreground.withAlpha (0.35f));
    g.setFont (XivaLookAndFeel::makeFont (12.0f * uiScale, true));
    drawFittedCentred (g, labelFor (field), labelRow);

    const int boxH = juce::jmin (r.getHeight() - 4, juce::roundToInt (26.0f * uiScale));
    const int boxW = juce::jmin (r.getWidth() - 8, juce::roundToInt (64.0f * uiScale));
    const auto box = juce::Rectangle<int> (boxW, boxH).withCentre (r.getCentre()).toFloat();

    g.setColour (theme.darkBar.brighter (hoveredNow ? 0.28f : 0.14f));
    xivaSharp::fill (g, box, 4.0f);
    g.setColour (hoveredNow ? theme.accent : theme.separator);
    xivaSharp::draw (g, box.reduced (0.5f), 4.0f, 1.0f);

    // Note name (left of centre) + chevron on the right edge.
    const float chevW = 14.0f * uiScale;
    g.setColour (editable ? theme.foreground.withAlpha (0.9f) : theme.foreground.withAlpha (0.4f));
    g.setFont (XivaLookAndFeel::makeMonoFont (11.5f * uiScale, true));
    g.drawText (formatFieldValue (field),
                box.withTrimmedRight (chevW).toNearestInt(), juce::Justification::centred);

    juce::Path chevron;
    const float cx = box.getRight() - chevW * 0.55f;
    const float cy = box.getCentreY();
    const float cw = 3.5f * uiScale;
    chevron.startNewSubPath (cx - cw, cy - cw * 0.5f);
    chevron.lineTo          (cx,      cy + cw * 0.5f);
    chevron.lineTo          (cx + cw, cy - cw * 0.5f);
    g.setColour (theme.accent.withAlpha (editable ? 0.9f : 0.4f));
    g.strokePath (chevron, juce::PathStrokeType (1.4f));
}

void MultisamplerZoneLcd::showNoteMenu (MultisamplerZoneField field, juce::Rectangle<int> cellBounds)
{
    const int current = juce::roundToInt (getFieldValue (field));

    juce::PopupMenu menu;
    // Notes 0..127 (C-2..G8 in this app's naming), one submenu per octave.
    for (int octaveStart = 0; octaveStart <= 127; octaveStart += 12)
    {
        juce::PopupMenu sub;
        bool hasCurrent = false;
        for (int n = octaveStart; n < octaveStart + 12 && n <= 127; ++n)
        {
            const bool isCur = (n == current);
            hasCurrent = hasCurrent || isCur;
            sub.addItem (n + 1, UIHelpers::midiNoteToName (n), true, isCur);
        }
        const juce::String title = UIHelpers::midiNoteToName (octaveStart) + " - "
                                 + UIHelpers::midiNoteToName (juce::jmin (127, octaveStart + 11));
        menu.addSubMenu (title, sub, true, std::unique_ptr<juce::Drawable>(), hasCurrent);
    }

    const auto area = localAreaToGlobal (cellBounds);
    juce::Component::SafePointer<MultisamplerZoneLcd> safeThis (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (area).withMinimumWidth (110),
                        [safeThis, field] (int result)
                        {
                            if (safeThis == nullptr || result <= 0) return;
                            safeThis->applyDrag (field, (float) (result - 1), /*commit=*/true);
                        });
}

// =============================================================================
// drawTogglePill - shared by LOOP and MIX (both boolean, so a flat pill
// button rather than a knob): label on top, pill below filled with the accent
// colour when ON.
// =============================================================================
void MultisamplerZoneLcd::drawTogglePill (juce::Graphics& g, juce::Rectangle<int> bounds,
                                           MultisamplerZoneField field, bool isOn, int cellIdx)
{
    const auto& theme = getTheme();
    auto r = bounds.reduced (1, 0);

    const bool hoveredNow  = editable && (cellIdx == hoveredCellIdx);
    const bool draggingNow = haveActiveDrag && activeField == field;

    const int labelH = juce::roundToInt (16.0f * uiScale);
    auto labelRow = r.removeFromTop (labelH);

    g.setColour (editable ? theme.foreground.withAlpha (0.95f) : theme.foreground.withAlpha (0.35f));
    g.setFont (XivaLookAndFeel::makeFont (12.0f * uiScale, true));
    drawFittedCentred (g, labelFor (field), labelRow);

    const int pillH = juce::jmin (r.getHeight() - 4, juce::roundToInt (24.0f * uiScale));
    const int pillW = juce::jmin (r.getWidth() - 4, juce::roundToInt (60.0f * uiScale));
    const auto pill = juce::Rectangle<int> (pillW, pillH).withCentre (r.getCentre()).toFloat();

    if (isOn)
        g.setColour (theme.accent.withAlpha (draggingNow ? 1.0f : editable ? 0.9f : 0.5f));
    else
        g.setColour (theme.darkBar.brighter (hoveredNow || draggingNow ? 0.28f : 0.14f));
    xivaSharp::fill (g, pill, 4.0f);

    g.setColour (isOn ? theme.accent : theme.separator);
    xivaSharp::draw (g, pill.reduced (0.5f), 4.0f, 1.0f);

    g.setColour (isOn ? theme.darkBar.darker (0.6f)
                      : (editable ? theme.foreground.withAlpha (0.75f) : theme.foreground.withAlpha (0.4f)));
    g.setFont (XivaLookAndFeel::makeMonoFont (11.0f * uiScale, true));
    g.drawText (formatFieldValue (field), pill.toNearestInt(), juce::Justification::centred);
}

void MultisamplerZoneLcd::drawLoopToggleCell (juce::Graphics& g, juce::Rectangle<int> bounds, int cellIdx)
{
    drawTogglePill (g, bounds, MultisamplerZoneField::loopEnabled, snapshot.loopOn, cellIdx);
}

void MultisamplerZoneLcd::drawMixerToggleCell (juce::Graphics& g, juce::Rectangle<int> bounds, int cellIdx)
{
    drawTogglePill (g, bounds, MultisamplerZoneField::showInMixer, snapshot.showInMixer, cellIdx);
}

void MultisamplerZoneLcd::drawEnvToggleCell (juce::Graphics& g, juce::Rectangle<int> bounds, int cellIdx)
{
    drawTogglePill (g, bounds, MultisamplerZoneField::envelopeOn, snapshot.envelopeOn, cellIdx);
}

// ── Mouse / editing ──────────────────────────────────────────────────────

void MultisamplerZoneLcd::mouseMove (const juce::MouseEvent& e)
{
    int newHover = -1;
    for (int i = 0; i < (int) cells.size(); ++i)
        if (cells[(size_t) i].bounds.contains (e.getPosition())) { newHover = i; break; }

    if (newHover != hoveredCellIdx)
    {
        hoveredCellIdx = newHover;
        repaint();
    }
}

void MultisamplerZoneLcd::mouseExit (const juce::MouseEvent&)
{
    if (hoveredCellIdx != -1) { hoveredCellIdx = -1; repaint(); }
}

void MultisamplerZoneLcd::mouseDown (const juce::MouseEvent& e)
{
    if (! editable || ! snapshot.valid) return;

    for (const auto& cell : cells)
    {
        if (! cell.bounds.contains (e.getPosition())) continue;

        if (e.mods.isPopupMenu())
        {
            // Right-click anywhere on a field cell arms/clears MIDI Learn —
            // same right-click-to-learn convention SliceControlBar's own
            // knob cells use. No drag/toggle gesture to worry about here,
            // unlike the left-click branches below: a right-click never
            // starts a drag or flips a toggle, so this returns before any
            // of that logic runs, whichever field type was hit.
            if (onFieldLearnMenuRequested)
                onFieldLearnMenuRequested (cell.field, e.getScreenPosition());
            return;
        }

        if (! snapshot.envelopeOn && isEnvelopeKnob (cell.field))
            return;   // ADSR is off: its knobs are greyed out and inert

        if (isNoteDropdownField (cell.field))
        {
            showNoteMenu (cell.field, cell.bounds);
            return;
        }

        if (cell.field == MultisamplerZoneField::loopEnabled)
        {
            // Click toggles immediately — no drag gesture for a boolean.
            applyDrag (cell.field, (float) ((snapshot.loopModeIdx + 1) % 4), /*commit=*/true);   // OFF > 1-SHOT > LOOP > SUSTAIN
            return;
        }

        if (cell.field == MultisamplerZoneField::loopOnly || cell.field == MultisamplerZoneField::loopPingPong
            || cell.field == MultisamplerZoneField::reverse)
        {
            const bool cur = cell.field == MultisamplerZoneField::loopOnly ? snapshot.loopOnly
                           : cell.field == MultisamplerZoneField::reverse  ? snapshot.reverse : snapshot.loopPingPong;
            applyDrag (cell.field, cur ? 0.0f : 1.0f, /*commit=*/true);
            return;
        }

        if (cell.field == MultisamplerZoneField::loopAuto)
        {
            applyDrag (cell.field, 1.0f, /*commit=*/true);   // momentary: run auto-detect
            return;
        }

        if (cell.field == MultisamplerZoneField::envelopeOn)
        {
            applyDrag (cell.field, snapshot.envelopeOn ? 0.0f : 1.0f, /*commit=*/true);
            return;
        }

        if (cell.field == MultisamplerZoneField::showInMixer)
        {
            // Click toggles immediately — no drag gesture for a boolean.
            applyDrag (cell.field, snapshot.showInMixer ? 0.0f : 1.0f, /*commit=*/true);
            return;
        }

        haveActiveDrag = true;
        dragMoved      = false;
        activeField    = cell.field;
        dragStartValue = getFieldValue (cell.field);
        dragStartY     = e.getScreenY();
        return;
    }
}

void MultisamplerZoneLcd::mouseDrag (const juce::MouseEvent& e)
{
    if (! haveActiveDrag || ! editable) return;

    const int deltaPixels = dragStartY - e.getScreenY();   // up = increase, matches SliceControlBar convention
    if (deltaPixels != 0) dragMoved = true;

    const bool fineMode = e.mods.isShiftDown();
    float newValue;
    if (activeField == MultisamplerZoneField::attack
        || activeField == MultisamplerZoneField::decay
        || activeField == MultisamplerZoneField::release)
    {
        // Cube-tapered knob travel (ZoneEnv::timeToKnob) so short times get real
        // resolution. Release is inverted: drag up = shorter release.
        const float maxSec = activeField == MultisamplerZoneField::attack ? ZoneEnv::kMaxAttackSec
                           : activeField == MultisamplerZoneField::decay  ? ZoneEnv::kMaxDecaySec
                                                                          : ZoneEnv::kMaxReleaseSec;
        const float sign  = activeField == MultisamplerZoneField::release ? -1.0f : 1.0f;
        const float perPx = ZoneEnv::kKnobNormPerPixel * (fineMode ? kFineModeScale : 1.0f);
        const float n0    = ZoneEnv::timeToKnob (dragStartValue, maxSec);
        newValue = ZoneEnv::knobToTime (juce::jlimit (0.0f, 1.0f, n0 + sign * (float) deltaPixels * perPx), maxSec);
    }
    else
    {
        const float scale = dragScaleFor (activeField, fineMode);
        newValue = dragStartValue + (float) deltaPixels * scale;
    }

    applyDrag (activeField, newValue, /*commit=*/false);
}

void MultisamplerZoneLcd::mouseUp (const juce::MouseEvent&)
{
    if (! haveActiveDrag) return;
    haveActiveDrag = false;

    // Commit once at gesture end — matches plan §6: dirty/undo/history
    // should land once per gesture, not once per mouse pixel. Only commit
    // if the value actually moved; a plain click with no drag shouldn't
    // register as an edit.
    if (dragMoved)
        applyDrag (activeField, getFieldValue (activeField), /*commit=*/true);

    repaint();
}

void MultisamplerZoneLcd::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (! editable || ! snapshot.valid) return;

    for (const auto& cell : cells)
    {
        if (! cell.bounds.contains (e.getPosition())) continue;
        if (isNoteDropdownField (cell.field)) return;   // a dropdown, not a knob - nothing to reset
        if (! snapshot.envelopeOn && isEnvelopeKnob (cell.field)) return;   // ADSR off: inert
        applyDrag (cell.field, defaultValueFor (cell.field), /*commit=*/true);
        return;
    }
}

void MultisamplerZoneLcd::applyDrag (MultisamplerZoneField field, float rawValue, bool commit)
{
    // Update the local snapshot immediately so the LCD repaints live during
    // a drag, exactly as plan §6 asks — but this is a *display* update
    // only. MultisamplerEditor::applyZoneFieldEdit is still the sole place
    // that clamps and writes the authoritative model value; if this
    // component's clamp-free display value differs from what gets clamped
    // upstream, the next setZoneForDisplay() call (fired via
    // onZoneSelectionOrEditChanged after the model write) overwrites it
    // with the true value, so there's no lasting drift.
    switch (field)
    {
        case MultisamplerZoneField::lowKey:      snapshot.lowKey  = juce::roundToInt (rawValue); break;
        case MultisamplerZoneField::highKey:     snapshot.highKey = juce::roundToInt (rawValue); break;
        case MultisamplerZoneField::rootKey:     snapshot.rootKey = juce::roundToInt (rawValue); break;
        case MultisamplerZoneField::group:       snapshot.group   = juce::roundToInt (rawValue); break;
        case MultisamplerZoneField::tune:        snapshot.tuneCents = rawValue; break;
        case MultisamplerZoneField::pan:         snapshot.pan = rawValue; break;
        case MultisamplerZoneField::gain:        snapshot.gainDb = juce::jlimit (-60.0f, 12.0f, rawValue); break;
        case MultisamplerZoneField::loopEnabled:
            snapshot.loopModeIdx = juce::jlimit (0, 3, juce::roundToInt (rawValue));
            snapshot.loopOn = snapshot.loopModeIdx != 0;
            break;
        case MultisamplerZoneField::attack:      snapshot.attackSeconds = rawValue; break;
        case MultisamplerZoneField::decay:       snapshot.decaySeconds = rawValue; break;
        case MultisamplerZoneField::sustain:     snapshot.sustainLevel = rawValue; break;
        case MultisamplerZoneField::release:     snapshot.releaseSeconds = rawValue; break;
        case MultisamplerZoneField::cutoff:      snapshot.filterCutoffHz = rawValue; break;
        case MultisamplerZoneField::resonance:   snapshot.filterResonance = rawValue; break;
        case MultisamplerZoneField::outputBus:   snapshot.outputBus = juce::jlimit (0, 15, juce::roundToInt (rawValue)); break;
        case MultisamplerZoneField::showInMixer: snapshot.showInMixer = rawValue > 0.5f; break;
        case MultisamplerZoneField::envelopeOn:  snapshot.envelopeOn = rawValue > 0.5f; break;
        case MultisamplerZoneField::loopOnly:    snapshot.loopOnly = rawValue > 0.5f; break;
        case MultisamplerZoneField::reverse:     snapshot.reverse = rawValue > 0.5f; break;
        case MultisamplerZoneField::loopPingPong: snapshot.loopPingPong = rawValue > 0.5f; break;
        case MultisamplerZoneField::loopXfade:   snapshot.loopCrossfade = juce::jlimit (0.0f, 0.5f, rawValue); break;
        case MultisamplerZoneField::loopStartPos: snapshot.loopStartPct = juce::jlimit (0.0f, 100.0f, rawValue); break;
        case MultisamplerZoneField::loopEndPos:   snapshot.loopEndPct   = juce::jlimit (0.0f, 100.0f, rawValue); break;
        case MultisamplerZoneField::eq1Freq:     snapshot.eq1Freq = rawValue; break;
        case MultisamplerZoneField::eq1Gain:     snapshot.eq1Gain = rawValue; break;
        case MultisamplerZoneField::eq1Bw:       snapshot.eq1Bw   = rawValue; break;
        case MultisamplerZoneField::eq2Freq:     snapshot.eq2Freq = rawValue; break;
        case MultisamplerZoneField::eq2Gain:     snapshot.eq2Gain = rawValue; break;
        case MultisamplerZoneField::eq2Bw:       snapshot.eq2Bw   = rawValue; break;
        case MultisamplerZoneField::eq3Freq:     snapshot.eq3Freq = rawValue; break;
        case MultisamplerZoneField::eq3Gain:     snapshot.eq3Gain = rawValue; break;
        case MultisamplerZoneField::eq3Bw:       snapshot.eq3Bw   = rawValue; break;
        case MultisamplerZoneField::lowVelocity:  snapshot.lowVelocity  = juce::roundToInt (rawValue); break;
        case MultisamplerZoneField::highVelocity: snapshot.highVelocity = juce::roundToInt (rawValue); break;
        case MultisamplerZoneField::loopAuto:     break;   // momentary: nothing to mirror
        case MultisamplerZoneField::kCount:      break;   // sentinel, never a real field
    }

    repaint();
    if (onFieldEdited) onFieldEdited (field, rawValue, commit);
}
