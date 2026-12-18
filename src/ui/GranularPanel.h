#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "SharpCorners.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include "../PluginProcessor.h"
#include "XivaLookAndFeel.h"
#include "GranularPresets.h"

//==============================================================================
//  Granular player UI - original XIVA look: dark cards with hairline borders,
//  amber accent, condensed caps labels, pill buttons and arc knobs.
//==============================================================================
namespace grain_ui
{
    inline juce::Colour bg()      { return juce::Colour (0xff1b1a17); }
    inline juce::Colour card()    { return juce::Colour (0xff12110f); }
    inline juce::Colour well()    { return juce::Colour (0xff0d0c0b); }
    inline juce::Colour line()    { return juce::Colour (0xff2c2a25); }
    inline juce::Colour track()   { return juce::Colour (0xff2c2a25); }
    inline juce::Colour amber()   { return juce::Colour (0xffffab1a); }
    inline juce::Colour text()    { return juce::Colour (0xffe6e3dc); }
    inline juce::Colour dim()     { return juce::Colour (0xff8d897f); }
    inline juce::Colour faint()   { return juce::Colour (0xff5e5a52); }
    inline juce::Colour alert()   { return juce::Colour (0xffe8602c); }
    inline juce::Font   caps (float h) { return XivaLookAndFeel::makeFont (h, false); }
    inline juce::Font   capsBold (float h) { return XivaLookAndFeel::makeFont (h, true); }

    //----------------------------------------------------------------------------------
    /** Rounded pill: momentary or toggle, drawn in the amber/dark style. */
    class Pill final : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        std::function<void()> onClick;
        bool toggled = false;
        juce::String label;

        void setLabel (const juce::String& t) { label = t; repaint(); }
        void setToggled (bool b) { if (toggled != b) { toggled = b; repaint(); } }

        void paint (juce::Graphics& g) override
        {
            auto r = getLocalBounds().toFloat().reduced (0.5f);
            const bool on = toggled;
            g.setColour (on ? amber() : (down ? juce::Colour (0xff2a2823) : (hover ? juce::Colour (0xff211f1b) : juce::Colour (0xff191815))));
            xivaSharp::fill (g, r, 8.0f);
            g.setColour (on ? amber() : line());
            xivaSharp::draw (g, r, 8.0f, 1.0f);
            g.setColour (on ? juce::Colour (0xff1a1200) : text());
            g.setFont (capsBold (juce::jmax (11.0f, (float) getHeight() * 0.44f)));
            g.drawText (label.toUpperCase(), getLocalBounds().reduced (8, 0), juce::Justification::centred);
        }
        void mouseEnter (const juce::MouseEvent&) override { hover = true;  repaint(); }
        void mouseExit  (const juce::MouseEvent&) override { hover = false; down = false; repaint(); }
        void mouseDown  (const juce::MouseEvent&) override { down = true; repaint(); }
        void mouseUp    (const juce::MouseEvent& e) override
        {
            const bool fire = down && getLocalBounds().contains (e.getPosition());
            down = false; repaint();
            if (fire && onClick) onClick();
        }
    private:
        bool hover = false, down = false;
    };

    //----------------------------------------------------------------------------------
    /** Arc knob: drag up/down (Shift = fine), wheel, double-click to reset. */
    class Knob final : public juce::Component
    {
    public:
        Knob (const juce::String& labelText, std::atomic<float>& target, double lo, double hi,
              double defaultValue, const juce::String& suffix, int decimals, double skewMid = -1.0, bool bipolar = false)
            : label (labelText), tgt (target), range (lo, hi), def (defaultValue), unit (suffix),
              dp (decimals), centred (bipolar)
        {
            if (skewMid > 0.0) range.setSkewForCentre (lo + (hi - lo) * skewMid);
            value = target.load();
            setMouseCursor (juce::MouseCursor::UpDownResizeCursor);
        }

        std::function<void()> onChange;
        std::function<void()> onRightClick;
        void setArmed (bool a) { if (a != armed) { armed = a; repaint(); } }

        double getValue() const noexcept { return value; }
        void setValue (double v, bool notify)
        {
            v = juce::jlimit (range.start, range.end, v);
            if (v == value) return;
            value = v;
            if (notify) { tgt.store ((float) v); if (onChange) onChange(); }
            repaint();
        }
        bool isDragging() const noexcept { return dragging; }
        void syncFromTarget() { setValue ((double) tgt.load(), false); }

        void paint (juce::Graphics& g) override
        {
            auto b = getLocalBounds();
            const int labelH = juce::jlimit (12, 20, b.getHeight() / 7);
            const int valueH = labelH + 2;

            g.setColour (armed ? juce::Colour (0xffff5a3c) : dim());
            g.setFont (caps ((float) labelH * 0.92f));
            g.drawText (armed ? juce::String ("LEARN") : label, b.removeFromTop (labelH), juce::Justification::centred);

            auto valueArea = b.removeFromBottom (valueH);
            g.setColour (dragging || hover ? juce::Colour (0xffffc95a) : amber());
            g.setFont (juce::Font (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), (float) labelH * 0.86f, juce::Font::plain)));
            g.drawText (formatted(), valueArea, juce::Justification::centred);

            const float d  = (float) juce::jmin (juce::jmin (b.getWidth() - 6, b.getHeight() - 2), 96);
            if (d < 16.0f) return;
            const auto c   = b.toFloat().getCentre();
            const float R  = d * 0.5f;
            const float th = juce::jmax (3.0f, d * 0.085f);
            const float ra = R - th * 0.5f;
            const float a0 = juce::MathConstants<float>::pi * 1.25f;                // -135 deg from top, clockwise
            const float a1 = a0 + juce::MathConstants<float>::pi * 1.5f;
            const float norm = (float) range.convertTo0to1 (value);
            const float av = a0 + (a1 - a0) * norm;

            juce::Path trackP;
            trackP.addCentredArc (c.x, c.y, ra, ra, 0.0f, a0, a1, true);
            g.setColour (track());
            g.strokePath (trackP, juce::PathStrokeType (th, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

            const float from = centred ? a0 + (a1 - a0) * (float) range.convertTo0to1 (def) : a0;
            if (std::abs (av - from) > 0.01f)
            {
                juce::Path fill;
                fill.addCentredArc (c.x, c.y, ra, ra, 0.0f, juce::jmin (from, av), juce::jmax (from, av), true);
                g.setColour (amber());
                g.strokePath (fill, juce::PathStrokeType (th, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            }

            const float cap = ra - th * 1.2f;
            g.setColour (juce::Colour (0xff1d1b18));
            g.fillEllipse (c.x - cap, c.y - cap, cap * 2.0f, cap * 2.0f);
            g.setColour (line());
            g.drawEllipse (c.x - cap, c.y - cap, cap * 2.0f, cap * 2.0f, 1.0f);

            const float sx = std::sin (av), sy = -std::cos (av);
            g.setColour (text());
            g.drawLine (c.x + sx * cap * 0.35f, c.y + sy * cap * 0.35f,
                        c.x + sx * cap * 0.88f, c.y + sy * cap * 0.88f, juce::jmax (2.0f, d * 0.03f));
        }

        void mouseEnter (const juce::MouseEvent&) override { hover = true;  repaint(); }
        void mouseExit  (const juce::MouseEvent&) override { hover = false; repaint(); }
        void mouseDown (const juce::MouseEvent& e) override
        {
            if (e.mods.isPopupMenu()) { if (onRightClick) onRightClick(); return; }
            dragging = true; dragStartNorm = range.convertTo0to1 (value); dragStartY = e.y; repaint();
        }
        void mouseDrag (const juce::MouseEvent& e) override
        {
            const double sens = e.mods.isShiftDown() ? 900.0 : 180.0;
            const double n = juce::jlimit (0.0, 1.0, dragStartNorm + (double) (dragStartY - e.y) / sens);
            setValue (snap (range.convertFrom0to1 (n)), true);
        }
        void mouseUp (const juce::MouseEvent&) override { dragging = false; repaint(); }
        void mouseDoubleClick (const juce::MouseEvent&) override { setValue (def, true); }
        void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& w) override
        {
            const double n = juce::jlimit (0.0, 1.0, range.convertTo0to1 (value) + (double) w.deltaY * 0.15);
            setValue (snap (range.convertFrom0to1 (n)), true);
        }

    private:
        double snap (double v) const { const double q = std::pow (10.0, (double) dp); return std::round (v * q) / q; }
        juce::String formatted() const
        {
            return juce::String (value, dp) + unit;
        }

        juce::String label;
        std::atomic<float>& tgt;
        juce::NormalisableRange<double> range;
        double def, value = 0.0, dragStartNorm = 0.0;
        juce::String unit;
        int dp = 2, dragStartY = 0;
        bool centred = false, dragging = false, hover = false, armed = false;
    };
}

//==============================================================================
//  GranularPanel - the granular player's tab / window content.
//
//  Layout: source bar | waveform with the live grain cloud + side cards (grain shape,
//  voices) | three compact knob cards | playable keys.
//==============================================================================
class GranularPanel final : public juce::Component, private juce::Timer
{
public:
    /** When set, the Load button calls this (the host opens its own file browser) instead of a system dialog. */
    std::function<void()> onBrowse;

    explicit GranularPanel (XivaProcessor& p) : proc (p)
    {
        using namespace grain_ui;
        auto& g = proc.granular.params;

        loadPill.setLabel ("Load file...");
        loadPill.onClick = [this]
        {
            if (onBrowse) { onBrowse(); return; }   // host opens the XIVA file browser
            chooser = std::make_unique<juce::FileChooser> ("Choose a sample for the granular player", juce::File(),
                                                           "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg;*.m4a");
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                  [this] (const juce::FileChooser& fc)
                                  {
                                      const auto f = fc.getResult();
                                      if (f.existsAsFile()) { proc.loadGranularFile (f); rebuildPeaks(); repaint(); }
                                  });
        };
        slicerPill.setLabel ("Slicer sample");
        slicerPill.setTooltip ("Use the sample that is loaded in the slicer");
        slicerPill.onClick = [this] { proc.useSlicerSampleForGranular(); rebuildPeaks(); repaint(); };
        channelPill.setTooltip ("The granular player always answers on this MIDI channel. While this tab is open it also "
                                "plays from the live keyboard on channel 1.");
        channelPill.onClick = [this] { showChannelMenu(); };
        channelPill.setLabel ("CH " + juce::String (proc.granularChannel.load()));
        presetBox.setTextWhenNothingSelected ("Presets");
        presetBox.setTooltip ("Factory and saved grain presets (grain character + window shape)");
        presetBox.onChange = [this] { onPresetChosen(); };
        rebuildPresetBox();
        for (auto* c : { &loadPill, &slicerPill, &channelPill }) addAndMakeVisible (*c);
        addAndMakeVisible (presetBox);

        auto add = [this] (int idx, const char* label, std::atomic<float>& t, double lo, double hi, double def,
                           const char* unit, int dp, double skewMid = -1.0, bool bipolar = false)
        {
            knobs[(size_t) idx] = std::make_unique<Knob> (label, t, lo, hi, def, unit, dp, skewMid, bipolar);
            knobs[(size_t) idx]->onChange = [this, idx]
            {
                if (idx == kShape) applyShapeKnob();
                repaint (waveCard); repaint (shapeCard);
            };
            knobs[(size_t) idx]->onRightClick = [this, idx]
            {
                const int slot = granularSlotFor ((GranularLearnField) idx);
                juce::PopupMenu m;
                m.addItem (1, "MIDI Learn");
                m.addItem (2, "Clear MIDI mapping");
                m.addItem (3, "Cancel learn");
                m.showMenuAsync (juce::PopupMenu::Options(), [this, slot] (int r)
                {
                    if (r == 1) proc.midiLearn.armLearn (slot);
                    else if (r == 2) proc.midiLearn.clearMapping (slot);
                    else if (r == 3) proc.midiLearn.cancelLearn();
                });
            };
            addAndMakeVisible (*knobs[(size_t) idx]);
        };
        add (kPosition, "POSITION", g.position,  0.0, 1.0,    0.25, "",     2);
        add (kScan,     "SCAN",     g.scan,      -2.0, 2.0,   0.0,  " x",   2, -1.0, true);
        add (kJitter,   "JITTER",   g.jitter,    0.0, 1.0,    0.05, "",     2);
        add (kSize,     "SIZE",     g.grainMs,   5.0, 500.0,  80.0, " ms",  0, 0.4);
        add (kDensity,  "DENSITY",  g.density,   1.0, 100.0,  20.0, " /s",  1, 0.5);
        add (kPitch,    "PITCH",    g.tuneSemis, -24.0, 24.0, 0.0,  " st",  2, -1.0, true);
        add (kSpread,   "SPREAD",   g.spread,    0.0, 1.0,    0.0,  "",     2);
        add (kShape,    "SHAPE",    g.shape,     0.0, 1.0,    0.0,  "",     2);
        add (kStereo,   "STEREO",   g.stereo,    0.0, 1.0,    0.3,  "",     2);
        add (kAttack,   "ATTACK",   g.attackMs,  0.0, 2000.0, 10.0, " ms",  0, 0.35);
        add (kRelease,  "RELEASE",  g.releaseMs, 5.0, 5000.0, 250.0," ms",  0, 0.35);
        add (kVolume,   "VOLUME",   g.volumeDb,  -60.0, 12.0, -6.0, " dB",  1);
        add (kPan,      "PAN",      g.pan,       -1.0, 1.0,   0.0,  "",     2, -1.0, true);

        setSize (820, 520);
        proc.refreshGranularSource();
        rebuildPeaks();
        for (auto& k : knobs) k->syncFromTarget();
        startTimerHz (30);
    }

    ~GranularPanel() override
    {
        stopTimer();
        if (heldKey >= 0) proc.granular.uiNote (heldKey, false);
    }

    void paint (juce::Graphics& g) override
    {
        using namespace grain_ui;
        g.fillAll (bg());

        auto drawCard = [&] (juce::Rectangle<int> r, juce::Colour fill)
        {
            g.setColour (fill);
            xivaSharp::fill (g, r.toFloat(), 10.0f);
            g.setColour (line());
            xivaSharp::draw (g, r.toFloat().reduced (0.5f), 10.0f, 1.0f);
        };
        drawCard (headCard, card());
        drawCard (waveCard, well());
        drawCard (shapeCard, card());
        drawCard (voiceCard, card());
        drawCard (keysCard, card());
        for (auto& c : knobCards) drawCard (c.area, card());

        paintHeader (g);
        paintWave (g);
        paintShape (g);
        paintVoices (g);
        paintKeys (g);

        for (auto& c : knobCards)
        {
            g.setColour (dim());
            g.setFont (capsBold (juce::jmax (11.0f, (float) c.titleH * 0.72f)));
            g.drawText (c.title, c.area.getX() + 14, c.area.getY() + 6, c.area.getWidth() - 28, c.titleH,
                        juce::Justification::centredLeft);
        }

        // footer: channel conflict warning
        const int gc = proc.granularChannel.load();
        const uint32_t bit = 1u << gc;
        juce::String warn;
        if (proc.sfPlayerChannelMask.load() & bit)            warn = "CHANNEL " + juce::String (gc) + " IS ALSO USED BY THE SF2 PLAYER";
        else if (proc.chromaticSliceChannelMask.load() & bit) warn = "CHANNEL " + juce::String (gc) + " IS ALSO USED BY A CHROMATIC SLICE";
        else if (proc.sfzPlayer2ChannelMask.load() & bit)     warn = "CHANNEL " + juce::String (gc) + " IS ALSO USED BY THE MULTISAMPLER";
        if (warn.isNotEmpty())
        {
            g.setColour (alert());
            g.setFont (caps (12.0f));
            g.drawText (warn, footer, juce::Justification::centredLeft);
        }
    }

    void resized() override
    {
        const int w = getWidth(), h = getHeight();
        const int m = juce::jmax (10, w / 90), gap = juce::jmax (8, m * 3 / 4);
        auto r = getLocalBounds().reduced (m);

        footer = r.removeFromBottom (warnH());
        r.removeFromBottom (2);

        headCard = r.removeFromTop (juce::jlimit (50, 70, h / 12));
        r.removeFromTop (gap);

        keysCard = r.removeFromBottom (juce::jlimit (70, 110, h / 9));
        r.removeFromBottom (gap);

        const int ctlH = juce::jlimit (140, 200, h / 5);
        auto ctl = r.removeFromBottom (ctl_h (ctlH));
        r.removeFromBottom (gap);

        // stage
        const int sideW = juce::jlimit (200, 320, w / 5);
        auto side = r.removeFromRight (sideW);
        r.removeFromRight (gap);
        waveCard = r;
        shapeCard = side.removeFromTop (juce::jlimit (110, 170, side.getHeight() * 2 / 5));
        side.removeFromTop (gap);
        voiceCard = side;

        // header pills (right aligned)
        {
            auto hr = headCard.reduced (14, juce::jmax (9, headCard.getHeight() / 5));
            const int pw = juce::jlimit (96, 170, w / 9);
            channelPill.setBounds (hr.removeFromRight (pw - 20)); hr.removeFromRight (8);
            slicerPill.setBounds  (hr.removeFromRight (pw + 10)); hr.removeFromRight (8);
            loadPill.setBounds    (hr.removeFromRight (pw));
            hr.removeFromRight (8);
            presetBox.setBounds   (hr.removeFromRight (pw + 40));
        }

        // knob cards: SOURCE (3) | GRAIN (6) | ENVELOPE / OUTPUT (4)
        knobCards.clear();
        const int titleH = 18;
        const int total = ctl.getWidth() - 2 * gap;
        const int w1 = total * 3 / 13, w2 = total * 6 / 13, w3 = total - w1 - w2;
        auto place = [&] (const juce::String& title, int width, std::initializer_list<int> idx)
        {
            auto a = ctl.removeFromLeft (width);
            ctl.removeFromLeft (gap);
            knobCards.push_back ({ title, a, titleH });
            auto inner = a.reduced (8, 4);
            inner.removeFromTop (titleH);
            const int cw = inner.getWidth() / (int) idx.size();
            int x = inner.getX();
            for (int i : idx) { knobs[(size_t) i]->setBounds (x, inner.getY(), cw, inner.getHeight()); x += cw; }
        };
        place ("SOURCE",            w1, { kPosition, kScan, kJitter });
        place ("GRAIN",             w2, { kSize, kDensity, kPitch, kSpread, kShape, kStereo });
        place ("ENVELOPE / OUTPUT", w3, { kAttack, kRelease, kVolume, kPan });
    }

    //--------------------------------------------------------------------------------
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (shapePlot().expanded (10, 10).contains (e.getPosition()))
        {
            auto& pr = proc.granular.params;
            if (! pr.winCustom.load())
                applyShapeKnob();                     // start editing from the classic window
            int best = -1; float bd = 18.0f;
            for (int i = 0; i < 3; ++i)
            {
                const float d = shapePointPos (i).getDistanceFrom (e.position);
                if (d < bd) { bd = d; best = i; }
            }
            shapeDragPoint = best;
            dragMode = best >= 0 ? DragShape : DragNone;
            repaint (shapeCard);
            return;
        }
        if (keysInner().contains (e.getPosition())) { dragMode = DragKeys; playKeyAt (e.getPosition()); return; }
        if (waveInner().contains (e.getPosition())) { dragMode = DragPosition; setPositionFromMouse (e); return; }
        dragMode = DragNone;
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (dragMode == DragShape && shapeDragPoint >= 0)
        {
            auto plot = shapePlot().toFloat();
            auto& pr = proc.granular.params;
            const int i = shapeDragPoint;
            const float lo = i == 0 ? 0.02f : pr.winX[i - 1].load() + 0.02f;
            const float hi = i == 2 ? 0.98f : pr.winX[i + 1].load() - 0.02f;
            pr.winX[i].store (juce::jlimit (lo, juce::jmax (lo, hi), (e.position.x - plot.getX()) / plot.getWidth()));
            pr.winY[i].store (juce::jlimit (0.0f, 1.0f, (plot.getBottom() - e.position.y) / plot.getHeight()));
            pr.winCustom.store (true);
            pr.winSerial.fetch_add (1u, std::memory_order_release);
            repaint (shapeCard);
            return;
        }
        if (dragMode == DragPosition) setPositionFromMouse (e);
        else if (dragMode == DragKeys) playKeyAt (e.getPosition());
    }
    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (shapePlot().expanded (10, 10).contains (e.getPosition()))
        {
            // back to the classic smooth window
            auto& pr = proc.granular.params;
            pr.shape.store (0.0f);
            pr.winCustom.store (false);
            pr.winSerial.fetch_add (1u, std::memory_order_release);
            if (knobs[(size_t) kShape] != nullptr) knobs[(size_t) kShape]->syncFromTarget();
            repaint (shapeCard);
        }
    }
    void mouseUp (const juce::MouseEvent&) override
    {
        if (dragMode == DragShape) { shapeDragPoint = -1; repaint (shapeCard); }
        if (dragMode == DragKeys && heldKey >= 0) { proc.granular.uiNote (heldKey, false); heldKey = -1; repaint (keysCard); }
        dragMode = DragNone;
    }

private:
    enum { kPosition, kScan, kJitter, kSize, kDensity, kPitch, kSpread, kShape, kStereo, kAttack, kRelease, kVolume, kPan, kNumKnobs };
    enum Drag { DragNone, DragPosition, DragKeys, DragShape };
    int shapeDragPoint = -1;
    int lastPresetId = 0;
    static constexpr int kFirstKey = 36, kWhiteKeys = 28;   // C2 .. B5

    struct KnobCard { juce::String title; juce::Rectangle<int> area; int titleH; };

    static int ctl_h (int v) noexcept { return v; }
    static int warnH() noexcept { return 16; }

    juce::Rectangle<int> waveInner() const { return waveCard.reduced (10, 8); }
    juce::Rectangle<int> keysInner() const { return keysCard.reduced (10, 0).withTrimmedTop (22).withTrimmedBottom (8); }

    //── header ────────────────────────────────────────────────────────────────────
    void paintHeader (juce::Graphics& g)
    {
        using namespace grain_ui;
        auto r = headCard.reduced (18, 0);
        const int titleW = juce::jmax (110, r.getHeight() * 2);
        g.setColour (amber());
        g.setFont (capsBold ((float) r.getHeight() * 0.40f));
        g.drawText ("GRANULAR", r.getX(), r.getY() + 6, titleW, r.getHeight() / 2, juce::Justification::bottomLeft);
        g.setColour (dim());
        g.setFont (caps ((float) r.getHeight() * 0.22f));
        g.drawText ("PLAYER", r.getX(), r.getCentreY() + 1, titleW, r.getHeight() / 2 - 6, juce::Justification::topLeft);

        const int sx = r.getX() + titleW + 14;
        g.setColour (line());
        g.fillRect (sx - 8, headCard.getY() + 12, 1, headCard.getHeight() - 24);

        const int srcRight = loadPill.getX() - 16;
        if (srcRight > sx + 40)
        {
            g.setColour (dim());
            g.setFont (caps ((float) r.getHeight() * 0.21f));
            g.drawText ("SOURCE", sx, headCard.getY() + 6, srcRight - sx, r.getHeight() / 2 - 2, juce::Justification::bottomLeft);

            const auto name = proc.granularSourceName.isNotEmpty() ? proc.granularSourceName
                            : juce::String (proc.granularSourceMode == 1 ? "(slicer sample - none loaded)" : "(no file)");
            g.setColour (text());
            g.setFont (juce::Font (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), (float) r.getHeight() * 0.26f, juce::Font::plain)));
            auto l1 = name;
            if (durationSec > 0.0) l1 << "   " << juce::String (durationSec, 2) << " s";
            g.drawText (l1, sx, headCard.getCentreY() + 1, srcRight - sx, r.getHeight() / 2 - 4,
                        juce::Justification::topLeft, true);
        }
    }

    //── waveform + grain cloud ────────────────────────────────────────────────────
    void paintWave (juce::Graphics& g)
    {
        using namespace grain_ui;
        const auto inner = waveInner();
        const int rulerH = 20;

        if (peaks.empty())
        {
            g.setColour (faint());
            g.setFont (caps (juce::jmax (13.0f, (float) inner.getHeight() * 0.07f)));
            g.drawText ("LOAD A FILE, OR LOAD A SAMPLE IN THE SLICER AND PRESS \"SLICER SAMPLE\"", inner, juce::Justification::centred);
            return;
        }

        const auto area = inner.withTrimmedBottom (rulerH);
        const float midY  = (float) area.getCentreY();
        const float halfH = (float) area.getHeight() * 0.46f;
        const int   n     = (int) peaks.size();
        auto& pr = proc.granular.params;
        const float pos = pr.position.load(), jit = pr.jitter.load();
        const float W = (float) area.getWidth();
        const float x0 = (float) area.getX() + juce::jlimit (0.0f, 1.0f, pos - jit) * W;
        const float x1 = (float) area.getX() + juce::jlimit (0.0f, 1.0f, pos + jit) * W;
        const float xp = (float) area.getX() + pos * W;

        // Standard waveform: solid peaks, jitter range + position line, live grain tick.
        g.setColour (alert().withAlpha (0.25f));
        g.fillRect (x0, (float) area.getY(), juce::jmax (1.0f, x1 - x0), (float) area.getHeight());

        g.setColour (amber().withAlpha (0.85f));
        for (int x = 0; x < area.getWidth(); ++x)
        {
            const auto& pk = peaks[(size_t) juce::jlimit (0, n - 1, x * n / juce::jmax (1, area.getWidth()))];
            const float top = midY - juce::jmax (1.0f, pk.second * halfH);
            const float bot = midY + juce::jmax (1.0f, -pk.first * halfH);
            g.drawVerticalLine (area.getX() + x, top, bot);
        }

        g.setColour (alert());
        g.fillRect (xp - 1.0f, (float) area.getY(), 2.0f, (float) area.getHeight());

        if (proc.granular.getActiveVoiceCount() > 0)
        {
            const float xg = (float) area.getX() + proc.granular.getDisplayPosition() * W;
            g.setColour (juce::Colour (0xffffe9b8));
            g.fillRect (xg - 0.5f, (float) area.getY(), 1.0f, (float) area.getHeight());
        }

        // time ruler
        g.setColour (faint());
        g.setFont (juce::Font (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), 11.0f, juce::Font::plain)));
        const int ry = inner.getBottom() - rulerH + 2;
        g.fillRect (inner.getX(), ry, inner.getWidth(), 1);
        for (int t = 0; t <= 4; ++t)
        {
            const int tx = inner.getX() + t * (inner.getWidth() - 1) / 4;
            g.fillRect (tx, ry, 1, 4);
            const auto lab = juce::String (durationSec * (double) t / 4.0, 2) + "s";
            const int lx = t == 0 ? tx : t == 4 ? tx - 80 : tx - 40;
            g.drawText (lab, lx, ry + 4, 80, 14, t == 0 ? juce::Justification::centredLeft
                                                         : t == 4 ? juce::Justification::centredRight : juce::Justification::centred);
        }

        g.setColour (faint());
        g.setFont (caps (11.0f));
        g.drawText ("CLICK OR DRAG TO SET THE POSITION", inner.getX() + 6, inner.getY(), 260, 14, juce::Justification::centredLeft);
    }

    //── grain shape card ──────────────────────────────────────────────────────────
    juce::Rectangle<int> shapePlot() const
    {
        auto r = shapeCard.reduced (14, 10);
        r.removeFromTop (16);
        r.removeFromBottom (16);
        return r.reduced (0, 4);
    }

    juce::Point<float> shapePointPos (int i) const
    {
        auto plot = shapePlot().toFloat();
        auto& pr = proc.granular.params;
        return { plot.getX() + pr.winX[i].load() * plot.getWidth(),
                 plot.getBottom() - pr.winY[i].load() * plot.getHeight() };
    }

    /** SHAPE knob = quick preset for the window curve: writes the three points from the knob value. */
    void applyShapeKnob()
    {
        auto& pr = proc.granular.params;
        float xi[3], yi[3];
        grainwin::fromShapeKnob (pr.shape.load(), xi, yi);
        for (int i = 0; i < 3; ++i) { pr.winX[i].store (xi[i]); pr.winY[i].store (yi[i]); }
        pr.winCustom.store (true);
        pr.winSerial.fetch_add (1u, std::memory_order_release);
    }

    void paintShape (juce::Graphics& g)
    {
        using namespace grain_ui;
        auto r = shapeCard.reduced (14, 10);
        g.setColour (dim());
        g.setFont (caps (12.0f));
        auto titleRow = r.removeFromTop (16);
        g.drawText ("GRAIN SHAPE", titleRow, juce::Justification::centredLeft);

        auto& pr = proc.granular.params;
        const bool custom = pr.winCustom.load();
        g.setColour (faint());
        g.drawText (custom ? "CUSTOM  -  DRAG THE POINTS" : "DRAG A POINT TO EDIT", titleRow, juce::Justification::centredRight);

        const float shape = pr.shape.load();
        const float alpha = juce::jmap (shape, 1.0f, 0.08f);          // same mapping the player uses (classic window)
        const float ms = pr.grainMs.load(), dens = pr.density.load();
        const float overlap = dens * ms * 0.001f;

        auto txt = r.removeFromBottom (16);
        auto plot = r.reduced (0, 4);
        if (plot.getHeight() > 12 && plot.getWidth() > 20)
        {
            float xi[3], yi[3];
            for (int i = 0; i < 3; ++i) { xi[i] = pr.winX[i].load(); yi[i] = pr.winY[i].load(); }

            juce::Path p;
            const int N = juce::jmax (16, plot.getWidth() / 3);
            for (int i = 0; i <= N; ++i)
            {
                const float t = (float) i / (float) N, hh = alpha * 0.5f;
                float v;
                if (custom)
                    v = grainwin::curveAt (t, xi, yi);
                else
                {
                    v = 1.0f;
                    if (t < hh)             v = 0.5f * (1.0f - std::cos (juce::MathConstants<float>::pi * t / hh));
                    else if (t > 1.0f - hh) v = 0.5f * (1.0f - std::cos (juce::MathConstants<float>::pi * (1.0f - t) / hh));
                }
                const float x = (float) plot.getX() + t * (float) plot.getWidth();
                const float y = (float) plot.getBottom() - v * (float) plot.getHeight();
                if (i == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
            }
            auto fill = p;
            fill.lineTo ((float) plot.getRight(), (float) plot.getBottom());
            fill.lineTo ((float) plot.getX(), (float) plot.getBottom());
            fill.closeSubPath();
            g.setColour (amber().withAlpha (0.12f));
            g.fillPath (fill);
            g.setColour (amber());
            g.strokePath (p, juce::PathStrokeType (2.0f));
            g.setColour (track());
            g.fillRect (plot.getX(), plot.getBottom(), plot.getWidth(), 1);

            // draggable points (drawn on the curve in classic mode too, so it's obvious they can be grabbed)
            for (int i = 0; i < 3; ++i)
            {
                juce::Point<float> c;
                if (custom) c = shapePointPos (i);
                else
                {
                    const float hh = alpha * 0.5f;
                    float px[3] = { std::min (0.4f, hh), 0.5f, 1.0f - std::min (0.4f, hh) };
                    c = { (float) plot.getX() + px[i] * (float) plot.getWidth(), (float) plot.getY() };
                }
                const bool act = shapeDragPoint == i;
                g.setColour (act ? amber() : juce::Colour (0xff12110f));
                g.fillEllipse (c.x - 5.0f, c.y - 5.0f, 10.0f, 10.0f);
                g.setColour (amber());
                g.drawEllipse (c.x - 5.0f, c.y - 5.0f, 10.0f, 10.0f, 1.5f);
            }
        }
        g.setColour (dim());
        g.setFont (juce::Font (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), 12.0f, juce::Font::plain)));
        g.drawText (juce::String (ms, 0) + " ms", txt, juce::Justification::centredLeft);
        g.drawText (juce::String (dens, 1) + " /s", txt, juce::Justification::centred);
        g.drawText ("x" + juce::String (overlap, 1), txt, juce::Justification::centredRight);
    }

    //── voices card ───────────────────────────────────────────────────────────────
    void paintVoices (juce::Graphics& g)
    {
        using namespace grain_ui;
        auto r = voiceCard.reduced (14, 10);
        auto head = r.removeFromTop (16);
        g.setColour (dim());
        g.setFont (caps (12.0f));
        g.drawText ("VOICES", head, juce::Justification::centredLeft);
        g.setColour (amber());
        g.setFont (juce::Font (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), 13.0f, juce::Font::plain)));
        g.drawText (juce::String (proc.granular.getActiveVoiceCount()) + " / " + juce::String (GranularPlayer::kMaxVoices), head,
                    juce::Justification::centredRight);

        static const char* names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
        r.removeFromTop (8);
        const int rowH = 18;
        int shown = 0;
        for (int i = 0; i < GranularPlayer::kMaxVoices && r.getHeight() >= rowH; ++i)
        {
            const int note = proc.granular.getVoiceNote (i);
            const float lvl = proc.granular.getVoiceLevel (i);
            if (note < 0 || lvl <= 0.0f) continue;
            auto row = r.removeFromTop (rowH);
            g.setColour (text());
            g.setFont (juce::Font (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), 12.0f, juce::Font::plain)));
            g.drawText (juce::String (names[note % 12]) + juce::String (note / 12 - 1), row.removeFromLeft (40), juce::Justification::centredLeft);
            auto bar = row.withSizeKeepingCentre (row.getWidth(), 6).toFloat();
            g.setColour (juce::Colour (0xff1c1b18));
            xivaSharp::fill (g, bar, 3.0f);
            g.setColour (amber());
            xivaSharp::fill (g, bar.withWidth (bar.getWidth() * juce::jlimit (0.04f, 1.0f, lvl)), 3.0f);
            ++shown;
        }
        if (shown == 0)
        {
            g.setColour (faint());
            g.setFont (caps (12.0f));
            g.drawText ("PLAY A KEY", r, juce::Justification::centred);
        }
    }

    //── keys ──────────────────────────────────────────────────────────────────────
    static bool isBlack (int note) noexcept { const int n = note % 12; return n == 1 || n == 3 || n == 6 || n == 8 || n == 10; }

    juce::Rectangle<float> keyRect (int note) const
    {
        const auto k = keysInner().toFloat();
        const float ww = k.getWidth() / (float) kWhiteKeys;
        int whiteIdx = 0;
        for (int n = kFirstKey; n < note; ++n) if (! isBlack (n)) ++whiteIdx;
        if (! isBlack (note))
            return { k.getX() + (float) whiteIdx * ww, k.getY(), ww, k.getHeight() };
        return { k.getX() + (float) whiteIdx * ww - ww * 0.30f, k.getY(), ww * 0.60f, k.getHeight() * 0.60f };
    }

    void paintKeys (juce::Graphics& g)
    {
        using namespace grain_ui;
        g.setColour (dim());
        g.setFont (caps (12.0f));
        g.drawText ("KEYS", keysCard.getX() + 14, keysCard.getY() + 4, 80, 16, juce::Justification::centredLeft);
        g.setColour (faint());
        g.drawText ("PLAYS ON CH " + juce::String (proc.granularChannel.load()) + ", AND ON CH 1 WHILE THIS TAB IS OPEN",
                    keysCard.getX() + 14, keysCard.getY() + 4, keysCard.getWidth() - 28, 16, juce::Justification::centredRight);

        std::array<bool, 128> held {};
        for (int i = 0; i < GranularPlayer::kMaxVoices; ++i)
        {
            const int n = proc.granular.getVoiceNote (i);
            if (n >= 0 && n < 128 && proc.granular.getVoiceLevel (i) > 0.0f) held[(size_t) n] = true;
        }
        const int lastNote = kFirstKey + kWhiteKeys * 12 / 7 - 1;
        for (int n = kFirstKey; n <= lastNote; ++n)
            if (! isBlack (n))
            {
                const auto kr = keyRect (n);
                g.setColour (held[(size_t) n] ? amber() : juce::Colour (0xffd8d6d0));
                xivaSharp::fill (g, kr.reduced (0.5f, 0.0f), 3.0f);
                g.setColour (juce::Colour (0xff1b1a17));
                xivaSharp::draw (g, kr.reduced (0.5f, 0.0f), 3.0f, 1.0f);
            }
        for (int n = kFirstKey; n <= lastNote; ++n)
            if (isBlack (n))
            {
                const auto kr = keyRect (n);
                g.setColour (held[(size_t) n] ? amber().darker (0.2f) : juce::Colour (0xff141414));
                xivaSharp::fill (g, kr, 2.5f);
                g.setColour (juce::Colours::black);
                xivaSharp::draw (g, kr, 2.5f, 1.0f);
            }
    }

    int noteAt (juce::Point<int> pt) const
    {
        const int lastNote = kFirstKey + kWhiteKeys * 12 / 7 - 1;
        for (int n = kFirstKey; n <= lastNote; ++n)
            if (isBlack (n) && keyRect (n).contains (pt.toFloat())) return n;
        for (int n = kFirstKey; n <= lastNote; ++n)
            if (! isBlack (n) && keyRect (n).contains (pt.toFloat())) return n;
        return -1;
    }

    void playKeyAt (juce::Point<int> pt)
    {
        const int n = noteAt (pt);
        if (n == heldKey) return;
        if (heldKey >= 0) proc.granular.uiNote (heldKey, false);
        heldKey = n;
        if (n >= 0) proc.granular.uiNote (n, true);
        repaint (keysCard);
    }

    //── misc ──────────────────────────────────────────────────────────────────────
    //── presets ──────────────────────────────────────────────────────────────────
    GranularPreset currentAsPreset (const juce::String& name) const
    {
        auto& p = proc.granular.params;
        GranularPreset g;
        g.name = name; g.jitter = p.jitter.load(); g.grainMs = p.grainMs.load(); g.density = p.density.load();
        g.tune = p.tuneSemis.load(); g.spread = p.spread.load(); g.stereo = p.stereo.load();
        g.attackMs = p.attackMs.load(); g.releaseMs = p.releaseMs.load(); g.scan = p.scan.load();
        for (int i = 0; i < 3; ++i) { g.wx[i] = p.winX[i].load(); g.wy[i] = p.winY[i].load(); }
        return g;
    }

    void applyPreset (const GranularPreset& g)
    {
        auto& p = proc.granular.params;
        p.jitter.store (g.jitter);   p.grainMs.store (g.grainMs); p.density.store (g.density);
        p.tuneSemis.store (g.tune);  p.spread.store (g.spread);   p.stereo.store (g.stereo);
        p.attackMs.store (g.attackMs); p.releaseMs.store (g.releaseMs); p.scan.store (g.scan);
        for (int i = 0; i < 3; ++i) { p.winX[i].store (g.wx[i]); p.winY[i].store (g.wy[i]); }
        p.winCustom.store (true);
        p.winSerial.fetch_add (1u, std::memory_order_release);
        appliedPreset = g;
        havePresetApplied = true;
        // push every value into its knob (SPREAD included) so the displays match the preset immediately
        for (auto& k : knobs) if (k != nullptr) k->syncFromTarget();
        repaint();
    }

    void rebuildPresetBox()
    {
        factoryPresets = granular_presets::factory();
        userPresets    = granular_presets::loadUser();
        presetBox.clear (juce::dontSendNotification);
        presetBox.addSectionHeading ("Factory");
        for (size_t i = 0; i < factoryPresets.size(); ++i)
            presetBox.addItem (factoryPresets[i].name, 1000 + (int) i);
        if (! userPresets.empty())
        {
            presetBox.addSeparator();
            presetBox.addSectionHeading ("My presets");
            for (size_t i = 0; i < userPresets.size(); ++i)
                presetBox.addItem (userPresets[i].name, 2000 + (int) i);
        }
        presetBox.addSeparator();
        presetBox.addItem ("Save current as...", 1);
    }

    void onPresetChosen()
    {
        const int id = presetBox.getSelectedId();
        if (id == 1)
        {
            // the action entry is not a preset: go back to showing the current one, then ask for a name
            presetBox.setSelectedId (lastPresetId, juce::dontSendNotification);
            promptSavePreset();
            return;
        }
        const GranularPreset* pr = nullptr;
        if (id >= 2000 && (size_t) (id - 2000) < userPresets.size())         pr = &userPresets[(size_t) (id - 2000)];
        else if (id >= 1000 && (size_t) (id - 1000) < factoryPresets.size()) pr = &factoryPresets[(size_t) (id - 1000)];
        if (pr == nullptr) return;
        lastPresetId = id;
        applyPreset (*pr);
    }

    /** "Custom" once any knob or window point no longer matches the applied preset. */
    void updatePresetBoxState()
    {
        if (! havePresetApplied) return;
        const auto cur = currentAsPreset (appliedPreset.name);
        auto same = [] (float a, float b) { return std::abs (a - b) < 1.0e-4f; };
        bool match = same (cur.jitter, appliedPreset.jitter) && same (cur.grainMs, appliedPreset.grainMs)
                  && same (cur.density, appliedPreset.density) && same (cur.tune, appliedPreset.tune)
                  && same (cur.spread, appliedPreset.spread) && same (cur.stereo, appliedPreset.stereo)
                  && same (cur.scan, appliedPreset.scan) && same (cur.attackMs, appliedPreset.attackMs) && same (cur.releaseMs, appliedPreset.releaseMs);
        for (int i = 0; i < 3 && match; ++i)
            match = same (cur.wx[i], appliedPreset.wx[i]) && same (cur.wy[i], appliedPreset.wy[i]);
        if (! match)
        {
            havePresetApplied = false;
            lastPresetId = 0;
            presetBox.setTextWhenNothingSelected ("Custom");
            presetBox.setSelectedId (0, juce::dontSendNotification);
            presetBox.repaint();
        }
    }

    void promptSavePreset()
    {
        auto* aw = new juce::AlertWindow ("Save grain preset", "Name for this preset (an existing name is replaced).",
                                          juce::MessageBoxIconType::NoIcon);
        aw->addTextEditor ("name", "My preset");
        aw->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
        aw->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        juce::Component::SafePointer<GranularPanel> safe (this);
        aw->enterModalState (true, juce::ModalCallbackFunction::create ([safe, aw] (int result)
        {
            if (result != 1 || safe == nullptr) return;
            const auto name = aw->getTextEditorContents ("name").trim().retainCharacters (
                juce::String ("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 _-.()#+&'")).trim();
            if (name.isNotEmpty())
            {
                granular_presets::saveUser (safe->currentAsPreset (name));
                safe->rebuildPresetBox();
                for (size_t i = 0; i < safe->userPresets.size(); ++i)
                    if (safe->userPresets[i].name == name)
                    {
                        safe->lastPresetId = 2000 + (int) i;
                        safe->appliedPreset = safe->userPresets[i];
                        safe->havePresetApplied = true;
                        safe->presetBox.setSelectedId (safe->lastPresetId, juce::dontSendNotification);
                    }
            }
        }), true);
    }

    void showChannelMenu()
    {
        juce::PopupMenu m;
        const int cur = proc.granularChannel.load();
        for (int c = 2; c <= 15; ++c)
        {
            const uint32_t bit = 1u << c;
            const bool clash = (proc.sfPlayerChannelMask.load() | proc.chromaticSliceChannelMask.load()
                                | proc.sfzPlayer2ChannelMask.load()) & bit;
            m.addItem (c, "MIDI channel " + juce::String (c) + (clash ? "  (in use)" : ""), true, c == cur);
        }
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&channelPill).withMinimumWidth (channelPill.getWidth()),
                         [this] (int id)
                         {
                             if (id < 2) return;
                             proc.granularChannel.store (id);
                             proc.sequencer.setGranularChannel (id - 1);
                             channelPill.setLabel ("CH " + juce::String (id));
                             repaint();
                         });
    }

    void setPositionFromMouse (const juce::MouseEvent& e)
    {
        const auto inner = waveInner();
        if (inner.getWidth() <= 0) return;
        const double v = juce::jlimit (0.0, 1.0, (double) (e.x - inner.getX()) / (double) inner.getWidth());
        knobs[(size_t) kPosition]->setValue (v, true);
    }

    void rebuildPeaks()
    {
        peaks.clear();
        durationSec = 0.0;
        auto snap = proc.granularHeldSample;
        shownSample = snap;
        if (snap == nullptr) return;
        const auto& b = snap->buffer;
        const int n = b.getNumSamples();
        if (n < 2) return;
        const double sr = proc.getSampleRate() > 0.0 ? proc.getSampleRate() : 44100.0;
        durationSec = (double) n / sr;
        const int cols = 1200;
        peaks.resize ((size_t) cols);
        const float* l = b.getReadPointer (0);
        const float* r = b.getNumChannels() > 1 ? b.getReadPointer (1) : l;
        for (int c = 0; c < cols; ++c)
        {
            const int a = (int) ((int64_t) c * n / cols), z = juce::jmax (a + 1, (int) ((int64_t) (c + 1) * n / cols));
            float lo = 0.0f, hi = 0.0f;
            const int stride = juce::jmax (1, (z - a) / 64);
            for (int i = a; i < z; i += stride) { const float s = 0.5f * (l[i] + r[i]); lo = juce::jmin (lo, s); hi = juce::jmax (hi, s); }
            peaks[(size_t) c] = { lo, hi };
        }
    }

    void timerCallback() override
    {
        proc.refreshGranularSource();
        if (proc.granularHeldSample != shownSample) { rebuildPeaks(); repaint(); }

        for (auto& k : knobs)
            if (! k->isDragging()) k->syncFromTarget();      // follow state loads / MIDI learn
        {
            const int armedSlot = proc.midiLearn.getArmedSlot();
            for (int i = 0; i < kNumKnobs; ++i)
                knobs[(size_t) i]->setArmed (armedSlot >= 0 && armedSlot == granularSlotFor ((GranularLearnField) i));
            const float sh = proc.granular.params.shape.load();
            if (sh != lastShape && ! knobs[(size_t) kShape]->isDragging())
                { lastShape = sh; applyShapeKnob(); }
        }
        updatePresetBoxState();
        slicerPill.setToggled (proc.granularSourceMode == 1);
        const auto chLabel = "CH " + juce::String (proc.granularChannel.load());
        if (channelPill.label != chLabel) channelPill.setLabel (chLabel);

        repaint (waveCard);
        repaint (voiceCard);
        repaint (keysCard);
    }

    XivaProcessor& proc;
    float lastShape = -1.0f;
    grain_ui::Pill loadPill, slicerPill, channelPill;
    juce::ComboBox presetBox;
    bool havePresetApplied = false;
    GranularPreset appliedPreset;
    std::array<std::unique_ptr<grain_ui::Knob>, kNumKnobs> knobs;
    std::unique_ptr<juce::FileChooser> chooser;
    std::vector<std::pair<float, float>> peaks;
    std::shared_ptr<const SampleData::DecodedSample> shownSample;
    std::vector<KnobCard> knobCards;
    juce::Rectangle<int> headCard, waveCard, shapeCard, voiceCard, keysCard, footer;
    std::vector<GranularPreset> factoryPresets, userPresets;
    double durationSec = 0.0;
    Drag dragMode = DragNone;
    int heldKey = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GranularPanel)
};


//==============================================================================
//  GranularWindow - one shared floating window for the panel. Opened from the editor's
//  nav rail (plugin and standalone) or the standalone's Instruments menu.
//==============================================================================
class GranularWindow final : public juce::DocumentWindow
{
public:
    static bool isOpen() noexcept { return instance() != nullptr; }

    static void toggle (XivaProcessor& p)
    {
        if (instance() != nullptr) { delete instance(); return; }
        instance() = new GranularWindow (p);
    }

    static void closeIfOpen() { if (instance() != nullptr) delete instance(); }

    ~GranularWindow() override { instance() = nullptr; }

    // Deferred: deleting inside closeButtonPressed() destroys the window while the
    // mouse/paint events that triggered it are still unwinding on the stack.
    void closeButtonPressed() override
    {
        setVisible (false);
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<juce::Component> (this)]
                                         { delete safe.getComponent(); });
    }

private:
    static GranularWindow*& instance() { static GranularWindow* w = nullptr; return w; }

    explicit GranularWindow (XivaProcessor& p)
        : juce::DocumentWindow ("Granular Player", juce::Colour (0xff1b1a17),
                                juce::DocumentWindow::closeButton | juce::DocumentWindow::minimiseButton)
    {
        setUsingNativeTitleBar (true);
        setContentOwned (new GranularPanel (p), true);
        setResizable (false, false);
        centreWithSize (getWidth(), getHeight());
        setVisible (true);
    }

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GranularWindow)
};
