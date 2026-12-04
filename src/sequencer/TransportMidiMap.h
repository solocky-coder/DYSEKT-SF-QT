#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>
#include <array>
#include <atomic>
#include "../util/AppDataDir.h"

//==============================================================================
//  TransportMidiMap
//
//  MIDI learn for the transport buttons. Right-click a transport button -> "MIDI Learn",
//  then press a key / button on the controller: a note-on or a CC (value >= 64) is bound
//  to that action. Matching messages then trigger the action. Mappings are kept in
//  <appdata>/transport-midi.json.
//
//  Threading: process() runs on the audio thread (atomics only); everything else is UI.
//==============================================================================
class TransportMidiMap
{
public:
    enum Action { ToStart = 0, Back, Play, Stop, Record, Loop, kNumActions };

    static const char* actionName (int a)
    {
        static const char* n[kNumActions] = { "Return to start", "Step back", "Play", "Stop", "Record", "Loop" };
        return (a >= 0 && a < kNumActions) ? n[a] : "";
    }

    TransportMidiMap()
    {
        for (auto& m : map) m.store (-1, std::memory_order_relaxed);
        load();
    }

    // ── UI thread ────────────────────────────────────────────────────────────
    void arm (int action) noexcept       { armed.store (action, std::memory_order_relaxed); }
    void cancel() noexcept               { armed.store (-1, std::memory_order_relaxed); }
    int  getArmed() const noexcept       { return armed.load (std::memory_order_relaxed); }
    int  getMapping (int a) const noexcept { return (a >= 0 && a < kNumActions) ? map[(size_t) a].load (std::memory_order_relaxed) : -1; }
    void clear (int a) noexcept          { if (a >= 0 && a < kNumActions) { map[(size_t) a].store (-1, std::memory_order_relaxed); changed.store (true); } }

    /** True once after a mapping changed; the UI then calls save(). */
    bool consumeChanged() noexcept       { return changed.exchange (false); }

    static juce::String describe (int enc)
    {
        if (enc < 0) return {};
        const int kind = enc >> 16, ch = ((enc >> 8) & 0xFF) + 1, num = enc & 0x7F;
        if (kind == 1) return "Note " + juce::MidiMessage::getMidiNoteName (num, true, true, 3) + ", ch " + juce::String (ch);
        return "CC " + juce::String (num) + ", ch " + juce::String (ch);
    }

    void save() const
    {
        juce::Array<juce::var> v;
        for (const auto& m : map) v.add (m.load());
        auto* o = new juce::DynamicObject();
        o->setProperty ("map", v);
        XivaPaths::appDataDir().getChildFile ("transport-midi.json").replaceWithText (juce::JSON::toString (juce::var (o)));
    }

    /** True if this note-on is armed for learning or mapped to a transport action. */
    bool claims (const juce::MidiMessage& m) const noexcept
    {
        if (! m.isNoteOn()) return false;
        const int enc = (1 << 16) | ((m.getChannel() - 1) << 8) | m.getNoteNumber();
        if (armed.load (std::memory_order_relaxed) >= 0) return true;
        for (const auto& o : map) if (o.load (std::memory_order_relaxed) == enc) return true;
        return false;
    }

    // ── Audio thread ─────────────────────────────────────────────────────────
    /** Learns or triggers. `fire(action)` is called for every matching press. */
    template <typename Fn>
    void process (const juce::MidiBuffer& in, Fn&& fire) noexcept
    {
        if (in.isEmpty()) return;
        const int arm = armed.load (std::memory_order_relaxed);
        bool any = arm >= 0;
        if (! any)
            for (const auto& m : map) if (m.load (std::memory_order_relaxed) >= 0) { any = true; break; }
        if (! any) return;

        for (const auto meta : in)
        {
            const auto m = meta.getMessage();
            int enc = -1;
            if (m.isNoteOn())                                   enc = (1 << 16) | ((m.getChannel() - 1) << 8) | m.getNoteNumber();
            else if (m.isController() && m.getControllerValue() >= 64) enc = (2 << 16) | ((m.getChannel() - 1) << 8) | m.getControllerNumber();
            if (enc < 0) continue;

            const int a = armed.load (std::memory_order_relaxed);
            if (a >= 0)
            {
                for (auto& o : map) if (o.load (std::memory_order_relaxed) == enc) o.store (-1, std::memory_order_relaxed);
                map[(size_t) a].store (enc, std::memory_order_relaxed);
                armed.store (-1, std::memory_order_relaxed);
                changed.store (true);
                continue;
            }
            for (int i = 0; i < kNumActions; ++i)
                if (map[(size_t) i].load (std::memory_order_relaxed) == enc)
                    fire (i);
        }
    }

private:
    void load()
    {
        const auto f = XivaPaths::appDataDir().getChildFile ("transport-midi.json");
        if (! f.existsAsFile()) return;
        const auto v = juce::JSON::parse (f);
        if (auto* arr = v.getProperty ("map", {}).getArray())
            for (int i = 0; i < juce::jmin ((int) arr->size(), (int) kNumActions); ++i)
                map[(size_t) i].store ((int) arr->getReference (i), std::memory_order_relaxed);
    }

    std::array<std::atomic<int>, kNumActions> map;
    std::atomic<int>  armed   { -1 };
    std::atomic<bool> changed { false };
};
