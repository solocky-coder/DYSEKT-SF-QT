#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include "../PluginProcessor.h"

//==============================================================================
//  GranularPanel - the granular player's window content.
//
//  Source row (own file / the slicer's sample, keyboard switch), a waveform where you
//  click or drag to set the grain position, and the core controls.
//==============================================================================
class GranularPanel final : public juce::Component, private juce::Timer
{
public:
    explicit GranularPanel (XivaProcessor& p) : proc (p)
    {
        auto setupButton = [this] (juce::TextButton& b, const juce::String& text)
        {
            b.setButtonText (text);
            addAndMakeVisible (b);
        };
        setupButton (loadButton,   "Load file...");
        setupButton (slicerButton, "Use slicer sample");
        addAndMakeVisible (channelBox);
        for (int c = 2; c <= 15; ++c) channelBox.addItem ("MIDI channel " + juce::String (c), c);
        channelBox.setSelectedId (proc.granularChannel.load(), juce::dontSendNotification);
        channelBox.setTooltip ("The granular player always answers on this channel. While this tab is open it also plays "
                               "from the live keyboard on channel 1.");
        channelBox.onChange = [this] { proc.granularChannel.store (channelBox.getSelectedId()); proc.sequencer.setGranularChannel (channelBox.getSelectedId() - 1); repaint(); };

        loadButton.onClick = [this]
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
        slicerButton.onClick   = [this] { proc.useSlicerSampleForGranular(); rebuildPeaks(); repaint(); };

        auto& g = proc.granular.params;
        addKnob (kPosition,  "POSITION", g.position,  0.0, 1.0,   0.001, "",    2);
        addKnob (kJitter,    "JITTER",   g.jitter,    0.0, 1.0,   0.001, "",    2);
        addKnob (kSize,      "SIZE",     g.grainMs,   5.0, 500.0, 0.1,   " ms", 0, 0.4);
        addKnob (kDensity,   "DENSITY",  g.density,   1.0, 100.0, 0.1,   " /s", 0, 0.5);
        addKnob (kPitch,     "PITCH",    g.tuneSemis, -24.0, 24.0, 0.01, " st", 2);
        addKnob (kSpread,    "SPREAD",   g.spread,    0.0, 1.0,   0.001, "",    2);
        addKnob (kShape,     "SHAPE",    g.shape,     0.0, 1.0,   0.001, "",    2);
        addKnob (kStereo,    "STEREO",   g.stereo,    0.0, 1.0,   0.001, "",    2);
        addKnob (kVolume,    "VOLUME",   g.volumeDb,  -60.0, 12.0, 0.1,  " dB", 1);
        addKnob (kPan,       "PAN",      g.pan,       -1.0, 1.0,  0.01,  "",    2);
        addKnob (kAttack,    "ATTACK",   g.attackMs,  0.0, 2000.0, 1.0,  " ms", 0, 0.35);
        addKnob (kRelease,   "RELEASE",  g.releaseMs, 5.0, 5000.0, 1.0,  " ms", 0, 0.35);

        setSize (820, 520);
        proc.sequencer.addGranularTrack (proc.granularChannel.load() - 1, juce::Colour (0xFFFFAB1A));   // the GRAIN arranger track
        proc.refreshGranularSource();
        rebuildPeaks();
        startTimerHz (30);
    }

    ~GranularPanel() override { stopTimer(); }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff1b1a17));

        // header text
        g.setColour (juce::Colour (0xffd8cfb8));
        g.setFont (juce::FontOptions (14.0f, juce::Font::bold));
        g.drawText ("GRANULAR PLAYER", 16, 10, 300, 22, juce::Justification::centredLeft);
        g.setFont (juce::FontOptions (12.0f));
        g.setColour (juce::Colour (0xff9a947f));
        const auto src = proc.granularSourceName.isNotEmpty() ? proc.granularSourceName
                                                              : juce::String (proc.granularSourceMode == 1 ? "(slicer sample - none loaded)" : "(no file)");
        g.drawText ("Source: " + src, 16, 32, getWidth() - 32, 18, juce::Justification::centredLeft);

        // waveform well
        g.setColour (juce::Colour (0xff12130e));
        g.fillRoundedRectangle (waveArea.toFloat(), 4.0f);
        g.setColour (juce::Colour (0xff3a382f));
        g.drawRoundedRectangle (waveArea.toFloat(), 4.0f, 1.0f);

        if (peaks.empty())
        {
            g.setColour (juce::Colour (0xff6d6857));
            g.drawText ("Load a file, or load a sample in the slicer and press \"Use slicer sample\"",
                        waveArea, juce::Justification::centred);
        }
        else
        {
            const auto inner = waveArea.reduced (2, 6);
            const float midY = (float) inner.getCentreY();
            const float halfH = (float) inner.getHeight() * 0.5f;
            g.setColour (juce::Colour (0xffc99a4a));
            const int n = (int) peaks.size();
            for (int x = 0; x < inner.getWidth(); ++x)
            {
                const auto& pk = peaks[(size_t) juce::jlimit (0, n - 1, x * n / juce::jmax (1, inner.getWidth()))];
                g.drawVerticalLine (inner.getX() + x, midY - pk.second * halfH, midY - pk.first * halfH);
            }

            // jitter range + position
            auto& pr = proc.granular.params;
            const float pos = pr.position.load(), jit = pr.jitter.load();
            const float x0 = (float) inner.getX() + juce::jlimit (0.0f, 1.0f, pos - jit) * (float) inner.getWidth();
            const float x1 = (float) inner.getX() + juce::jlimit (0.0f, 1.0f, pos + jit) * (float) inner.getWidth();
            const float xp = (float) inner.getX() + pos * (float) inner.getWidth();
            g.setColour (juce::Colour (0x40e8602c));
            g.fillRect (x0, (float) inner.getY(), juce::jmax (1.0f, x1 - x0), (float) inner.getHeight());
            g.setColour (juce::Colour (0xffe8602c));
            g.fillRect (xp - 1.0f, (float) inner.getY(), 2.0f, (float) inner.getHeight());

            // live grain tick
            if (proc.granular.getActiveVoiceCount() > 0)
            {
                const float xg = (float) inner.getX() + proc.granular.getDisplayPosition() * (float) inner.getWidth();
                g.setColour (juce::Colour (0xffffe9b8));
                g.fillRect (xg - 0.5f, (float) inner.getY(), 1.0f, (float) inner.getHeight());
            }
        }

        // knob labels
        g.setColour (juce::Colour (0xffd8cfb8));
        g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
        for (int i = 0; i < kNumKnobs; ++i)
            g.drawText (knobs[(size_t) i].label, knobs[(size_t) i].slider.getBounds().withHeight (16).translated (0, -18),
                        juce::Justification::centred);

        g.setColour (juce::Colour (0xff6d6857));
        g.setFont (juce::FontOptions (11.0f));
        {
            const int gc = proc.granularChannel.load();
            const uint32_t bit = 1u << gc;
            juce::String warn;
            if (proc.sfPlayerChannelMask.load() & bit)            warn = "   |   channel " + juce::String (gc) + " is also used by the SF2 player";
            else if (proc.chromaticSliceChannelMask.load() & bit) warn = "   |   channel " + juce::String (gc) + " is also used by a chromatic slice";
            else if (proc.sfzPlayer2ChannelMask.load() & bit)     warn = "   |   channel " + juce::String (gc) + " is also used by the Multisampler";
            g.drawText ("Voices: " + juce::String (proc.granular.getActiveVoiceCount())
                        + "   |   plays on MIDI channel " + juce::String (gc) + " and on channel 1 while this tab is open"
                        + "   |   click or drag the waveform to set the position",
                        16, getHeight() - 24, getWidth() - 32, 16, juce::Justification::centredLeft);
            if (warn.isNotEmpty())
            {
                g.setColour (juce::Colour (0xffe8602c));
                g.drawText (warn.substring (7), 16, getHeight() - 42, getWidth() - 32, 16, juce::Justification::centredLeft);
            }
        }
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (16);
        r.removeFromTop (44);                                   // title + source line
        auto buttons = r.removeFromTop (30);
        loadButton.setBounds   (buttons.removeFromLeft (120));
        buttons.removeFromLeft (8);
        slicerButton.setBounds (buttons.removeFromLeft (150));
        buttons.removeFromLeft (8);
        channelBox.setBounds (buttons.removeFromLeft (160));
        r.removeFromTop (10);
        waveArea = r.removeFromTop (170);
        r.removeFromTop (14);

        const int cols = 6, rows = 2;
        const int cw = r.getWidth() / cols;
        const int ch = (r.getHeight() - 28) / rows;
        for (int i = 0; i < kNumKnobs; ++i)
        {
            const int cx = i % cols, cy = i / cols;
            knobs[(size_t) i].slider.setBounds (r.getX() + cx * cw + 6, r.getY() + cy * ch + 22, cw - 12, ch - 22);
        }
    }

    void mouseDown (const juce::MouseEvent& e) override { setPositionFromMouse (e); }
    void mouseDrag (const juce::MouseEvent& e) override { setPositionFromMouse (e); }

private:
    enum { kPosition, kJitter, kSize, kDensity, kPitch, kSpread, kShape, kStereo, kVolume, kPan, kAttack, kRelease, kNumKnobs };

    struct Knob
    {
        juce::String label;
        juce::Slider slider { juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::TextBoxBelow };
        std::atomic<float>* target = nullptr;
    };

    void addKnob (int idx, const juce::String& label, std::atomic<float>& target,
                  double lo, double hi, double step, const juce::String& suffix, int decimals, double skewMid = -1.0)
    {
        auto& k = knobs[(size_t) idx];
        k.label  = label;
        k.target = &target;
        auto& s = k.slider;
        s.setRange (lo, hi, step);
        if (skewMid > 0.0) s.setSkewFactorFromMidPoint (lo + (hi - lo) * skewMid);
        s.setNumDecimalPlacesToDisplay (decimals);
        s.setTextValueSuffix (suffix);
        s.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 80, 18);
        s.setColour (juce::Slider::rotarySliderFillColourId,    juce::Colour (0xffe8602c));
        s.setColour (juce::Slider::rotarySliderOutlineColourId, juce::Colour (0xff3a382f));
        s.setColour (juce::Slider::thumbColourId,               juce::Colour (0xffffb347));
        s.setColour (juce::Slider::textBoxTextColourId,         juce::Colour (0xffffb347));
        s.setColour (juce::Slider::textBoxOutlineColourId,      juce::Colours::transparentBlack);
        s.setValue (target.load(), juce::dontSendNotification);
        s.onValueChange = [this, idx]
        {
            auto& kk = knobs[(size_t) idx];
            kk.target->store ((float) kk.slider.getValue());
            if (idx == kPosition || idx == kJitter) repaint (waveArea);
        };
        s.setDoubleClickReturnValue (true, idx == kPosition ? 0.25 : idx == kSize ? 80.0 : idx == kDensity ? 20.0
                                         : idx == kVolume ? -6.0 : idx == kStereo ? 0.3 : idx == kJitter ? 0.05
                                         : idx == kAttack ? 10.0 : idx == kRelease ? 250.0 : 0.0);
        addAndMakeVisible (s);
    }

    void setPositionFromMouse (const juce::MouseEvent& e)
    {
        if (! waveArea.contains (e.getPosition()) && ! e.mouseWasDraggedSinceMouseDown()) return;
        const auto inner = waveArea.reduced (2, 6);
        if (inner.getWidth() <= 0) return;
        const double v = juce::jlimit (0.0, 1.0, (double) (e.x - inner.getX()) / (double) inner.getWidth());
        knobs[(size_t) kPosition].slider.setValue (v);     // also updates the player
    }

    void rebuildPeaks()
    {
        peaks.clear();
        auto snap = proc.granularHeldSample;
        if (snap == nullptr) return;
        const auto& b = snap->buffer;
        const int n = b.getNumSamples();
        if (n < 2) return;
        const int cols = 800;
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
        shownSample = snap;
    }

    void timerCallback() override
    {
        proc.refreshGranularSource();
        if (proc.granularHeldSample != shownSample) { rebuildPeaks(); repaint(); }

        // follow parameter changes made elsewhere (state load)
        for (auto& k : knobs)
            if (k.target != nullptr && std::abs (k.slider.getValue() - (double) k.target->load()) > 1.0e-4
                && ! k.slider.isMouseButtonDown())
                k.slider.setValue (k.target->load(), juce::dontSendNotification);
        if (channelBox.getSelectedId() != proc.granularChannel.load())
            channelBox.setSelectedId (proc.granularChannel.load(), juce::dontSendNotification);

        repaint (waveArea);
        repaint (0, getHeight() - 26, getWidth(), 24);
    }

    XivaProcessor& proc;
    juce::TextButton loadButton, slicerButton;
    juce::ComboBox   channelBox;
    std::array<Knob, kNumKnobs> knobs;
    std::unique_ptr<juce::FileChooser> chooser;
    std::vector<std::pair<float, float>> peaks;
    std::shared_ptr<const SampleData::DecodedSample> shownSample;
    juce::Rectangle<int> waveArea;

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
