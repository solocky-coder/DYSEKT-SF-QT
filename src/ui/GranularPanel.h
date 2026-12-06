#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include "../PluginProcessor.h"
#include "XivaLookAndFeel.h"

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
            g.fillRoundedRectangle (r, 8.0f);
            g.setColour (on ? amber() : line());
            g.drawRoundedRectangle (r, 8.0f, 1.0f);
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

            g.setColour (dim());
            g.setFont (caps ((float) labelH * 0.92f));
            g.drawText (label, b.removeFromTop (labelH), juce::Justification::centred);

            auto valueArea = b.removeFromBottom (valueH);
            g.setColour (dragging || hover ? juce::Colour (0xffffc95a) : amber());
            g.setFont (juce::Font (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), (float) labelH * 0.86f, juce::Font::plain)));
            g.drawText (formatted(), valueArea, juce::Justification::centred);

            const float d  = (float) juce::jmin (b.getWidth() - 6, b.getHeight() - 2);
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
        bool centred = false, dragging = false, hover = false;
    };
}

//==============================================================================
//  GranularPanel - the granular player's tab / window content.
//==============================================================================
class GranularPanel final : public juce::Component, private juce::Timer
{
public:
    explicit GranularPanel (XivaProcessor& p) : proc (p)
    {
        using namespace grain_ui;
        auto& g = proc.granular.params;

        loadPill.setLabel ("Load file...");
        loadPill.onClick = [this]
        {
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
        for (auto* c : { &loadPill, &slicerPill, &channelPill }) addAndMakeVisible (*c);

        auto add = [this] (int idx, const char* label, std::atomic<float>& t, double lo, double hi, double def,
                           const char* unit, int dp, double skewMid = -1.0, bool bipolar = false)
        {
            knobs[(size_t) idx] = std::make_unique<Knob> (label, t, lo, hi, def, unit, dp, skewMid, bipolar);
            if (idx == kPosition || idx == kJitter) knobs[(size_t) idx]->onChange = [this] { repaint (waveCard); };
            addAndMakeVisible (*knobs[(size_t) idx]);
        };
        add (kPosition, "POSITION", g.position,  0.0, 1.0,    0.25, "",     2);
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
        proc.sequencer.addGranularTrack (proc.granularChannel.load() - 1, juce::Colour (0xFFFFAB1A));   // the GRAIN arranger track
        proc.refreshGranularSource();
        rebuildPeaks();
        for (auto& k : knobs) k->syncFromTarget();
        startTimerHz (30);
    }

    ~GranularPanel() override { stopTimer(); }

    void paint (juce::Graphics& g) override
    {
        using namespace grain_ui;
        g.fillAll (bg());

        auto drawCard = [&] (juce::Rectangle<int> r)
        {
            g.setColour (card());
            g.fillRoundedRectangle (r.toFloat(), 10.0f);
            g.setColour (line());
            g.drawRoundedRectangle (r.toFloat().reduced (0.5f), 10.0f, 1.0f);
        };
        drawCard (headCard);
        drawCard (waveCard);
        for (auto& c : knobCards) drawCard (c.area);

        // ---- header ---------------------------------------------------------------
        {
            auto r = headCard.reduced (18, 0);
            const int titleW = juce::jmax (110, r.getHeight() * 2);
            g.setColour (amber());
            g.setFont (capsBold ((float) r.getHeight() * 0.40f));
            g.drawText ("GRANULAR", r.getX(), r.getY() + 8, titleW, r.getHeight() / 2, juce::Justification::bottomLeft);
            g.setColour (dim());
            g.setFont (caps ((float) r.getHeight() * 0.22f));
            g.drawText ("PLAYER", r.getX(), r.getCentreY() + 2, titleW, r.getHeight() / 2 - 8, juce::Justification::topLeft);

            const int sx = r.getX() + titleW + 14;
            g.setColour (line());
            g.fillRect (sx - 8, headCard.getY() + 14, 1, headCard.getHeight() - 28);

            const int srcRight = loadPill.getX() - 16;
            if (srcRight > sx + 40)
            {
                g.setColour (dim());
                g.setFont (caps ((float) r.getHeight() * 0.21f));
                g.drawText ("SOURCE", sx, headCard.getY() + 8, srcRight - sx, r.getHeight() / 2 - 4, juce::Justification::bottomLeft);

                const auto name = proc.granularSourceName.isNotEmpty() ? proc.granularSourceName
                                : juce::String (proc.granularSourceMode == 1 ? "(slicer sample - none loaded)" : "(no file)");
                g.setColour (text());
                g.setFont (juce::Font (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), (float) r.getHeight() * 0.26f, juce::Font::plain)));
                auto line1 = juce::String (name);
                if (durationSec > 0.0) line1 << "   " << juce::String (durationSec, 2) << " s";
                g.drawText (line1, sx, headCard.getCentreY() + 1, srcRight - sx, r.getHeight() / 2 - 6,
                            juce::Justification::topLeft, true);
            }
        }

        // ---- waveform -------------------------------------------------------------
        {
            const auto inner = waveInner();
            g.setColour (well());
            g.fillRoundedRectangle (inner.toFloat().expanded (0, 0), 6.0f);

            if (peaks.empty())
            {
                g.setColour (faint());
                g.setFont (caps (juce::jmax (13.0f, (float) inner.getHeight() * 0.09f)));
                g.drawText ("LOAD A FILE, OR LOAD A SAMPLE IN THE SLICER AND PRESS \"SLICER SAMPLE\"",
                            inner, juce::Justification::centred);
            }
            else
            {
                const float midY  = (float) inner.getCentreY();
                const float halfH = (float) (inner.getHeight() - 22) * 0.5f;
                const int   n     = (int) peaks.size();
                const int   barW  = 2, step = 3;
                auto& pr = proc.granular.params;
                const float pos = pr.position.load(), jit = pr.jitter.load();
                const float x0 = (float) inner.getX() + juce::jlimit (0.0f, 1.0f, pos - jit) * (float) inner.getWidth();
                const float x1 = (float) inner.getX() + juce::jlimit (0.0f, 1.0f, pos + jit) * (float) inner.getWidth();
                const float xp = (float) inner.getX() + pos * (float) inner.getWidth();

                // jitter band behind the wave
                g.setColour (amber().withAlpha (0.10f));
                g.fillRect (x0, (float) inner.getY(), juce::jmax (2.0f, x1 - x0), (float) inner.getHeight() - 18.0f);

                for (int x = 0; x < inner.getWidth() - barW; x += step)
                {
                    const int a = x * n / juce::jmax (1, inner.getWidth()), z = juce::jmax (a + 1, (x + step) * n / juce::jmax (1, inner.getWidth()));
                    float lo = 0.0f, hi = 0.0f;
                    for (int i = a; i < juce::jmin (n, z); ++i) { lo = juce::jmin (lo, peaks[(size_t) i].first); hi = juce::jmax (hi, peaks[(size_t) i].second); }
                    const float top = midY - juce::jmax (1.0f, hi * halfH), bot = midY + juce::jmax (1.0f, -lo * halfH);
                    g.setColour (amber().withAlpha ((float) (inner.getX() + x) >= x0 && (float) (inner.getX() + x) <= x1 ? 0.95f : 0.62f));
                    g.fillRect ((float) (inner.getX() + x), top, (float) barW, bot - top);
                }

                // live grain tick
                if (proc.granular.getActiveVoiceCount() > 0)
                {
                    const float xg = (float) inner.getX() + proc.granular.getDisplayPosition() * (float) inner.getWidth();
                    g.setColour (text().withAlpha (0.55f));
                    g.fillRect (xg - 0.5f, (float) inner.getY() + 6.0f, 1.0f, (float) inner.getHeight() - 30.0f);
                }

                // position line + marker
                g.setColour (text());
                g.fillRect (xp - 1.0f, (float) inner.getY(), 2.0f, (float) inner.getHeight() - 18.0f);
                juce::Path tri;
                tri.addTriangle (xp - 7.0f, (float) inner.getY(), xp + 7.0f, (float) inner.getY(), xp, (float) inner.getY() + 9.0f);
                g.fillPath (tri);

                // time ruler
                g.setColour (faint());
                g.setFont (juce::Font (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), 11.0f, juce::Font::plain)));
                const int ry = inner.getBottom() - 16;
                g.fillRect (inner.getX() + 8, ry - 2, inner.getWidth() - 16, 1);
                for (int t = 0; t <= 4; ++t)
                {
                    const int tx = inner.getX() + 8 + t * (inner.getWidth() - 16) / 4;
                    g.fillRect (tx, ry - 5, 1, 4);
                    const auto lab = juce::String (durationSec * (double) t / 4.0, 2) + "s";
                    const auto just = t == 0 ? juce::Justification::centredLeft : t == 4 ? juce::Justification::centredRight
                                                                                         : juce::Justification::centred;
                    const int lx = t == 0 ? tx : t == 4 ? tx - 80 : tx - 40;
                    g.drawText (lab, lx, ry, 80, 14, just);
                }
            }
        }

        // ---- knob card titles -----------------------------------------------------
        for (auto& c : knobCards)
        {
            g.setColour (dim());
            g.setFont (capsBold (juce::jmax (11.0f, (float) c.titleH * 0.72f)));
            g.drawText (c.title, c.area.getX() + 14, c.area.getY() + 6, c.area.getWidth() - 28, c.titleH,
                        juce::Justification::centredLeft);
        }

        // ---- footer ----------------------------------------------------------------
        {
            const int gc = proc.granularChannel.load();
            const uint32_t bit = 1u << gc;
            juce::String warn;
            if (proc.sfPlayerChannelMask.load() & bit)            warn = "CHANNEL " + juce::String (gc) + " IS ALSO USED BY THE SF2 PLAYER";
            else if (proc.chromaticSliceChannelMask.load() & bit) warn = "CHANNEL " + juce::String (gc) + " IS ALSO USED BY A CHROMATIC SLICE";
            else if (proc.sfzPlayer2ChannelMask.load() & bit)     warn = "CHANNEL " + juce::String (gc) + " IS ALSO USED BY THE MULTISAMPLER";

            g.setFont (caps (12.0f));
            g.setColour (dim());
            g.drawText ("VOICES", footer.getX(), footer.getY(), 52, footer.getHeight(), juce::Justification::centredLeft);
            g.setColour (amber());
            g.setFont (juce::Font (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), 12.0f, juce::Font::plain)));
            g.drawText (juce::String (proc.granular.getActiveVoiceCount()), footer.getX() + 52, footer.getY(), 30, footer.getHeight(),
                        juce::Justification::centredLeft);

            g.setFont (caps (12.0f));
            if (warn.isNotEmpty()) { g.setColour (alert()); g.drawText (warn, footer.withTrimmedLeft (90), juce::Justification::centredLeft); }
            g.setColour (faint());
            g.drawText ("PLAYS ON CHANNEL " + juce::String (gc) + " AND ON CHANNEL 1 WHILE THIS TAB IS OPEN   -   CLICK OR DRAG THE WAVEFORM TO SET THE POSITION",
                        footer, juce::Justification::centredRight);
        }
    }

    void resized() override
    {
        const int w = getWidth(), h = getHeight();
        const int m = juce::jmax (10, w / 90), gap = juce::jmax (8, m * 3 / 4);
        auto r = getLocalBounds().reduced (m);

        footer   = r.removeFromBottom (20);
        r.removeFromBottom (gap / 2);

        headCard = r.removeFromTop (juce::jlimit (54, 84, h / 11));
        r.removeFromTop (gap);

        const int knobH = juce::jlimit (150, 560, (int) ((float) r.getHeight() * 0.50f));
        waveCard = r.removeFromTop (r.getHeight() - knobH - gap);
        r.removeFromTop (gap);

        // header pills (right aligned)
        {
            auto hr = headCard.reduced (14, juce::jmax (10, headCard.getHeight() / 5));
            const int pw = juce::jlimit (96, 170, w / 9);
            channelPill.setBounds (hr.removeFromRight (pw - 20)); hr.removeFromRight (8);
            slicerPill.setBounds  (hr.removeFromRight (pw + 10)); hr.removeFromRight (8);
            loadPill.setBounds    (hr.removeFromRight (pw));
        }

        // knob cards: SOURCE (2) | GRAIN (6) | ENVELOPE + OUTPUT (4)
        knobCards.clear();
        const int titleH = 18;
        const int total = r.getWidth() - 2 * gap;
        const int w1 = total * 2 / 12, w2 = total * 6 / 12, w3 = total - w1 - w2;
        auto place = [&] (const juce::String& title, int width, std::initializer_list<int> idx)
        {
            auto a = r.removeFromLeft (width);
            r.removeFromLeft (gap);
            knobCards.push_back ({ title, a, titleH });
            auto inner = a.reduced (8, 6);
            inner.removeFromTop (titleH + 2);
            const int cw = inner.getWidth() / (int) idx.size();
            int x = inner.getX();
            for (int i : idx) { knobs[(size_t) i]->setBounds (x, inner.getY(), cw, inner.getHeight()); x += cw; }
        };
        place ("SOURCE",            w1, { kPosition, kJitter });
        place ("GRAIN",             w2, { kSize, kDensity, kPitch, kSpread, kShape, kStereo });
        place ("ENVELOPE / OUTPUT", w3, { kAttack, kRelease, kVolume, kPan });
    }

    void mouseDown (const juce::MouseEvent& e) override { setPositionFromMouse (e, true); }
    void mouseDrag (const juce::MouseEvent& e) override { setPositionFromMouse (e, false); }

private:
    enum { kPosition, kJitter, kSize, kDensity, kPitch, kSpread, kShape, kStereo, kAttack, kRelease, kVolume, kPan, kNumKnobs };

    struct KnobCard { juce::String title; juce::Rectangle<int> area; int titleH; };

    juce::Rectangle<int> waveInner() const { return waveCard.reduced (10, 10); }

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

    void setPositionFromMouse (const juce::MouseEvent& e, bool isDown)
    {
        const auto inner = waveInner();
        if (isDown && ! inner.contains (e.getPosition())) { dragSetsPosition = false; return; }
        if (isDown) dragSetsPosition = true;
        if (! dragSetsPosition || inner.getWidth() <= 0) return;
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
        slicerPill.setToggled (proc.granularSourceMode == 1);
        const auto chLabel = "CH " + juce::String (proc.granularChannel.load());
        if (channelPill.label != chLabel) channelPill.setLabel (chLabel);

        repaint (waveCard);
        repaint (footer.expanded (0, 20));
    }

    XivaProcessor& proc;
    grain_ui::Pill loadPill, slicerPill, channelPill;
    std::array<std::unique_ptr<grain_ui::Knob>, kNumKnobs> knobs;
    std::unique_ptr<juce::FileChooser> chooser;
    std::vector<std::pair<float, float>> peaks;
    std::shared_ptr<const SampleData::DecodedSample> shownSample;
    std::vector<KnobCard> knobCards;
    juce::Rectangle<int> headCard, waveCard, footer;
    double durationSec = 0.0;
    bool dragSetsPosition = false;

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

    void closeButtonPressed() override { delete this; }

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
