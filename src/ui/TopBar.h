#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "SharpCorners.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include "../PluginProcessor.h"
#include "../params/ParamIds.h"
#include "../sequencer/SequencerEngine.h"
#include "XivaLookAndFeel.h"

//==============================================================================
//  TopBar
//
//  Slim top bar for the Bench layout. It paints the bar, shows the current
//  mode and tempo, and hosts the two global sliders (pitch, volume), which are
//  bound straight to the same parameters the old control-frame knobs drive
//  (ParamIds::defaultPitch / ParamIds::masterVolume).
//
//  The transport (MiniTransportBar) and the UNDO / REDO / PANIC / settings row
//  (HeaderBar) are existing components that the editor places into the slots
//  computed by computeSlots(), so their behaviour is untouched.
//  Only shown while the Bench theme is active.
//==============================================================================
class TopBar final : public juce::Component,
                     private juce::Timer
{
public:
    /** Design height in layout units. */
    static constexpr int kDesignHeight = 44;

    struct Slots
    {
        juce::Rectangle<int> title, transport, bpm, position, link, locators, pitch, volume, buttons;
        float scale = 1.0f;
    };

    TopBar (XivaProcessor& p, SequencerEngine& seq)
        : processor (p), engine (seq)
    {
        for (auto* s : { &pitchSlider, &volumeSlider })
        {
            s->setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
            s->setRotaryParameters (juce::MathConstants<float>::pi * 1.25f, juce::MathConstants<float>::pi * 2.75f, true);
            s->setDoubleClickReturnValue (true, 0.0);
            s->setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
            s->setWantsKeyboardFocus (false);
            s->onValueChange = [this] { repaint(); };
            addAndMakeVisible (*s);
        }

        pitchAttach  = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
                           processor.apvts, ParamIds::defaultPitch, pitchSlider);
        volumeAttach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
                           processor.apvts, ParamIds::masterVolume, volumeSlider);

        // LINK is a real toggle (it used to be a read-only readout that only showed peers)
        linkButton.setClickingTogglesState (true);
        linkButton.setTooltip ("Toggle Ableton Link");
        linkButton.setColour (juce::TextButton::buttonColourId,   juce::Colours::transparentBlack);
        linkButton.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0x59ffab1a));
        linkButton.setColour (juce::TextButton::textColourOffId,  juce::Colours::white.withAlpha (0.7f));
        linkButton.setColour (juce::TextButton::textColourOnId,   juce::Colours::white);
#if XIVA_STANDALONE
        linkButton.onClick = [this] { processor.abletonLink.setEnabled (linkButton.getToggleState()); };
        addAndMakeVisible (linkButton);
#endif

        for (auto* f : { &leftLocatorLabel, &rightLocatorLabel })
        {
            f->setEditable (true, true, false);
            f->setJustificationType (juce::Justification::centred);
            f->setTooltip (juce::String::fromUTF8 ("Loop locator \xe2\x80\x94 click to type bars.beats.ticks"));
            f->onTextChange = [this] { applyLocatorEdit(); };
            addChildComponent (*f);   // shown by resized() once there is room
        }

        startTimerHz (10);
        timerCallback();
    }

    ~TopBar() override { stopTimer(); }

    void setModeTitle (const juce::String& t)
    {
        if (t != modeTitle) { modeTitle = t; repaint(); }
    }

    /** Where each piece sits, in the coordinates of `bounds` (the bar's bounds in its parent). */
    static Slots computeSlots (juce::Rectangle<int> bounds, float sf)
    {
        // Never wider than the bar allows: shrink everything if the window is narrow.
        const float s = juce::jmin (sf, (float) bounds.getWidth() / 1146.0f);   // +76: return-to-start and step-back buttons
        auto u = [s] (float v) { return juce::roundToInt (v * s); };

        Slots out;
        out.scale = s;
        auto row = bounds.reduced (u (12.0f), 0);
        const int h = bounds.getHeight();
        auto centred = [&] (juce::Rectangle<int> r, int itemH)
        {
            return r.withSizeKeepingCentre (r.getWidth(), juce::jmin (itemH, h - 4));
        };

        out.buttons   = centred (row.removeFromRight (u (232.0f)), u (30.0f));
        row.removeFromRight (u (14.0f));
        out.volume    = centred (row.removeFromRight (u (112.0f)), u (34.0f));
        row.removeFromRight (u (10.0f));
        out.pitch     = centred (row.removeFromRight (u (112.0f)), u (34.0f));
        row.removeFromRight (u (14.0f));
        out.title     = row.removeFromLeft (u (130.0f));
        row.removeFromLeft (u (8.0f));
        out.transport = centred (row.removeFromLeft (u (266.0f)), u (36.0f));
        row.removeFromLeft (u (10.0f));
        out.bpm       = centred (row.removeFromLeft (u (76.0f)), u (34.0f));
        out.position  = centred (row.removeFromLeft (u (84.0f)), u (34.0f));
        out.link      = centred (row.removeFromLeft (u (60.0f)), u (34.0f));
        // L/R loop locators live in the free space that is left; hidden if the window is too narrow.
        row.removeFromLeft (u (14.0f));
        if (row.getWidth() >= u (216.0f))
            out.locators = centred (row.removeFromLeft (u (216.0f)), u (34.0f));
        return out;
    }

    void resized() override
    {
        const auto sl = computeSlots (getLocalBounds(), scaleForHeight());
        slots = sl;
        pitchSlider .setBounds (knobRect (sl.pitch));
        volumeSlider.setBounds (knobRect (sl.volume));
        linkButton  .setBounds (sl.link);

        const auto lr = locatorRects (sl.locators, sl.scale);
        leftLocatorLabel .setBounds (lr.lField);
        rightLocatorLabel.setBounds (lr.rField);
        const bool showLocators = ! sl.locators.isEmpty();
        for (auto* f : { &leftLocatorLabel, &rightLocatorLabel })
        {
            f->setVisible (showLocators);
            f->setFont (XivaLookAndFeel::makeMonoFont (12.0f * sl.scale));
            f->setColour (juce::Label::textColourId,       getTheme().foreground);
            f->setColour (juce::Label::backgroundColourId, juce::Colours::white.withAlpha (0.06f));
        }
    }

    void paint (juce::Graphics& g) override
    {
        const auto& t = getTheme();
        const float s = slots.scale;

        g.setColour (t.waveformBg);
        g.fillRect (getLocalBounds());
        g.setColour (t.separator);
        g.fillRect (0, getHeight() - 1, getWidth(), 1);

        // Title + mode
        g.setColour (t.foreground);
        g.setFont (juce::Font (juce::FontOptions (15.0f * s, juce::Font::bold)));
        juce::String titleText = "XiVA";
        if (auto snap = processor.sampleData.getSnapshot())
            if (! snap->filePath.containsIgnoreCase ("XIVA_default.wav") && snap->filePath.isNotEmpty())
                titleText = juce::File (snap->filePath).getFileNameWithoutExtension();
        g.drawText (titleText, slots.title.withHeight (slots.title.getHeight() / 2 + juce::roundToInt (4 * s)),
                    juce::Justification::bottomLeft, false);
        g.setColour (t.foreground.withAlpha (0.55f));
        g.setFont (juce::Font (juce::FontOptions (10.5f * s)));
        g.drawText (modeTitle, slots.title.withTrimmedTop (slots.title.getHeight() / 2 + juce::roundToInt (4 * s)),
                    juce::Justification::topLeft, false);

        // Transport pill: one rounded capsule behind the transport buttons and the readouts.
        {
            const int padX = juce::roundToInt (6.0f * s);
            auto pill = slots.transport.getUnion (slots.link);
            if (! slots.locators.isEmpty()) pill = pill.getUnion (slots.locators);
            pill = pill.expanded (padX, juce::roundToInt (4.0f * s));
            pill = pill.constrainedWithin (getLocalBounds().reduced (0, 2));
            g.setColour (t.button);
            xivaSharp::fill (g, pill.toFloat(), pill.getHeight() * 0.5f);
        }

        // Tempo readout
        g.setColour (t.foreground.withAlpha (0.55f));
        g.setFont (juce::Font (juce::FontOptions (9.5f * s)));
        g.drawText ("TEMPO", slots.bpm.withHeight (slots.bpm.getHeight() / 2), juce::Justification::bottomLeft, false);
        g.setColour (t.foreground);
        g.setFont (juce::Font (juce::FontOptions (14.0f * s)));
        g.drawText (bpmText, slots.bpm.withTrimmedTop (slots.bpm.getHeight() / 2), juce::Justification::topLeft, false);

        // Position + Link readouts
        auto readout = [&] (const juce::Rectangle<int>& r, const juce::String& label, const juce::String& value, juce::Colour col)
        {
            g.setColour (t.foreground.withAlpha (0.55f));
            g.setFont (juce::Font (juce::FontOptions (9.5f * s)));
            g.drawText (label, r.withHeight (r.getHeight() / 2), juce::Justification::bottomLeft, false);
            g.setColour (col);
            g.setFont (XivaLookAndFeel::makeMonoFont (13.0f * s));
            g.drawText (value, r.withTrimmedTop (r.getHeight() / 2), juce::Justification::topLeft, false);
        };
        readout (slots.position, "POSITION", posText, t.foreground);

        // Loop locator captions (the editable fields themselves are child components)
        if (! slots.locators.isEmpty())
        {
            const auto lr = locatorRects (slots.locators, s);
            g.setColour (t.foreground.withAlpha (0.55f));
            g.setFont (juce::Font (juce::FontOptions (10.0f * s)));
            g.drawText ("L", lr.lCap, juce::Justification::centred, false);
            g.drawText ("R", lr.rCap, juce::Justification::centred, false);
        }

        // Slider captions
        auto caption = [&] (const juce::Rectangle<int>& r, const juce::String& label, const juce::String& value)
        {
            auto text = r.withTrimmedRight (knobRect (r).getWidth() + juce::roundToInt (6.0f * s));
            g.setColour (t.foreground.withAlpha (0.75f));
            g.setFont (juce::Font (juce::FontOptions (13.0f * s, juce::Font::bold)));
            g.drawText (label, text.withHeight (text.getHeight() / 2 + juce::roundToInt (2.0f * s)), juce::Justification::bottomRight, false);
            g.setColour (t.foreground);
            g.setFont (juce::Font (juce::FontOptions (14.0f * s)));
            g.drawText (value, text.withTrimmedTop (text.getHeight() / 2 + juce::roundToInt (2.0f * s)), juce::Justification::topRight, false);
        };
        const double pv = pitchSlider.getValue(), vv = volumeSlider.getValue();
        caption (slots.pitch,  "PITCH", (pv >= 0.0 ? "+" : "") + juce::String ((int) std::round (pv)) + " st");
        caption (slots.volume, "VOL",   (vv >= 0.0 ? "+" : "") + juce::String (vv, 1) + " dB");
    }

private:
    /** The knob is a square on the right of its slot; the label and value sit to its left. */
    static juce::Rectangle<int> knobRect (juce::Rectangle<int> slot)
    {
        const int side = juce::jmin (slot.getHeight(), slot.getWidth() / 2);
        return slot.removeFromRight (side).withSizeKeepingCentre (side, side);
    }

    float scaleForHeight() const noexcept { return (float) getHeight() / (float) kDesignHeight; }

    // ── L/R loop locators (same bars.beats.ticks fields as the arranger's transport) ──
    struct LocatorRects { juce::Rectangle<int> lCap, lField, rCap, rField; };
    static LocatorRects locatorRects (juce::Rectangle<int> slot, float s)
    {
        auto u = [s] (float v) { return juce::roundToInt (v * s); };
        LocatorRects r;
        r.lCap   = slot.removeFromLeft (u (14.0f));
        r.lField = slot.removeFromLeft (u (90.0f));
        slot.removeFromLeft (u (8.0f));
        r.rCap   = slot.removeFromLeft (u (14.0f));
        r.rField = slot.removeFromLeft (u (90.0f));
        return r;
    }

    static juce::String formatLocator (int64_t tick)
    {
        const int64_t ppq = MidiClip::kPPQ;
        const int64_t t   = juce::jmax<int64_t> (0, tick);
        return juce::String ((int) (t / (ppq * 4)) + 1).paddedLeft ('0', 3) + "."
             + juce::String ((int) ((t / ppq) % 4) + 1).paddedLeft ('0', 2) + "."
             + juce::String ((int) (t % ppq)).paddedLeft ('0', 3);
    }

    /** "bar.beat.tick" -> ticks, or -1 if it isn't one. */
    static int64_t parseLocator (const juce::String& text)
    {
        const auto parts = juce::StringArray::fromTokens (text.trim().removeCharacters ("LRlr "), ".", "");
        if (parts.size() != 3) return -1;
        const int bar = parts[0].getIntValue(), beat = parts[1].getIntValue(), tick = parts[2].getIntValue();
        if (bar < 1 || beat < 1 || beat > 4 || tick < 0 || tick >= MidiClip::kPPQ) return -1;
        return ((int64_t) (bar - 1) * 4 + (beat - 1)) * MidiClip::kPPQ + tick;
    }

    void applyLocatorEdit()
    {
        const auto l = parseLocator (leftLocatorLabel.getText());
        const auto r = parseLocator (rightLocatorLabel.getText());
        if (l < 0 || r < 0) return;   // not a position: the timer puts the real value back
        engine.setLoopRange (l, juce::jmax<int64_t> (r, l + (int64_t) MidiClip::kPPQ));
    }

    void timerCallback() override
    {
        const auto txt = juce::String (engine.getBpm(), 1);
        const double beats = juce::jmax (0.0, engine.getPlayheadBeats());
        const int bar = (int) (beats / 4.0) + 1, beat = (int) beats % 4 + 1, sub = (int) ((beats - std::floor (beats)) * 4.0) + 1;
        const auto pos = juce::String (bar).paddedLeft ('0', 3) + "." + juce::String (beat) + "." + juce::String (sub);
#if XIVA_STANDALONE
        const int pc = processor.abletonLink.getPeerCount();
#else
        const int pc = 0;   // Ableton Link only exists in the standalone build
#endif
#if XIVA_STANDALONE
        const bool linkOn = processor.abletonLink.isEnabled();
#else
        const bool linkOn = false;
#endif
        const auto lnk = pc > 0 ? juce::String (pc) + (pc == 1 ? " peer" : " peers") : juce::String ("off");
        const auto lbl = pc > 0 ? "LINK " + juce::String (pc) : juce::String ("LINK");
        if (linkButton.getButtonText() != lbl) linkButton.setButtonText (lbl);
        if (linkButton.getToggleState() != linkOn) linkButton.setToggleState (linkOn, juce::dontSendNotification);
        if (! leftLocatorLabel.isBeingEdited())
        {
            const auto lt = formatLocator (engine.getLoopStartTick());
            if (leftLocatorLabel.getText() != lt) leftLocatorLabel.setText (lt, juce::dontSendNotification);
        }
        if (! rightLocatorLabel.isBeingEdited())
        {
            const auto rt = formatLocator (engine.getLoopEndTick());
            if (rightLocatorLabel.getText() != rt) rightLocatorLabel.setText (rt, juce::dontSendNotification);
        }

        if (txt != bpmText || pos != posText || lnk != linkText)
        { bpmText = txt; posText = pos; linkText = lnk; peers = pc; repaint(); }
    }

    XivaProcessor& processor;
    SequencerEngine& engine;

    juce::Slider pitchSlider, volumeSlider;
    juce::TextButton linkButton { "LINK" };
    juce::Label leftLocatorLabel, rightLocatorLabel;   // loop range, editable (bars.beats.ticks)
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> pitchAttach, volumeAttach;

    juce::String modeTitle { "Slicer" };
    juce::String bpmText   { "120.0" };
    juce::String posText   { "001.1.1" };
    juce::String linkText  { "off" };
    int          peers     = 0;
    Slots slots;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TopBar)
};
