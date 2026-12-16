#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>
#include <algorithm>
#include <atomic>

// Forward-declare tracktion type to avoid pulling the full header into every TU.
// tracktion_engine uses:  namespace tracktion { inline namespace engine { ... } }
// so tracktion::MidiList and tracktion::engine::MidiList are the same thing.
namespace tracktion { inline namespace engine { class MidiList; } }
namespace te = tracktion;

//==============================================================================
//  MidiNote  —  a single note event inside a MidiClip.
//==============================================================================
struct MidiNote
{
    int     note         = 60;
    int     velocity     = 100;
    int64_t startTick    = 0;
    int64_t durationTick = 480;

    int64_t endTick() const noexcept { return startTick + durationTick; }
    bool operator< (const MidiNote& o) const noexcept { return startTick < o.startTick; }
};

//==============================================================================
//  MidiClip
//==============================================================================
class MidiClip
{
public:
    static constexpr int64_t kPPQ = 960;

    MidiClip() = default;
    MidiClip (MidiClip&& other) noexcept;
    MidiClip& operator= (MidiClip&& other) noexcept;
    JUCE_DECLARE_NON_COPYABLE (MidiClip)

    //==========================================================================
    //  Note access
    //==========================================================================
    void setNotes (juce::Array<MidiNote> newNotes);
    const juce::Array<MidiNote>& getNotes() const noexcept { return notes; }

    //==========================================================================
    //  Retrograde (note-order reverse)
    //
    //  isReversed() is a non-destructive clip flag: the stored notes are left
    //  alone and the sequencer plays them mirrored across the clip, so a note
    //  at [s, e] sounds at [length - e, length - s]. Triggering only -- each
    //  slice still plays forward. mirrored() is the destructive version used
    //  by the piano roll and by "bake reverse".
    //==========================================================================
    bool isReversed() const noexcept        { return reversed.load (std::memory_order_relaxed); }
    void setReversed (bool r) noexcept      { reversed.store (r, std::memory_order_relaxed); }

    /** Where a note starting at `startTick` begins once mirrored inside
        [anchorStart, anchorEnd]. The note's end is clamped to anchorEnd first
        so a note overhanging the anchor cannot mirror to a negative tick. */
    static int64_t mirrorStart (int64_t startTick, int64_t durationTick,
                                int64_t anchorStart, int64_t anchorEnd) noexcept
    {
        const int64_t clampedEnd = std::min (startTick + durationTick, anchorEnd);
        const int64_t effDur     = std::max<int64_t> (1, clampedEnd - startTick);
        return anchorEnd - ((startTick + effDur) - anchorStart);
    }

    /** Length a note keeps after mirroring (its duration, clamped to the anchor end). */
    static int64_t mirrorDuration (int64_t startTick, int64_t durationTick, int64_t anchorEnd) noexcept
    {
        return std::max<int64_t> (1, std::min (startTick + durationTick, anchorEnd) - startTick);
    }

    /** Returns a copy of `notes` with the notes at `onlyIndices` (or all of them
        when it is null) mirrored inside [anchorStart, anchorEnd]. */
    static juce::Array<MidiNote> mirrored (const juce::Array<MidiNote>& notes,
                                           int64_t anchorStart, int64_t anchorEnd,
                                           const juce::Array<int>* onlyIndices = nullptr)
    {
        juce::Array<MidiNote> out = notes;
        auto mirrorOne = [&] (MidiNote& n)
        {
            const int64_t dur = mirrorDuration (n.startTick, n.durationTick, anchorEnd);
            n.startTick    = mirrorStart (n.startTick, n.durationTick, anchorStart, anchorEnd);
            n.durationTick = dur;
        };
        if (onlyIndices == nullptr)
            for (auto& n : out) mirrorOne (n);
        else
            for (int i : *onlyIndices)
                if (juce::isPositiveAndBelow (i, out.size()))
                    mirrorOne (out.getReference (i));
        return out;
    }

    //==========================================================================
    //  Length
    //==========================================================================
    int64_t getLengthTicks() const noexcept { return lengthTicks.load (std::memory_order_relaxed); }
    void    setLengthTicks (int64_t t);

    double getLengthBeats() const noexcept { return (double)lengthTicks / (double)kPPQ; }
    void   setLengthBeats (double beats)   { setLengthTicks ((int64_t)(beats * kPPQ)); }

    //==========================================================================
    //  Editing helpers (message thread only)
    //==========================================================================
    int  addNote         (MidiNote n);
    void removeNote      (int index);
    void moveNote        (int index, int64_t newStartTick, int newNote = -1);
    void resizeNote      (int index, int64_t newDurationTick);
    void setNoteVelocity  (int index, int velocity);
    void setNoteDuration  (int index, int64_t durationTicks);
    void clear();

    /** Re-sorts the note array by startTick and rebuilds the midiList.
     *  moveNote() deliberately does NOT do this itself (see its comment) —
     *  callers that move notes interactively (e.g. a piano-roll drag) must
     *  call this once after the whole gesture finishes, not after each
     *  individual moveNote(). Playback reads notes in any order, so it is
     *  safe for the array to be temporarily unsorted mid-drag. */
    void resortNotes();

    int hitTest (int64_t tick, int noteNum) const;

    //==========================================================================
    //  tracktion_engine integration
    //==========================================================================
    void attachMidiList (te::MidiList* list);

    //==========================================================================
    //  Serialisation
    //==========================================================================
    void writeToStream (juce::MemoryOutputStream& s) const;
    bool readFromStream (juce::MemoryInputStream& s);

    //==========================================================================
    const juce::ReadWriteLock& getLock() const noexcept { return lock; }

private:
    std::atomic<int64_t>  lengthTicks { kPPQ * 4 * 4 };
    std::atomic<bool>     reversed    { false };
    juce::Array<MidiNote> notes;
    mutable juce::ReadWriteLock lock;
    te::MidiList*         midiList    = nullptr;

    struct Comparator
    {
        static int compareElements (const MidiNote& a, const MidiNote& b) noexcept
        {
            return (a.startTick < b.startTick) ? -1
                 : (a.startTick > b.startTick) ?  1 : 0;
        }
    } comparator;

    static double ticksToBeats (int64_t ticks) noexcept
    {
        return (double)ticks / (double)kPPQ;
    }

    void addNoteToList      (const MidiNote& n);
    void removeNoteFromList (const MidiNote& n);
    void rebuildMidiList();
};
