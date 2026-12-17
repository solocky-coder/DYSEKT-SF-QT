#pragma once
#include "../audio/SfzZoneColours.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include "SharpCorners.h"
#include <array>
#include <functional>
#include <memory>
#include <vector>
#include "../PluginProcessor.h"
#include "../params/ParamIds.h"
#include "multisampler/MultisamplerEditor.h"
#include "Sf2InstrumentWorkspace.h"
#include "GranularPanel.h"
#include "XivaLookAndFeel.h"

//==============================================================================
//  PlayersOverviewPanel - one screen with the four players (Slicer, Multi, SF2,
//  Grain) side by side. Every knob is bound to the same parameter the player's
//  own tab edits, so the two views always agree. Each card carries the player's
//  accent colour, which the rest of the UI can reuse.
//==============================================================================
namespace players_ui
{
    /** Arc knob bound to a getter/setter pair; the owner re-syncs it on a timer. */
    class Knob final : public juce::Component
    {
    public:
        Knob (const juce::String& labelText, juce::Colour accentColour, juce::NormalisableRange<float> r,
              float defaultValue, const juce::String& suffix, int decimals, bool isBipolar,
              std::function<float()> getter, std::function<void (float, bool)> setter)
            : label (labelText), accent (accentColour), range (r), def (defaultValue), unit (suffix),
              dp (decimals), bipolar (isBipolar), get (std::move (getter)), set (std::move (setter))
        {
            setMouseCursor (juce::MouseCursor::UpDownResizeCursor);
            sync();
        }

        void sync()
        {
            if (dragging) return;
            const float v = get();
            if (v != value) { value = v; repaint(); }
        }

        void paint (juce::Graphics& g) override
        {
            using namespace grain_ui;
            auto b = getLocalBounds();
            const int labelH = juce::jlimit (11, 16, b.getHeight() / 5);
            g.setColour (dim());
            g.setFont (caps ((float) labelH));
            g.drawText (label, b.removeFromTop (labelH), juce::Justification::centred);

            auto valueArea = b.removeFromBottom (labelH + 2);
            g.setColour (accent);
            g.setFont (juce::Font (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(),
                                                      (float) labelH * 0.85f, juce::Font::plain)));
            g.drawText (juce::String (value, dp) + unit, valueArea, juce::Justification::centred);

            const float d = (float) juce::jmin (juce::jmin (b.getWidth() - 4, b.getHeight() - 2), 70);
            if (d < 14.0f) return;
            const auto c  = b.toFloat().getCentre();
            const float th = juce::jmax (3.0f, d * 0.1f);
            const float ra = d * 0.5f - th * 0.5f;
            const float a0 = juce::MathConstants<float>::pi * 1.25f;
            const float a1 = a0 + juce::MathConstants<float>::pi * 1.5f;
            const float av = a0 + (a1 - a0) * range.convertTo0to1 (value);

            juce::Path trk;
            trk.addCentredArc (c.x, c.y, ra, ra, 0.0f, a0, a1, true);
            g.setColour (track());
            g.strokePath (trk, juce::PathStrokeType (th, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

            const float from = bipolar ? a0 + (a1 - a0) * range.convertTo0to1 (def) : a0;
            if (std::abs (av - from) > 0.01f)
            {
                juce::Path f;
                f.addCentredArc (c.x, c.y, ra, ra, 0.0f, juce::jmin (from, av), juce::jmax (from, av), true);
                g.setColour (accent);
                g.strokePath (f, juce::PathStrokeType (th, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            }
            const float sx = std::sin (av), sy = -std::cos (av);
            g.setColour (text());
            g.drawLine (c.x + sx * ra * 0.2f, c.y + sy * ra * 0.2f, c.x + sx * ra * 0.7f, c.y + sy * ra * 0.7f,
                        juce::jmax (2.0f, d * 0.04f));
        }

        void mouseDown (const juce::MouseEvent& e) override { dragging = true; startNorm = range.convertTo0to1 (value); startY = e.y; }
        void mouseDrag (const juce::MouseEvent& e) override
        {
            const float sens = e.mods.isShiftDown() ? 900.0f : 180.0f;
            const float n = juce::jlimit (0.0f, 1.0f, startNorm + (float) (startY - e.y) / sens);
            apply (range.convertFrom0to1 (n), false);
        }
        void mouseUp (const juce::MouseEvent&) override
        {
            if (dragging) { dragging = false; set (value, true); }
        }
        void mouseDoubleClick (const juce::MouseEvent&) override { dragging = false; apply (def, true); }
        void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& w) override
        {
            const float n = juce::jlimit (0.0f, 1.0f, range.convertTo0to1 (value) + w.deltaY * 0.15f);
            apply (range.convertFrom0to1 (n), true);
        }

    private:
        void apply (float v, bool commit)
        {
            const float q = std::pow (10.0f, (float) dp);
            v = juce::jlimit (range.start, range.end, std::round (v * q) / q);
            value = v;
            set (v, commit);
            repaint();
        }

        juce::String label;
        juce::Colour accent;
        juce::NormalisableRange<float> range;
        float def, value = 0.0f, startNorm = 0.0f;
        juce::String unit;
        int dp, startY = 0;
        bool bipolar, dragging = false;
        std::function<float()> get;
        std::function<void (float, bool)> set;
    };

    /** Toggle button (reuses the grain pill look, tinted with the player's colour). */
    class Toggle final : public juce::Component
    {
    public:
        Toggle (const juce::String& t, juce::Colour c, std::function<bool()> getter, std::function<void (bool)> setter)
            : label (t), accent (c), get (std::move (getter)), set (std::move (setter)) {}

        /** Optional: a button that cycles through states instead of flipping on/off (label shows the state). */
        void setCycle (std::function<juce::String()> labelFn, std::function<void()> clickFn)
        {
            dynLabel = std::move (labelFn);
            cycle    = std::move (clickFn);
        }

        void sync()
        {
            const bool v = get();
            const auto l = dynLabel ? dynLabel() : juce::String();
            if (v != on || l != lastLabel) { on = v; lastLabel = l; repaint(); }
        }

        void paint (juce::Graphics& g) override
        {
            using namespace grain_ui;
            auto r = getLocalBounds().toFloat().reduced (0.5f);
            g.setColour (on ? accent : juce::Colour (0xff191815));
            xivaSharp::fill (g, r, 6.0f);
            g.setColour (on ? accent : line());
            xivaSharp::draw (g, r, 6.0f, 1.0f);
            g.setColour (on ? juce::Colour (0xff0e0e0e) : text());
            g.setFont (capsBold (juce::jmax (11.0f, (float) getHeight() * 0.5f)));
            g.drawText ((dynLabel ? dynLabel() : label).toUpperCase(), getLocalBounds(), juce::Justification::centred);
        }
        void mouseUp (const juce::MouseEvent& e) override
        {
            if (! getLocalBounds().contains (e.getPosition())) return;
            if (cycle) { cycle(); repaint(); return; }
            on = ! on; set (on); repaint();
        }

    private:
        juce::String label, lastLabel;
        std::function<juce::String()> dynLabel;
        std::function<void()> cycle;
        juce::Colour accent;
        bool on = false;
        std::function<bool()> get;
        std::function<void (bool)> set;
    };
}

class PlayersOverviewPanel final : public juce::Component, private juce::Timer
{
public:
    PlayersOverviewPanel (XivaProcessor& p, MultisamplerEditor& m, Sf2InstrumentWorkspace& w) : proc (p), multi (m), sf2 (w)
    {
        buildSlicer();
        buildMulti();
        buildSf2();
        buildGrain();

        static const char* const patterns[4] = {
            "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3",
            "*.sfz;*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3",
            "*.sf2",
            "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3" };
        static const char* const titles[4] = { "Load a sample", "Load an SFZ or add a sample zone", "Load a SoundFont", "Load a sample for the granular player" };
        for (int i = 0; i < 4; ++i)
        {
            auto& pill = loadPills[(size_t) i];
            pill.setLabel ("Load");
            pill.setTooltip (titles[i]);
            pill.onClick = [this, i]
            {
                if (onBrowseRequest) { onBrowseRequest (i); return; }   // host opens the XIVA file browser
                chooser = std::make_unique<juce::FileChooser> (titles[i], juce::File(), patterns[i]);
                chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                      [this, i] (const juce::FileChooser& fc)
                {
                    const auto f = fc.getResult();
                    if (f.existsAsFile() && onLoadFile) onLoadFile (i, f);
                });
            };
            addAndMakeVisible (pill);
        }
        lockPill.setLabel ("Lock view");
        lockPill.setTooltip ("Keep the overview on screen when a track is selected in the arranger");
        lockPill.onClick = [this]
        {
            lockPill.setToggled (! lockPill.toggled);
            if (onLockChanged) onLockChanged (lockPill.toggled);
        };
        addAndMakeVisible (lockPill);
        startTimerHz (30);
    }

    ~PlayersOverviewPanel() override { stopTimer(); }

    /** Fired when a card header is clicked: 0 Slicer, 1 Multi, 2 SF2, 3 Grain. */
    std::function<void (int)> onOpenTab;

    /** Fired with the player (0 Slicer, 1 Multi, 2 SF2, 3 Grain) and the file the user picked. */
    std::function<void (int, const juce::File&)> onLoadFile;

    /** Fired by a card's Load button; when set the host opens its own browser and the system dialog is not used. */
    std::function<void (int)> onBrowseRequest;

    /** Fired when the view lock changes. */
    std::function<void (bool)> onLockChanged;

    void setLocked (bool b) { lockPill.setToggled (b); }

    /** Marks the player used by the track selected in the arranger (0 Slicer, 1 Multi, 2 SF2, 3 Grain; -1 none). */
    void setHighlightedPlayer (int idx) { if (idx != highlighted) { highlighted = idx; repaint(); } }

    void paint (juce::Graphics& g) override
    {
        using namespace grain_ui;
        g.fillAll (bg());
        g.setColour (juce::Colour (0xffffab1a));
        g.setFont (capsBold (20.0f));
        g.drawText ("PLAYERS", titleArea, juce::Justification::centredLeft);
        for (auto& c : cards)
        {
            const bool hot = ((int) (&c - cards.data()) == highlighted);
            g.setColour (card());
            xivaSharp::fill (g, c.bounds.toFloat(), 10.0f);
            if (hot)
            {
                g.setColour (c.colour.withAlpha (0.09f));
                xivaSharp::fill (g, c.bounds.toFloat(), 10.0f);
            }
            g.setColour (hot ? c.colour : line());
            xivaSharp::draw (g, c.bounds.toFloat().reduced (hot ? 1.0f : 0.5f), 10.0f, hot ? 2.0f : 1.0f);
            g.setColour (c.colour);
            xivaSharp::fill (g, c.bounds.toFloat().withHeight (3.0f), 1.5f);

            g.setColour (c.colour);
            g.setFont (capsBold (20.0f));
            g.drawText (c.title, c.header.withTrimmedRight (c.header.getWidth() / 2 + 62), juce::Justification::centredLeft);
            g.setColour (hot ? c.colour : dim());
            g.setFont (caps (13.0f));
            g.drawText (hot ? "track selected  " + c.tag : c.tag, c.header.withTrimmedLeft (c.header.getWidth() / 2).withTrimmedRight (62), juce::Justification::centredRight);

            g.setColour (well());
            xivaSharp::fill (g, c.info.toFloat(), 6.0f);
            g.setColour (text());
            g.setFont (juce::Font (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), 13.0f, juce::Font::plain)));
            g.drawFittedText (c.line1, c.info.reduced (8, 4).removeFromTop (c.info.getHeight() / 2 - 4), juce::Justification::centredLeft, 2);
            g.setColour (dim());
            g.drawFittedText (c.line2, c.info.reduced (8, 4).removeFromBottom (c.info.getHeight() / 2 - 4), juce::Justification::centredLeft, 2);

            g.setColour (well());
            xivaSharp::fill (g, c.display.toFloat(), 6.0f);
            g.saveState();
            g.reduceClipRegion (c.display);
            drawDisplay (g, (int) (&c - cards.data()), c.display.toFloat().reduced (1.0f));
            g.restoreState();
        }
    }

    void resized() override
    {
        const int pad = 12, gap = 12;
        auto area = getLocalBounds().reduced (pad);
        {
            auto top = area.removeFromTop (28);
            lockPill.setBounds (top.removeFromRight (160));
            titleArea = top;
            area.removeFromTop (8);
        }
        const int cw = (area.getWidth() - gap * 3) / 4;
        for (size_t i = 0; i < cards.size(); ++i)
        {
            auto& c = cards[i];
            c.bounds = area.removeFromLeft (cw);
            area.removeFromLeft (gap);
            auto r = c.bounds.reduced (12, 10);
            r.removeFromTop (3);
            c.header = r.removeFromTop (28);
            loadPills[i].setBounds (c.header.withLeft (c.header.getRight() - 56).reduced (0, 2));
            r.removeFromTop (6);
            c.info = r.removeFromTop (40);
            r.removeFromTop (6);
            const int knobsH = juce::jmax (96, r.getHeight() / 3);
            const int toggleH = 32;   // same reserve on every card so all four displays share one height
            c.display = r.removeFromTop (juce::jmax (60, r.getHeight() - knobsH - toggleH - 8));
            r.removeFromTop (8);
            if (! c.toggles.empty())
            {
                auto row = r.removeFromTop (24);
                const int tw = row.getWidth() / (int) c.toggles.size();
                for (auto* t : c.toggles) t->setBounds (row.removeFromLeft (tw).reduced (2, 0));
                r.removeFromTop (8);
            }
            else
                r.removeFromTop (32);
            const int rows = 2, cols = 3;
            const int kh = r.getHeight() / rows;
            for (size_t k = 0; k < c.knobs.size(); ++k)
            {
                const int rr = (int) k / cols, cc = (int) k % cols;
                c.knobs[k]->setBounds (r.getX() + cc * (r.getWidth() / cols), r.getY() + rr * kh,
                                       r.getWidth() / cols, kh);
            }
        }
    }

    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
    {
        if (cards.size() > 2 && cards[2].display.contains (e.getPosition()) && ! sf2Presets.empty())
        {
            const int visible = juce::jmax (1, cards[2].display.getHeight() / kSf2RowH);
            const int maxScroll = juce::jmax (0, (int) sf2Presets.size() - visible + 1);
            sf2Scroll = juce::jlimit (0, maxScroll, sf2Scroll - (int) std::round (w.deltaY * 6.0f));
            repaint (cards[2].display);
        }
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (cards.size() > 2 && ! sf2Presets.empty() && cards[2].display.contains (e.getPosition()))
        {
            const int pi = sf2Scroll + (e.y - cards[2].display.getY()) / kSf2RowH;
            if (pi >= 0 && pi < (int) sf2Presets.size())
            {
                if (e.mods.isPopupMenu())
                    sf2.showChannelMenuForPreset (pi, e.getScreenPosition());   // right-click: channel assignment
                else
                    sf2.selectAndPreviewPreset (pi);                            // left-click: select + audition, like the SF2 tab
            }
            return;
        }
        for (size_t i = 0; i < cards.size(); ++i)
            if (cards[i].header.withTrimmedRight (62).contains (e.getPosition()) && onOpenTab)
                onOpenTab ((int) i);
    }

private:
    using Knob   = players_ui::Knob;
    using Toggle = players_ui::Toggle;

    struct Card
    {
        juce::String title, tag, line1, line2;
        juce::Colour colour;
        juce::Rectangle<int> bounds, header, info, display;
        std::vector<std::unique_ptr<Knob>>   knobOwned;
        std::vector<std::unique_ptr<Toggle>> toggleOwned;
        std::vector<Knob*>   knobs;
        std::vector<Toggle*> toggles;
    };

    Card& newCard (const juce::String& title, juce::Colour c)
    {
        cards.emplace_back();
        auto& card = cards.back();
        card.title = title; card.colour = c;
        return card;
    }
    Knob& addKnob (Card& c, std::unique_ptr<Knob> k)
    {
        auto* raw = k.get();
        addAndMakeVisible (*raw);
        c.knobOwned.push_back (std::move (k));
        c.knobs.push_back (raw);
        return *raw;
    }
    void addToggle (Card& c, std::unique_ptr<Toggle> t)
    {
        auto* raw = t.get();
        addAndMakeVisible (*raw);
        c.toggleOwned.push_back (std::move (t));
        c.toggles.push_back (raw);
    }

    // ── Slicer: the selected slice (same data + commands as the Slicer's own control bar) ──
    // Reads a value from the selected slice (or `fallback` when none is selected).
    template <typename Fn>
    float readSlice (float fallback, Fn&& fn) const
    {
        float v = fallback;
        const auto& s = proc.getUiSliceSnapshot();
        if (s.selectedSlice >= 0 && s.selectedSlice < s.numSlices)
            v = fn (s.slices[(size_t) s.selectedSlice]);
        proc.releaseUiSliceSnapshot();
        return v;
    }
    float apvtsRaw (const juce::String& id) const
    {
        auto* p = proc.apvts.getRawParameterValue (id);
        return p != nullptr ? p->load() : 0.0f;
    }
    void pushSliceField (int field, float value, int skipLock)
    {
        XivaProcessor::Command cmd;
        cmd.type = XivaProcessor::CmdSetSliceParam;
        cmd.intParam1 = field;
        cmd.floatParam1 = value;
        cmd.intParam2 = skipLock;
        cmd.targetEngine2 = false;
        proc.pushCommand (cmd);
    }

    void buildSlicer()
    {
        const auto col = juce::Colour (0xff4aa3ff);
        auto& c = newCard ("SLICER", col);
        using F = XivaProcessor;
        auto apvDef = [this] (const juce::String& id)
        {
            auto* p = proc.apvts.getParameter (id);
            return p->convertFrom0to1 (p->getDefaultValue());
        };
        auto rangeOf = [this] (const juce::String& id) { return proc.apvts.getParameter (id)->getNormalisableRange(); };

        // knob: label, range, default, unit, decimals, bipolar, getter, setter
        auto k = [this, col, &c] (const char* label, juce::NormalisableRange<float> r, float def, const char* unit, int dp,
                                  bool bip, std::function<float()> get, std::function<void (float)> set)
        {
            addKnob (c, std::make_unique<Knob> (label, col, r, def, unit, dp, bip, std::move (get),
                                                [set = std::move (set)] (float v, bool) { set (v); }));
        };

        k ("PITCH", rangeOf (ParamIds::defaultPitch), apvDef (ParamIds::defaultPitch), " st", 2, true,
           [this] { return readSlice (apvtsRaw (ParamIds::defaultPitch), [] (const Slice& sl) { return sl.pitchSemitones; }); },
           [this] (float v) { pushSliceField (F::FieldPitch, v, 0); });
        k ("PAN", rangeOf (ParamIds::defaultPan), apvDef (ParamIds::defaultPan), "", 2, true,
           [this] { return readSlice (apvtsRaw (ParamIds::defaultPan),
                                      [this] (const Slice& sl) { return (sl.lockMask & kLockPan) ? sl.pan : apvtsRaw (ParamIds::defaultPan); }); },
           [this] (float v) { pushSliceField (F::FieldPan, v, 0); });
        // Attack / release are per-slice seconds in the engine; shown in ms like the default params.
        k ("ATTACK", rangeOf (ParamIds::defaultAttack), apvDef (ParamIds::defaultAttack), " ms", 0, false,
           [this] { return 1000.0f * readSlice (apvtsRaw (ParamIds::defaultAttack) / 1000.0f, [] (const Slice& sl) { return sl.attackSec; }); },
           [this] (float ms) { pushSliceField (F::FieldAttack, ms / 1000.0f, 1); });
        k ("RELEASE", rangeOf (ParamIds::defaultRelease), apvDef (ParamIds::defaultRelease), " ms", 0, false,
           [this] { return 1000.0f * readSlice (apvtsRaw (ParamIds::defaultRelease) / 1000.0f, [] (const Slice& sl) { return sl.releaseSec; }); },
           [this] (float ms) { pushSliceField (F::FieldRelease, ms / 1000.0f, 1); });
        k ("CUTOFF", rangeOf (ParamIds::defaultFilterCutoff), apvDef (ParamIds::defaultFilterCutoff), " Hz", 0, false,
           [this] { return readSlice (apvtsRaw (ParamIds::defaultFilterCutoff),
                                      [this] (const Slice& sl) { return (sl.lockMask & kLockFilter) ? sl.filterCutoff : apvtsRaw (ParamIds::defaultFilterCutoff); }); },
           [this] (float v) { pushSliceField (F::FieldFilterCutoff, v, 0); });
        k ("RES", rangeOf (ParamIds::defaultFilterRes), apvDef (ParamIds::defaultFilterRes), "", 2, false,
           [this] { return readSlice (apvtsRaw (ParamIds::defaultFilterRes),
                                      [this] (const Slice& sl) { return (sl.lockMask & kLockFilter) ? sl.filterRes : apvtsRaw (ParamIds::defaultFilterRes); }); },
           [this] (float v) { pushSliceField (F::FieldFilterRes, v, 0); });

        auto tog = [this, col, &c] (const char* label, std::function<bool()> get, std::function<void (bool)> set)
        {
            addToggle (c, std::make_unique<Toggle> (label, col, std::move (get), std::move (set)));
        };
        tog ("Loop",
             [this] { return readSlice (apvtsRaw (ParamIds::defaultLoop),
                                        [this] (const Slice& sl) { return (sl.lockMask & kLockLoop) ? (float) sl.loopMode : apvtsRaw (ParamIds::defaultLoop); }) > 0.5f; },
             [this] (bool b) { pushSliceField (F::FieldLoop, b ? 1.0f : 0.0f, 0); });
        tog ("Reverse",
             [this] { return readSlice (apvtsRaw (ParamIds::defaultReverse),
                                        [this] (const Slice& sl) { return (sl.lockMask & kLockReverse) ? (sl.reverse ? 1.0f : 0.0f) : apvtsRaw (ParamIds::defaultReverse); }) > 0.5f; },
             [this] (bool b) { pushSliceField (F::FieldReverse, b ? 1.0f : 0.0f, 0); });
        tog ("One-shot",
             [this] { return readSlice (apvtsRaw (ParamIds::defaultOneShot),
                                        [this] (const Slice& sl) { return (sl.lockMask & kLockOneShot) ? (sl.oneShot ? 1.0f : 0.0f) : apvtsRaw (ParamIds::defaultOneShot); }) > 0.5f; },
             [this] (bool b) { pushSliceField (F::FieldOneShot, b ? 1.0f : 0.0f, 0); });
    }

    // ── Multisampler: the selected zone ──────────────────────────────────────
    const SampleZone* selectedZone() const
    {
        const int i = multi.getSelectedZoneIndex();
        const auto& zs = multi.getInstrument().zones;
        return (i >= 0 && i < (int) zs.size()) ? &zs[(size_t) i] : nullptr;
    }

    void buildMulti()
    {
        const auto col = juce::Colour (0xffa98bff);
        auto& c = newCard ("MULTI", col);
        auto zk = [this, col, &c] (const char* label, MultisamplerZoneField f, juce::NormalisableRange<float> r, float def,
                                   const char* unit, int dp, bool bip, std::function<float (const SampleZone&)> read)
        {
            addKnob (c, std::make_unique<Knob> (label, col, r, def, unit, dp, bip,
                [this, read] { if (auto* z = selectedZone()) return read (*z); return 0.0f; },
                [this, f] (float v, bool commit) { if (selectedZone() != nullptr) multi.applyZoneFieldEdit (f, v, commit); }));
        };
        using F = MultisamplerZoneField;
        zk ("TUNE",    F::tune,    { -1200.0f, 1200.0f }, 0.0f, " ct", 0, true,  [] (const SampleZone& z) { return z.tuneCents; });
        zk ("PAN",     F::pan,     { -1.0f, 1.0f },       0.0f, "",     2, true,  [] (const SampleZone& z) { return z.pan; });
        zk ("GAIN",    F::gain,    { -60.0f, 12.0f },     0.0f, " dB",  1, false, [] (const SampleZone& z) { return z.gainDb; });
        {
            juce::NormalisableRange<float> cut (20.0f, 20000.0f);
            cut.setSkewForCentre (1000.0f);
            zk ("CUTOFF",  F::cutoff,  cut, 20000.0f, " Hz", 0, false, [] (const SampleZone& z) { return z.filterCutoffHz; });
        }
        zk ("RES",     F::resonance, { 0.0f, 1.0f },     0.0f, "",     2, false, [] (const SampleZone& z) { return z.filterResonance; });
        // Same 4-way cycle as the zone LCD's LOOP cell: OFF > 1-SHOT > LOOP > SUSTAIN.
        auto loopIdx = [this]() -> int { auto* z = selectedZone(); return z != nullptr ? (int) z->loopMode : 0; };
        auto loopTog = std::make_unique<Toggle> ("Loop", col,
            [loopIdx] { return loopIdx() != 0; },
            [] (bool) {});
        loopTog->setCycle ([loopIdx]
                           {
                               static const char* names[] { "Loop off", "1-shot", "Loop", "Sustain loop" };
                               return juce::String (names[juce::jlimit (0, 3, loopIdx())]);
                           },
                           [this, loopIdx]
                           {
                               if (selectedZone() != nullptr)
                                   multi.applyZoneFieldEdit (MultisamplerZoneField::loopEnabled, (float) ((loopIdx() + 1) % 4), true);
                           });
        addToggle (c, std::move (loopTog));
    }

    // ── SF2 player: the global knobs ─────────────────────────────────────────
    void buildSf2()
    {
        const auto col = juce::Colour (0xffff9a3c);
        auto& c = newCard ("SF2", col);
        auto& sp = proc.sfzPlayer;
        auto k = [this, col, &c] (const char* label, juce::NormalisableRange<float> r, float def, const char* unit, int dp,
                                  bool bip, std::function<float()> get, std::function<void (float)> set)
        {
            addKnob (c, std::make_unique<Knob> (label, col, r, def, unit, dp, bip, std::move (get),
                                                [set = std::move (set)] (float v, bool) { set (v); }));
        };
        k ("LEVEL", { -60.0f, 6.0f }, 0.0f, " dB", 1, false,
           [&sp] { return juce::Decibels::gainToDecibels (sp.getVolume(), -60.0f); },
           [&sp] (float db) { sp.setVolume (db <= -59.9f ? 0.0f : juce::Decibels::decibelsToGain (db)); });
        k ("TRANSPOSE", { -24.0f, 24.0f }, 0.0f, " st", 0, true,
           [&sp] { return (float) sp.getTranspose(); },
           [&sp] (float v) { sp.setTranspose (juce::roundToInt (v)); });
        k ("PAN", { -1.0f, 1.0f }, 0.0f, "", 2, true,
           [&sp] { return sp.getPan(); }, [&sp] (float v) { sp.setPan (v); });
        {
            juce::NormalisableRange<float> cut (20.0f, 20000.0f);
            cut.setSkewForCentre (1000.0f);
            k ("CUTOFF", cut, 20000.0f, " Hz", 0, false,
               [&sp] { return sp.getSf2FilterCutoff(); }, [&sp] (float v) { sp.setSf2FilterCutoff (v); });
        }
        k ("REVERB", { 0.0f, 100.0f }, 0.0f, " %", 0, false,
           [&sp] { return sp.getReverbMix(); }, [&sp] (float v) { sp.setReverbMix (v); });
        k ("FINE", { -100.0f, 100.0f }, 0.0f, " ct", 0, true,
           [&sp] { return sp.getFineTune(); }, [&sp] (float v) { sp.setFineTune (v); });
    }

    // ── Grain: the five sound-shaping controls plus volume ───────────────────
    void buildGrain()
    {
        const auto col = juce::Colour (0xff4cd68a);
        auto& c = newCard ("GRAIN", col);
        auto& g = proc.granular.params;
        auto k = [this, col, &c] (const char* label, std::atomic<float>& t, juce::NormalisableRange<float> r, float def,
                                  const char* unit, int dp, bool bip)
        {
            addKnob (c, std::make_unique<Knob> (label, col, r, def, unit, dp, bip,
                [&t] { return t.load(); }, [&t] (float v, bool) { t.store (v); }));
        };
        k ("POSITION", g.position,  { 0.0f, 1.0f },     0.25f, "",      2, false);
        juce::NormalisableRange<float> size (5.0f, 500.0f);   size.setSkewForCentre (5.0f + 495.0f * 0.4f);
        k ("SIZE",     g.grainMs,   size,               80.0f, " ms",   0, false);
        juce::NormalisableRange<float> dens (1.0f, 100.0f);   dens.setSkewForCentre (1.0f + 99.0f * 0.5f);
        k ("DENSITY",  g.density,   dens,               20.0f, " /s",   1, false);
        k ("PITCH",    g.tuneSemis, { -24.0f, 24.0f },  0.0f,  " st",   2, true);
        k ("JITTER",   g.jitter,    { 0.0f, 1.0f },     0.05f, "",      2, false);
        k ("VOLUME",   g.volumeDb,  { -60.0f, 12.0f },  -6.0f, " dB",   1, false);
    }

    // ── Card displays ────────────────────────────────────────────────────────
    using Peaks = std::vector<std::pair<float, float>>;

    static void buildPeaks (const juce::AudioBuffer<float>& b, Peaks& out)
    {
        out.clear();
        const int n = b.getNumSamples();
        if (n < 2) return;
        const int cols = 600;
        out.resize ((size_t) cols);
        const float* l = b.getReadPointer (0);
        const float* r = b.getNumChannels() > 1 ? b.getReadPointer (1) : l;
        for (int c = 0; c < cols; ++c)
        {
            const int a = (int) ((int64_t) c * n / cols), z = juce::jmax (a + 1, (int) ((int64_t) (c + 1) * n / cols));
            float lo = 0.0f, hi = 0.0f;
            const int stride = juce::jmax (1, (z - a) / 48);
            for (int i = a; i < z; i += stride) { const float v = 0.5f * (l[i] + r[i]); lo = juce::jmin (lo, v); hi = juce::jmax (hi, v); }
            out[(size_t) c] = { lo, hi };
        }
    }

    static void drawPeaks (juce::Graphics& g, juce::Rectangle<float> a, const Peaks& pk, juce::Colour c)
    {
        if (pk.empty()) return;
        const float cy = a.getCentreY(), half = a.getHeight() * 0.46f;
        const int n = (int) pk.size();
        g.setColour (c.withAlpha (0.85f));
        for (int px = 0; px < (int) a.getWidth(); ++px)
        {
            const auto& e = pk[(size_t) juce::jmin (n - 1, (int) ((int64_t) px * n / juce::jmax (1.0f, a.getWidth())))];
            g.drawVerticalLine ((int) a.getX() + px, cy - e.second * half - 0.5f, cy - e.first * half + 0.5f);
        }
    }

    static void drawEmpty (juce::Graphics& g, juce::Rectangle<float> a, const juce::String& msg)
    {
        g.setColour (grain_ui::dim());
        g.setFont (grain_ui::caps (13.0f));
        g.drawText (msg, a, juce::Justification::centred);
    }

    void drawDisplay (juce::Graphics& g, int idx, juce::Rectangle<float> a)
    {
        const auto col = cards[(size_t) idx].colour;
        if (idx == 0)           // Slicer: waveform + slice markers
        {
            if (slicerPeaks.empty()) { drawEmpty (g, a, "No sample"); return; }
            drawPeaks (g, a, slicerPeaks, juce::Colours::white.withAlpha (0.55f));
            if (slicerFrames > 0)
            {
                // Same look as the Slicer's own waveform: tinted region, coloured top/bottom edges,
                // coloured marker bar with a small flag, selected slice a touch brighter.
                const float topY = a.getY() + 3.0f, botY = a.getBottom() - 3.0f;
                auto xOf = [&] (int sample) { return a.getX() + a.getWidth() * (float) sample / (float) slicerFrames; };
                for (int i = 0; i < slicerNumSlices; ++i)
                {
                    const float x1 = xOf (slicerStarts[(size_t) i]);
                    const float x2 = xOf (slicerEnds[(size_t) i]);
                    if (x2 - x1 < 1.0f) continue;
                    const auto sc = slicerColours[(size_t) i];
                    g.setColour (sc.withAlpha (i == slicerSelected ? 0.40f : 0.18f));
                    g.fillRect (x1, topY, x2 - x1, botY - topY);
                    g.setColour (sc.withAlpha (0.75f));
                    g.drawHorizontalLine ((int) topY, x1, x2);
                    g.drawHorizontalLine ((int) botY, x1, x2);
                    g.setColour (sc.withAlpha (0.92f));
                    g.drawVerticalLine ((int) x1, topY, botY);
                    juce::Path flag;
                    flag.addTriangle (x1, topY, x1 + 7.0f, topY, x1, topY + 7.0f);
                    g.fillPath (flag);
                }
                // Playhead: a white line with a flag for every sounding voice, as in the Slicer
                g.setColour (juce::Colours::white.withAlpha (0.85f));
                for (int v = 0; v < VoicePool::kMaxVoices; ++v)
                {
                    if (v == VoicePool::kPreviewVoiceIndex) continue;
                    const float pos = proc.voicePool.voicePositions[(size_t) v].load (std::memory_order_relaxed);
                    if (pos <= 0.0f || pos >= (float) slicerFrames) continue;
                    const float px = xOf ((int) pos);
                    g.drawVerticalLine ((int) px, a.getY(), a.getBottom());
                    juce::Path tri;
                    tri.addTriangle (px - 4.0f, a.getY(), px + 4.0f, a.getY(), px, a.getY() + 6.0f);
                    g.fillPath (tri);
                }
            }
        }
        else if (idx == 1)      // Multi: zone map (keys across, velocity up)
        {
            const auto& zs = multi.getInstrument().zones;
            if (zs.empty()) { drawEmpty (g, a, "No zones"); return; }
            const int sel = multi.getSelectedZoneIndex();
            // same colours as the Multisampler zone map: a user-picked colour wins, else the palette index of
            // the enabled zones in order, disabled zones are dimmed
            std::vector<juce::Colour> zoneCols;
            zoneCols.reserve (zs.size());
            {
                int colIdx = 0;
                for (const auto& z : zs)
                {
                    if (z.hasCustomColour) zoneCols.push_back (juce::Colour (z.customColourArgb));
                    else                   zoneCols.push_back (z.enabled ? SfzZoneColours::zoneColour (colIdx)
                                                                         : juce::Colours::white.withAlpha (0.25f));
                    if (z.enabled) ++colIdx;
                }
            }
            const float stripH = 16.0f, labelH = 14.0f;
            auto mapA   = a.withTrimmedBottom (stripH + labelH);
            auto stripA = a.withTop (mapA.getBottom()).withHeight (stripH);
            auto labelA = a.withTop (stripA.getBottom());
            const float kw = a.getWidth() / 128.0f;
            // octave guides
            g.setColour (juce::Colours::white.withAlpha (0.06f));
            for (int m = 0; m < 128; m += 12)
                g.drawVerticalLine ((int) (a.getX() + m * kw), mapA.getY(), mapA.getBottom());
            for (int pass = 0; pass < 2; ++pass)
                for (int i = 0; i < (int) zs.size(); ++i)
                {
                    if ((i == sel) != (pass == 1)) continue;
                    const auto& z = zs[(size_t) i];
                    const float x0 = a.getX() + a.getWidth() * (float) z.lowKey / 128.0f;
                    const float x1 = a.getX() + a.getWidth() * (float) (z.highKey + 1) / 128.0f;
                    const float y1 = mapA.getBottom() - mapA.getHeight() * (float) (z.lowVelocity - 1) / 127.0f;
                    const float y0 = mapA.getBottom() - mapA.getHeight() * (float) z.highVelocity / 127.0f;
                    const auto r = juce::Rectangle<float> (x0, y0, juce::jmax (2.0f, x1 - x0), juce::jmax (2.0f, y1 - y0)).reduced (0.5f);
                    const auto zc = zoneCols[(size_t) i];
                    g.setColour (zc.withAlpha (i == sel ? 0.75f : 0.35f));
                    g.fillRect (r);
                    g.setColour (i == sel ? juce::Colours::white : zc);
                    g.drawRect (r, i == sel ? 2.0f : 1.0f);
                }
            // keyboard strip: the selected zone's keys are tinted, its root key is marked
            const SampleZone* sz = selectedZone();
            const juce::Colour selCol = (sel >= 0 && sel < (int) zoneCols.size()) ? zoneCols[(size_t) sel] : col;
            auto isBlackKey = [] (int m) { const int pc = m % 12; return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10; };
            // white keys first, full height (a black key's slot shows the white key behind it)...
            for (int m = 0; m < 128; ++m)
            {
                const bool inSel = sz != nullptr && m >= sz->lowKey && m <= sz->highKey;
                g.setColour (inSel ? selCol : juce::Colour (0xffb9b9b9));
                g.fillRect (a.getX() + m * kw, stripA.getY(), kw, stripA.getHeight());
                if (! isBlackKey (m))
                {
                    g.setColour (juce::Colour (0xff0a0a0a));
                    g.drawVerticalLine ((int) (a.getX() + m * kw), stripA.getY(), stripA.getBottom());
                }
            }
            // ...then the black keys on top, shorter, like a real keyboard
            const float blackH = stripA.getHeight() * 0.62f;
            for (int m = 0; m < 128; ++m)
            {
                if (! isBlackKey (m)) continue;
                const bool inSel = sz != nullptr && m >= sz->lowKey && m <= sz->highKey;
                g.setColour (inSel ? selCol.darker (0.6f) : juce::Colour (0xff262626));
                g.fillRect (a.getX() + m * kw, stripA.getY(), kw, blackH);
                g.setColour (juce::Colour (0xff0a0a0a));
                g.drawRect (a.getX() + m * kw, stripA.getY(), kw, blackH, 1.0f);
            }
            if (sz != nullptr)
            {
                const float px = a.getX() + ((float) sz->rootKey + 0.5f) * kw;
                juce::Path tri;
                tri.addTriangle (px - 4.0f, stripA.getBottom(), px + 4.0f, stripA.getBottom(), px, stripA.getBottom() - 7.0f);
                g.setColour (juce::Colours::white);
                g.fillPath (tri);
            }
            g.setColour (grain_ui::dim());
            g.setFont (grain_ui::caps (10.0f));
            for (int m = 12; m < 128; m += 12)
                g.drawText ("C" + juce::String (m / 12 - 1), juce::Rectangle<float> (a.getX() + m * kw - 14.0f, labelA.getY(), 28.0f, labelA.getHeight()),
                            juce::Justification::centred);
        }
        else if (idx == 2)      // SF2: every preset in the file, with its MIDI channel
        {
            if (sf2Presets.empty()) { drawEmpty (g, a, "No SoundFont"); return; }
            const auto& chMap = sf2.getProgramGrid().getPresetChannels();
            const int rowH = kSf2RowH;
            const int first = sf2Scroll;
            const int visible = (int) (a.getHeight() / (float) rowH) + 1;
            g.setFont (juce::Font (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), 12.0f, juce::Font::plain)));
            for (int r = 0; r < visible; ++r)
            {
                const int pi = first + r;
                if (pi >= (int) sf2Presets.size()) break;
                const auto& pr = sf2Presets[(size_t) pi];
                auto row = juce::Rectangle<float> (a.getX(), a.getY() + (float) (r * rowH), a.getWidth(), (float) rowH);
                const auto it = chMap.find (pi);
                const bool assigned = it != chMap.end();
                const auto rc = assigned ? Sf2InstrumentWorkspace::trackColourForPreset (pr) : col;
                if (assigned)
                {
                    g.setColour (rc.withAlpha (0.18f));
                    g.fillRect (row);
                }
                g.setColour (assigned ? rc : grain_ui::dim());
                g.drawText (juce::String (pr.bank).paddedLeft ('0', 3) + ":" + juce::String (pr.preset).paddedLeft ('0', 3),
                            row.withTrimmedLeft (6.0f).withWidth (62.0f), juce::Justification::centredLeft);
                g.setColour (assigned ? grain_ui::text() : grain_ui::dim());
                g.drawText (pr.name, row.withTrimmedLeft (70.0f).withTrimmedRight (assigned ? 44.0f : 6.0f),
                            juce::Justification::centredLeft, true);
                if (assigned)
                {
                    g.setColour (rc);
                    g.drawText ("ch " + juce::String (it->second), row.withTrimmedRight (6.0f), juce::Justification::centredRight);
                }
            }
            g.setColour (grain_ui::dim());
            g.setFont (grain_ui::caps (11.0f));
            g.drawText (juce::String (sf2Presets.size()) + " presets - click a row to assign a MIDI channel",
                        a.removeFromBottom (14.0f).withTrimmedRight (6.0f), juce::Justification::centredRight);
        }
        else                    // Grain: waveform, jitter band, position, live grain tick
        {
            if (grainPeaks.empty()) { drawEmpty (g, a, "No sample"); return; }
            const auto& pr = proc.granular.params;
            const float pos = pr.position.load(), jit = pr.jitter.load();
            const float px = a.getX() + a.getWidth() * pos;
            const float jw = a.getWidth() * jit * 0.5f;
            g.setColour (col.withAlpha (0.12f));
            g.fillRect (juce::Rectangle<float> (px - jw, a.getY(), jw * 2.0f, a.getHeight()).getIntersection (a));
            drawPeaks (g, a, grainPeaks, col.withAlpha (0.65f));
            g.setColour (grain_ui::text());
            g.fillRect (px - 1.0f, a.getY(), 2.0f, a.getHeight());

            // live grain tick: where the engine is reading right now
            if (proc.granular.getActiveVoiceCount() > 0)
            {
                const float xg = a.getX() + proc.granular.getDisplayPosition() * a.getWidth();
                g.setColour (juce::Colour (0xffffe9b8));
                g.fillRect (xg - 0.5f, a.getY(), 1.0f, a.getHeight());
            }
        }
    }

    // ── Live refresh ─────────────────────────────────────────────────────────
    void refreshDisplayData()
    {
        // Slicer waveform (rebuilt only when the sample object changes) and slice markers
        auto snap = proc.sampleData.getSnapshot();
        if (snap != slicerShown)
        {
            slicerShown = snap;
            slicerPeaks.clear();
            if (snap != nullptr) buildPeaks (snap->buffer, slicerPeaks);
        }
        {
            const auto& s = proc.getUiSliceSnapshot();
            slicerNumSlices = juce::jmin (s.numSlices, (int) slicerStarts.size());
            slicerFrames    = s.sampleNumFrames;
            slicerSelected  = s.selectedSlice;
            for (int i = 0; i < slicerNumSlices; ++i)
            {
                slicerStarts[(size_t) i]  = s.slices[(size_t) i].startSample;
                slicerEnds[(size_t) i]    = s.sliceEndSamples[(size_t) i];
                slicerColours[(size_t) i] = s.slices[(size_t) i].colour;
            }
            proc.releaseUiSliceSnapshot();
        }
        // Grain waveform
        if (proc.granularHeldSample != grainShown)
        {
            grainShown = proc.granularHeldSample;
            grainPeaks.clear();
            if (grainShown != nullptr) buildPeaks (grainShown->buffer, grainPeaks);
        }
        // SF2 presets
        if ((++sf2Tick % 8) == 1)
        {
            auto presets = proc.sfzPlayer.getPresetList();
            if (presets.size() != sf2Presets.size() || (! presets.empty() && presets.front().name != sf2Presets.front().name))
                sf2Scroll = 0;
            sf2Presets = std::move (presets);
        }
    }

    static juce::String noteName (int n) { return juce::MidiMessage::getMidiNoteName (n, true, true, 4); }

    void timerCallback() override
    {
        if (! isVisible()) return;
        proc.refreshGranularSource();

        for (auto& c : cards)
        {
            for (auto* k : c.knobs)   k->sync();
            for (auto* t : c.toggles) t->sync();
        }

        refreshDisplayData();

        // Slicer
        {
            const auto& s = proc.getUiSliceSnapshot();
            const bool loaded = s.sampleLoaded;
            const auto name = juce::String (s.sampleFileName);
            const int slices = s.numSlices;
            proc.releaseUiSliceSnapshot();
            cards[0].tag   = "ch 1";
            cards[0].line1 = loaded ? name : juce::String ("No sample loaded");
            cards[0].line2 = loaded ? juce::String (slices) + " slices" : juce::String();
        }
        // Multi
        {
            const int n = (int) multi.getInstrument().zones.size();
            cards[1].tag   = "ch 2";
            if (auto* z = selectedZone())
            {
                cards[1].line1 = "Zone " + juce::String (multi.getSelectedZoneIndex() + 1) + " of " + juce::String (n);
                cards[1].line2 = "keys " + noteName (z->lowKey) + "-" + noteName (z->highKey)
                               + "  root " + noteName (z->rootKey) + "  vel " + juce::String (z->lowVelocity) + "-" + juce::String (z->highVelocity);
            }
            else
            {
                cards[1].line1 = n > 0 ? juce::String (n) + " zones" : juce::String ("No zones");
                cards[1].line2 = n > 0 ? "Select a zone to edit it" : juce::String();
            }
        }
        // SF2
        cards[2].tag   = "global";
        cards[2].line1 = "SoundFont player";
        cards[2].line2 = "Per-channel mix is in the SF2 tab";
        // Grain
        cards[3].tag   = "ch " + juce::String (proc.granularChannel.load());
        cards[3].line1 = proc.granularSourceName.isNotEmpty() ? proc.granularSourceName : juce::String ("No sample loaded");
        cards[3].line2 = juce::String();
        repaint();
    }

    XivaProcessor&      proc;
    MultisamplerEditor& multi;
    Sf2InstrumentWorkspace& sf2;
    std::vector<Card>   cards;
    std::array<grain_ui::Pill, 4> loadPills;
    grain_ui::Pill      lockPill;
    juce::Rectangle<int> titleArea;
    int highlighted = -1;
    std::unique_ptr<juce::FileChooser> chooser;

    // display data, refreshed on the timer
    Peaks slicerPeaks, grainPeaks;
    SampleData::SnapshotPtr slicerShown, grainShown;
    std::array<int, SliceManager::kMaxSlices> slicerStarts {}, slicerEnds {};
    std::array<juce::Colour, SliceManager::kMaxSlices> slicerColours {};
    int slicerNumSlices = 0, slicerFrames = 0, slicerSelected = -1;
    std::vector<Sf2PresetInfo> sf2Presets;
    int sf2Scroll = 0, sf2Tick = 0;
    static constexpr int kSf2RowH = 20;
};
