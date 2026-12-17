#include "FloatingTransportBar.h"
#include "SharpCorners.h"
#include "../util/AppDataDir.h"
#include "ClickMenus.h"
#include <cmath>
#include "../bench/BenchColours.h"
#include "../bench/BenchMetrics.h"
#include "../bench/BenchTypography.h"
#include "../sequencer/SequencerEngine.h"
#include "../sequencer/MidiClip.h"
#include "XivaLookAndFeel.h"


using namespace xiva::bench; // BenchColours' Base/Text/Accent/Transport + BenchMetrics/BenchTypography —
 // kept as this panel's own chrome palette, independent of whichever
 // main-window theme is active. See ArrangeView::showFloatingTransport().
namespace
{
    constexpr float transportTextSize = 26.0f; // Match the musical-position readouts.

 // Mirrors PluginEditor.cpp's getSettingsDir() convention (same app-data
 // folder, "XIVA") without pulling in that file — this panel's
 // position is its own small piece of state, not part of settings.yaml.
    juce::File getSettingsDir()
    {
 return XivaPaths::appDataDir();
    }


 void configureChrome (juce::TextButton& b, const juce::String& text, const juce::String& tooltip)
    {
        b.setButtonText (text);
        b.setTooltip (tooltip);
        b.setColour (juce::TextButton::buttonColourId, Base::Elevated);
        b.setColour (juce::TextButton::textColourOffId, Text::Secondary);
        b.setColour (juce::TextButton::textColourOnId, Base::White);
        // Without this, XivaLookAndFeel::drawButtonBackground's default
        // fill path (this panel never calls setLookAndFeel(), so it's
        // subject to that LookAndFeel like everything else in the app —
        // see PluginEditor.cpp's setDefaultLookAndFeel()) ignores
        // buttonColourId entirely and always paints theme.button/
        // theme.accent instead of the palette configured here. Latent bug
        // predating the docked-transport redesign pass — surfaced by
        // TransportBar.h now matching this file colour-for-colour, which
        // only means anything if this file's own colours actually render.
        b.getProperties().set ("flatFill", true);
    }


} // namespace


//==============================================================================
FloatingTransportBar::FloatingTransportBar (SequencerEngine& sequencer, AbletonLink* link)
    : engine (sequencer), linkPtr (link)
{
 setOpaque (true);
 // The exposed title strip is a drag handle whenever this component is on
 // the desktop; child controls keep their normal click behaviour.
 setMouseCursor (juce::MouseCursor::DraggingHandCursor);


 // ── Title strip chrome ───────────────────────────────────────────────
 configureChrome (pinButton, "PIN", "Keep this panel above other windows");
    pinButton.setClickingTogglesState (true);
    pinButton.onStateChange = [this] { setAlwaysOnTop (pinButton.getToggleState()); };
 addAndMakeVisible (pinButton);


 configureChrome (dockButton, "DOCK", "Dock the transport back into the main window");
    dockButton.onClick = [this] { if (onDockRequested) onDockRequested(); };
 addAndMakeVisible (dockButton);


 configureChrome (floatButton, "FLOAT", "Detach the transport into a floating panel");
    floatButton.getProperties().set ("transportFontSize", transportTextSize);
    floatButton.onClick = [this] { if (onFloatRequested) onFloatRequested(); };
    floatButton.setVisible (false);   // shown only once setDocked(true) is called
 addAndMakeVisible (floatButton);


 // ── View switcher — Mixer / Arranger / Global EQ ────────────────────────
 configureChrome (mixerButton, "MIXER", "Switch to the mixer");
 configureChrome (arrangeButton, "ARRANGER", "Switch to the arranger");
 configureChrome (eqButton, "GLOBAL EQ", "Switch to the global EQ");
 for (auto* b : { &mixerButton, &arrangeButton, &eqButton })
    {
        b->getProperties().set ("transportFontSize", transportTextSize);
        b->setColour (juce::TextButton::textColourOffId, Base::White);
        b->setColour (juce::TextButton::textColourOnId, Base::White);
        b->setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xFF5B3C8A));
        b->setRadioGroupId (9202);
        b->setClickingTogglesState (true);
    }
    mixerButton.onClick   = [this] { if (onMixerRequested)    onMixerRequested(); };
    arrangeButton.onClick = [this] { if (onArrangerRequested) onArrangerRequested(); };
    eqButton.onClick      = [this] { if (onGlobalEqRequested) onGlobalEqRequested(); };
 for (auto* b : { &mixerButton, &arrangeButton, &eqButton })
addAndMakeVisible (*b);


 // ── Tempo (BPM) — lives in the far-right BPM/GRID/LINK row ─────────────
    tempoLabel.setEditable (true, true, false);
    tempoLabel.setJustificationType (juce::Justification::centred);
    tempoLabel.setFont (XivaLookAndFeel::makeMonoFont (transportTextSize, true));
    tempoLabel.setColour (juce::Label::backgroundColourId, Base::Background);
    tempoLabel.setColour (juce::Label::textColourId, Transport::Tempo);
    tempoLabel.setTooltip ("Tempo in beats per minute (20-999)");
    tempoLabel.onEditorShow = [this]
    {
 if (auto* ed = tempoLabel.getCurrentTextEditor())
            ed->setInputRestrictions (3, "0123456789");   // whole BPM only, max 999
    };
    tempoLabel.onTextChange = [this] { updateTempoFromEditor(); };
    tempoLabel.onWheelStep = [this] (int direction)
    {
        // Whole-BPM steps per notch — fine-grained enough to be useful,
        // coarse enough that a single notch is a deliberate, visible
        // change rather than a fiddly 0.01 nudge.
        const float newBpm = juce::jlimit (20.0f, 999.0f, engine.getBpm() + (float) direction);
        engine.setBpm (newBpm);
        tempoLabel.setText (juce::String ((int) std::round (newBpm)), juce::dontSendNotification);
    };
 addAndMakeVisible (tempoLabel);


 // ── Musical position ─────────────────────────────────────────────────
    positionLabel.setJustificationType (juce::Justification::centred);
    positionLabel.setFont (XivaLookAndFeel::makeMonoFont (26.0f, true));
    positionLabel.setColour (juce::Label::backgroundColourId, Base::Background);
    positionLabel.setColour (juce::Label::textColourId, Accent::Orange);
    positionLabel.setTooltip (juce::String::fromUTF8 ("Playhead position — scroll over a segment to nudge it"));
    positionLabel.onSegmentScroll = [this] (int segment, int direction) { adjustPlayhead (segment, direction); };
 addAndMakeVisible (positionLabel);


 // ── Transport cluster ────────────────────────────────────────────────
 // Vector icons via TransportIconButton — platform/typeface-independent,
 // so no risk of missing-glyph boxes on the detached desktop component
 // the way the old ASCII labels (this comment used to warn about) could
 // have been if the embedded UI typeface ever changed.
 toStartButton.configure (TransportIcons::Kind::ToStart, Accent::Purple,    "Return to start");
 backButton.configure    (TransportIcons::Kind::Back,    Accent::Yellow,    "Step back one bar");
 playButton.configure    (TransportIcons::Kind::Play,    Transport::Play,   "Play");
 stopButton.configure    (TransportIcons::Kind::Stop,    Accent::Orange,    "Stop");
 recordButton.configure  (TransportIcons::Kind::Record,  Transport::Record, "Record");
 cycleButton.configure   (TransportIcons::Kind::Loop,    Accent::Cyan,      "Toggle looping");
    playButton.setClickingTogglesState (true);
    recordButton.setClickingTogglesState (true);
    cycleButton.setClickingTogglesState (true);


    toStartButton.onClick = [this] { engine.rewind(); };
    backButton.onClick = [this]
    {
 const auto barTicks = MidiClip::kPPQ * 4;
 const auto current  = engine.getPlayheadTick();
        engine.seekToTick (juce::jmax<int64_t> (0, current - barTicks));
    };
    // Just call play() and let setClickingTogglesState's own auto-toggle
    // (already flipped the button on by the time onClick runs) stand until
    // the next timerCallback() tick confirms it. engine.play() only sets a
    // pending-play atomic — isPlaying() doesn't flip true until the next
    // processBlock() — so reading it back here was always false immediately
    // after the click, yanking the toggle back off for one frame before the
    // timer put it right back on.
    playButton.onClick = [this]
    {
        engine.togglePlayPause();   // pressing Play while playing pauses at the current position
    };
    stopButton.onClick   = [this] { engine.stop(); };
    recordButton.onStateChange = [this] { engine.setRecording (recordButton.getToggleState()); };
    recordButton.setTooltip (juce::String::fromUTF8 ("Record — right-click to choose Overdub/Add"));
    recordButton.addMouseListener (this, false);
    for (auto* b : transportButtonList())
        b->addMouseListener (this, false);
    for (size_t i = 0; i < baseTooltips.size(); ++i)
        baseTooltips[i] = transportButtonList()[i]->getTooltip();
    learnHint.setJustificationType (juce::Justification::centred);
    learnHint.setColour (juce::Label::backgroundColourId, juce::Colour (0xffb8860b));
    learnHint.setColour (juce::Label::textColourId, juce::Colours::black);
    learnHint.setFont (juce::Font (juce::FontOptions (13.0f, juce::Font::bold)));
    learnHint.setInterceptsMouseClicks (true, false);
    learnHint.addMouseListener (this, false);
    addChildComponent (learnHint);
    cycleButton.onStateChange  = [this] { engine.setLooping (cycleButton.getToggleState()); };


 // Order matches most DAW transports (Cubase/Nuendo-style, per the rest of
 // this panel's iconography): to-start, rewind, play, stop, record, cycle.
 for (auto* b : { &toStartButton, &backButton, &playButton, &stopButton, &recordButton, &cycleButton })
 addAndMakeVisible (*b);


 // ── Locators ─────────────────────────────────────────────────────────
 // Separate editable fields keep both numbers centred and make the cycle
 // range directly writable in familiar bars.beats.ticks notation.
 for (auto* field : { &leftLocatorLabel, &rightLocatorLabel })
    {
        field->setEditable (true, true, false);
        field->setJustificationType (juce::Justification::centred);
        field->setFont (XivaLookAndFeel::makeMonoFont (26.0f, true)); // matches positionLabel's size/weight
        field->setColour (juce::Label::backgroundColourId, Base::Background);
        field->setColour (juce::Label::textColourId, Text::Primary);
        field->setTooltip (juce::String::fromUTF8 ("Cycle locator — click to type bars.beats.ticks, ") +
                           "or scroll over a segment to nudge it");
        field->onTextChange = [this] { updateLocatorsFromEditors(); };
 addAndMakeVisible (*field);
    }
    leftLocatorLabel.onSegmentScroll  = [this] (int segment, int direction) { adjustLeftLocator (segment, direction); };
    rightLocatorLabel.onSegmentScroll = [this] (int segment, int direction) { adjustRightLocator (segment, direction); };


 // The locator values are written directly in the upper row, matching the
 // compact floating-transport layout. The legacy capture buttons remain
 // available for host integrations but are not shown in this panel.
 configureChrome (setLeftButton, "SET LEFT", "Set the left cycle locator to the playhead");
 configureChrome (setRightButton, "SET RIGHT", "Set the right locator to the playhead");
    setLeftButton.onClick  = [this] { setLeftLocatorToPlayhead(); };
    setRightButton.onClick = [this] { setRightLocatorToPlayhead(); };


 // ── Grid snap ────────────────────────────────────────────────────────
    gridCombo.addItem ("1/1",  1);
    gridCombo.addItem ("1/2",  2);
    gridCombo.addItem ("1/4",  3);
    gridCombo.addItem ("1/8",  4);
    gridCombo.addItem ("1/16", 5);
    gridCombo.addItem ("1/32", 6);
    gridCombo.setSelectedId (5, juce::dontSendNotification);
    gridCombo.getProperties().set ("transportFontSize", transportTextSize);
    gridCombo.setColour (juce::ComboBox::backgroundColourId, Base::Elevated);
    gridCombo.setColour (juce::ComboBox::textColourId, Text::Primary);
    gridCombo.setColour (juce::ComboBox::outlineColourId, Base::Border);
 addAndMakeVisible (gridCombo);

 // Radio-button alternative to gridCombo above — same items, same ids,
 // shown instead of the dropdown when computeLayout() finds enough spare
 // row width for them (see gridButtonsFit). One juce::TextButton per
 // gridCombo item, wired as a mutually-exclusive group via a shared radio
 // group id; clicking one just forwards to gridCombo.setSelectedId() so
 // gridCombo stays the single source of truth regardless of which control
 // is actually visible.
 static constexpr int kGridButtonRadioGroup = 9001;
 static const char* const kGridButtonLabels[kNumGridOptions] = { "1/1", "1/2", "1/4", "1/8", "1/16", "1/32" };
 for (int i = 0; i < kNumGridOptions; ++i)
    {
        auto& b = gridButtons[i];
        const int itemId = i + 1;
        configureChrome (b, kGridButtonLabels[i], "Grid snap: " + juce::String (kGridButtonLabels[i]));
        b.getProperties().set ("transportFontSize", transportTextSize);
        b.setRadioGroupId (kGridButtonRadioGroup, juce::dontSendNotification);
        b.setClickingTogglesState (true);
        b.setColour (juce::TextButton::buttonOnColourId, Accent::Purple.withAlpha (0.35f));
        b.onClick = [this, itemId] { gridCombo.setSelectedId (itemId, juce::sendNotificationSync); };
 addAndMakeVisible (b);
    }
    gridButtons[4].setToggleState (true, juce::dontSendNotification); // 1/16, matches gridCombo's initial selection


 // ── Ableton Link ─────────────────────────────────────────────────────
 if (linkPtr != nullptr)
    {
 configureChrome (linkButton, "LINK", "Toggle Ableton Link");
        linkButton.getProperties().set ("transportFontSize", transportTextSize);
        linkButton.setClickingTogglesState (true);
        linkButton.setColour (juce::TextButton::buttonOnColourId, Accent::Purple.withAlpha (0.35f));
        linkButton.onStateChange = [this] { if (linkPtr) linkPtr->setEnabled (linkButton.getToggleState()); };
 addAndMakeVisible (linkButton);
    }


    leftLocatorTick = engine.getLoopStartTick();
    rightLocatorTick = engine.getLoopEndTick();


 // Compact single-row transport: position + transport, locators, and
 // BPM/GRID/LINK laid out side by side (see computeLayout()).
 // 152 -> 160: computeLayout()'s undocked rightW grew by 8 grid units
 // (wider tempoField + roomier gaps between the BPM/GRID/LINK frames —
 // see the comment there), so the fixed floating-window width needs the
 // same increase or the left-anchored position/transport/locator block
 // would get squeezed short a grid unit.
 setSize (BenchMetrics::grid * 160, BenchMetrics::grid * 13); // widened for the larger L/R locator fields
 startTimerHz (20);
}


FloatingTransportBar::~FloatingTransportBar()
{
 stopTimer();
 if (isOnDesktop())
 savePosition();
}


//==============================================================================
void FloatingTransportBar::show()
{
 // While docked, ArrangeView::resized() stretches this component to fill
 // the host row (transport.setBounds (r.removeFromTop (kTransportH))) —
 // so its actual size at the moment Float is clicked is whatever width
 // the host window last had, not the compact floating size set once in
 // the constructor. Re-assert the fixed floating size here, every time,
 // rather than only in the constructor: otherwise a host window that was
 // maximised wide (e.g. on a large external monitor) before floating
 // hands that same width to the desktop window, leaving the GRID
 // snap-button row far short of the width it was laid out for and a
 // visible gap between it and LINK — while floating from a narrower host
 // (e.g. a laptop screen) happens to look fine purely by luck of the
 // previous docked width being closer to the intended size.
 setSize (BenchMetrics::grid * 160, BenchMetrics::grid * 13);

 if (! isOnDesktop())
    {
 setOpaque (true);
 // NOT windowIsTemporary: that flag makes the OS treat this as a
 // transient popup (like a tooltip or menu), which auto-hides the
 // instant the main UI window is clicked/activated, and can also
 // break the drag capture below. This panel needs to behave like a
 // normal (if borderless) persistent floating window instead.
 addToDesktop (juce::ComponentPeer::windowHasDropShadow);
 restorePosition();
    }
 setVisible (true);
 toFront (true);
}


void FloatingTransportBar::hide()
{
 if (! isOnDesktop())
 return;


 savePosition();
 removeFromDesktop();
}


//==============================================================================
int64_t FloatingTransportBar::getSnapTicks() const
{
 // Same item-id -> tick mapping as TransportBar::getSnapTicks(); gridCombo
 // has no "Free" entry here, so an unrecognised/unset id also falls
 // through to 0 (no snap) rather than crashing on a missing case.
 const int64_t ppq = MidiClip::kPPQ;
 switch (gridCombo.getSelectedId())
 {
 case 1: return ppq * 4;
 case 2: return ppq * 2;
 case 3: return ppq;
 case 4: return ppq / 2;
 case 5: return ppq / 4;
 case 6: return ppq / 8;
 default: return 0;
 }
}


//==============================================================================
void FloatingTransportBar::mouseDown (const juce::MouseEvent& e)
{
 // Forwarded here via recordButton.addMouseListener(this, false) — handle
 // right-click before any of the title-strip drag logic below, and don't
 // fall through into it (e.getPosition() below is in this component's own
 // coordinate space, not recordButton's, so it must not be used for a
 // click that actually landed on the button).
 if (e.eventComponent == &learnHint)
 {
     engine.transportMidi.cancel();
     return;
 }
 if (e.mods.isPopupMenu())
 {
     const auto list = transportButtonList();
     for (int i = 0; i < (int) list.size(); ++i)
         if (e.eventComponent == list[(size_t) i])
         {
             showLearnMenu (i);
             return;
         }
 }

 // Capture eligibility at mouse-down. Once the desktop component moves,
 // getMouseDownPosition() is expressed in its new local coordinates and
 // can no longer be used reliably to test the original title-strip hit.
 // isOnDesktop() alone already rules out dragging while docked (a docked
 // instance is parented inline, never on the desktop), but check docked
 // explicitly too — harmless belt-and-braces if a caller ever calls
 // show() without first calling setDocked(false).
    draggingTitleStrip = isOnDesktop() && ! docked
                      && computeLayout().titleStrip.contains (e.getPosition());


 if (draggingTitleStrip)
        dragger.startDraggingComponent (this, e);
}


void FloatingTransportBar::mouseDrag (const juce::MouseEvent& e)
{
 if (draggingTitleStrip)
        dragger.dragComponent (this, e, nullptr);
}


void FloatingTransportBar::mouseUp (const juce::MouseEvent&)
{
    draggingTitleStrip = false;
}


std::array<juce::Button*, 6> FloatingTransportBar::transportButtonList()
{
    // Same order as TransportMidiMap::Action
    return { &toStartButton, &backButton, &playButton, &stopButton, &recordButton, &cycleButton };
}


void FloatingTransportBar::showLearnMenu (int action)
{
    auto& map = engine.transportMidi;
    juce::PopupMenu m;
    const auto cur = TransportMidiMap::describe (map.getMapping (action));
    m.addSectionHeader (juce::String (TransportMidiMap::actionName (action)) + (cur.isNotEmpty() ? "  (" + cur + ")" : ""));
    m.addItem (1, "MIDI Learn");
    m.addItem (2, "Clear MIDI mapping", cur.isNotEmpty());
    if (action == TransportMidiMap::Record)
    {
        m.addSeparator();
        m.addItem (3, "Record options...");
    }
    m.showMenuAsync (juce::PopupMenu::Options(), [this, action] (int r)
    {
        if (r == 1) engine.transportMidi.arm (action);
        else if (r == 2) { engine.transportMidi.clear (action); engine.transportMidi.save(); }
        else if (r == 3) showRecordModeMenu();
    });
}


void FloatingTransportBar::showRecordModeMenu()
{
    ClickMenus::showRecordMenu (engine);
}


void FloatingTransportBar::mouseDoubleClick (const juce::MouseEvent& e)
{
 if (! docked && computeLayout().titleStrip.contains (e.getPosition()) && onDockRequested)
 onDockRequested();
}


//==============================================================================
// A single transport-first row, sized to exactly what it needs — no dead
// space above or below. Left to right: musical position + transport cluster,
// then the editable L/R locators, then BPM / GRID / LINK on the far right.
//
// Docked mode reuses every field width unchanged — same content, same
// proportions, so the bar looks identical whether it's living in its own
// 1024px-wide floating window or stretched across an arranger that's twice
// that width. Position + transport + locators are left-anchored right
// after the view-switcher in both modes (the floating window is sized to
// fit its content exactly, so this is a no-op there); a docked host's
// width varies with whatever window/monitor it's living in, and any
// leftover space is left where it naturally falls — pinned to the right,
// ahead of the right-pinned BPM/GRID/LINK group — rather than split around
// the cluster, which used to grow into a visible gap on both sides of the
// cluster on a wide host window.
FloatingTransportBar::Layout FloatingTransportBar::computeLayout() const
{
    Layout L;
 auto area = getLocalBounds();

    if (docked)
    {
        // Compact card layout (Bench style): small captions over the fields,
        // transport cluster beside the position, view switcher at the far right.
        auto row = area.reduced (2).reduced (10, 0);
        const int capH = 12, fieldH = juce::jmin (28, juce::jmax (16, row.getHeight() - capH - 8));
        const int fieldY = row.getCentreY() - (capH + fieldH) / 2 + capH;
        const int btnH = juce::jmin (28, row.getHeight() - 8);
        const int btnY = row.getCentreY() - btnH / 2;
        auto fieldAt = [&] (int x, int w) { return juce::Rectangle<int> (x, fieldY, w, fieldH); };
        auto capAt   = [&] (const juce::Rectangle<int>& f) { return juce::Rectangle<int> (f.getX(), f.getY() - capH - 1, f.getWidth(), capH); };

        // Right group, peeled from the right edge.
        const int gap = 4;
        L.eqButtonField      = juce::Rectangle<int> (row.getRight() - 92, btnY, 92, btnH);
        L.arrangeButtonField = juce::Rectangle<int> (L.eqButtonField.getX() - gap - 80, btnY, 80, btnH);
        L.mixerButtonField   = juce::Rectangle<int> (L.arrangeButtonField.getX() - gap - 66, btnY, 66, btnH);
        int rightEdge = L.mixerButtonField.getX() - 14;
        L.floatField = juce::Rectangle<int> (rightEdge - 56, btnY, 56, btnH);
        rightEdge = L.floatField.getX() - gap;
        if (linkPtr != nullptr)
        {
            L.linkField = juce::Rectangle<int> (rightEdge - 56, btnY, 56, btnH);
            rightEdge = L.linkField.getX() - 14;
        }

        // Left group, scaled down if the window is narrow.
        const int baseW = 124 + 14 + 212 + 14 + 118 + 6 + 118 + 14 + 56 + 10 + 64;
        const float k = juce::jlimit (0.6f, 1.0f, (float) (rightEdge - row.getX()) / (float) baseW);
        auto sc = [k] (int v) { return juce::roundToInt ((float) v * k); };
        int x = row.getX();
        L.positionField = fieldAt (x, sc (124));            x += sc (124) + 14;
        L.posCap = capAt (L.positionField);
        const int tw = 6 * sc (32) + 5 * 4;
        L.transportRow = juce::Rectangle<int> (x, btnY, tw, btnH);  x += tw + 14;
        L.leftLocField  = fieldAt (x, sc (118));            x += sc (118) + 6;
        L.rightLocField = fieldAt (x, sc (118));            x += sc (118) + 14;
        L.lCap = capAt (L.leftLocField);
        L.rCap = capAt (L.rightLocField);
        L.locatorsField = L.leftLocField.getUnion (L.rightLocField);
        L.tempoField = fieldAt (x, sc (56));                x += sc (56) + 10;
        L.tempoCaption = capAt (L.tempoField);
        L.bpmCap = L.tempoCaption;
        L.gridField = fieldAt (x, sc (64));
        L.gridCap = capAt (L.gridField);
        L.gridButtonsFit = false;
        return L;
    }


    // Docked: the title strip is empty (switcher + Float live in the content
    // row), so drop it and centre the content row vertically in the panel
    // instead of leaving a dead band above it.
    L.titleStrip = docked ? juce::Rectangle<int>() : area.removeFromTop (BenchMetrics::grid * 5);
    // ^ 24 -> 40 (floating): the old 24px strip left only 20px of button
    // height - too short for the MIXER / ARRANGER / GLOBAL EQ text - and put
    // the tab group's 3px frame right on the panel border and the strip's
    // bottom line. At 40px the 24px buttons plus frame sit 5px clear of both.
    // The 104px window is unchanged; the content row below is centred in
    // what remains (12px above and below).

    // ── Title strip: view switcher on the left, pin+dock (floating) or
    // float (docked) grouped on the right. While docked, none of this
    // lives in the title strip any more — the view switcher and the
    // Float button both move down into the content row below (see there)
    // — so the docked title strip is left empty. ───────────────────────
    if (! docked)
    {
        auto strip = L.titleStrip.reduced (BenchMetrics::halfGrid, BenchMetrics::grid);   // 24px-tall, vertically centred buttons
        L.dockField = strip.removeFromRight (BenchMetrics::grid * 7);
        strip.removeFromRight (BenchMetrics::halfGrid);
        L.pinField  = strip.removeFromRight (BenchMetrics::grid * 6);
        strip.removeFromLeft (BenchMetrics::grid * 6); // leave room for the drag grip / left margin
        L.mixerButtonField   = strip.removeFromLeft (BenchMetrics::grid * 8);
        strip.removeFromLeft (BenchMetrics::halfGrid);
        L.arrangeButtonField = strip.removeFromLeft (BenchMetrics::grid * 13);
        strip.removeFromLeft (BenchMetrics::halfGrid);
        L.eqButtonField      = strip.removeFromLeft (BenchMetrics::grid * 13);
    }

    area.reduce (BenchMetrics::grid, 0);
    area.removeFromTop (juce::jmax (0, (area.getHeight() - BenchMetrics::largeControlHeight) / 2));


 const int rowH = BenchMetrics::largeControlHeight;
 auto row = area.removeFromTop (rowH);


 // ── Docked-only: MIXER / ARRANGER / GLOBAL EQ view switcher now lives
 // at the far left of the content row instead of the title strip above. ─
    if (docked)
    {
        L.mixerButtonField   = row.removeFromLeft (BenchMetrics::grid * 8);
        row.removeFromLeft (BenchMetrics::halfGrid);
        L.arrangeButtonField = row.removeFromLeft (BenchMetrics::grid * 13);
        row.removeFromLeft (BenchMetrics::halfGrid);
        L.eqButtonField      = row.removeFromLeft (BenchMetrics::grid * 13);
        row.removeFromLeft (BenchMetrics::grid * 2); // gap before the left-anchored cluster
    }


 // ── Far right: Float (docked only) + link. Just window-management
 // controls now — BPM and grid snap moved down to sit right after the
 // L/R locators instead (see below), since they're read/edited alongside
 // the transport, not off on their own. Still pinned to the right edge in
 // both modes, so peeled off the row first. ─────────────────────────────
    {
        // Each of these fields gets its own rounded frameField() border
        // (see paint(), pad = 3px on every side). A 1-grid (8px) raw gap
        // here only leaves ~2px of clear space between two adjacent
        // frames once both have expanded into it — not enough for their
        // matching 4px corner radii, so the rounded corners visually
        // collide into a pinched "hourglass" seam instead of reading as
        // two separate boxes. Use a 2-grid gap between every framed field
        // so the corners always clear each other with room to spare.
        const int fieldGap = BenchMetrics::grid * 2;
        // 10 grid units for LINK (11 while floating, where there's no
        // Float button eating into the block) — enough for "LINK 3" once
        // there are peers, not just the bare "LINK" label.
        const int rightW = BenchMetrics::grid * (docked ? 19 : 11);
        auto right = row.removeFromRight (rightW);
        if (docked)
        {
            L.floatField = right.removeFromLeft (BenchMetrics::grid * 7);
            right.removeFromLeft (fieldGap);
        }
        L.linkField    = right;
        row.removeFromRight (BenchMetrics::grid * 2); // gap before the pinned block
    }


 // ── Left/middle: musical position + transport cluster + L/R locators +
 // BPM + grid snap, as one contiguous, left-anchored block — BPM directly
 // after the locators, then the grid-snap control, in reading order with
 // the rest of the transport instead of being split off to the far right.
 // Left-anchored in both modes. Docked mode used to centre the
 // position/transport/locators part of this block in whatever space was
 // left between the view-switcher (left) and the far-right group (right)
 // -- fine on a narrow host window (little/no leftover space to centre
 // into), but the pad grows with the window on a wide one, opening a gap
 // on both sides of the cluster instead of staying put. Left-anchoring
 // keeps the whole block snug against the view-switcher at any host
 // width, matching floating mode's own (already left-anchored) layout. ──

    L.positionField = row.removeFromLeft (BenchMetrics::grid * 21);
    row.removeFromLeft (BenchMetrics::grid);
    L.divider0 = row.getX();
    row.removeFromLeft (BenchMetrics::grid);
    L.transportRow = row.removeFromLeft (BenchMetrics::grid * 37);


    row.removeFromLeft (BenchMetrics::grid * 2);
    L.divider1 = row.getX();
    row.removeFromLeft (BenchMetrics::grid * 2);


 // ── Middle: directly writable L/R locators ───────────────────────────
    // 21 grid units per field - exactly matching positionField's width, since
    // both now show the same 10-character bars.beats.ticks format at the
    // same 26pt bold mono size (the old 11-grid width plus "L "/"R " prefix
    // is gone now that the prefix moved fully to the separate caption).
    L.locatorsField = row.removeFromLeft (BenchMetrics::grid * 48);


    row.removeFromLeft (BenchMetrics::grid * 2);
    L.divider2 = row.getX();
    row.removeFromLeft (BenchMetrics::grid * 2);


 // ── BPM, directly after the locators ──────────────────────────────────
    {
        const int fieldGap = BenchMetrics::grid * 2;
        // 9 grid units — at tempoLabel's 16pt bold mono font, "120.00"
        // needs more than the old 48px afforded and was getting
        // ellipsized ("120…") instead of showing the actual value.
        const int tempoFieldW = BenchMetrics::grid * 9;
        L.tempoCaption = row.removeFromLeft (BenchMetrics::grid * 4);
        L.tempoField   = row.removeFromLeft (tempoFieldW);
        row.removeFromLeft (fieldGap);
    }

    // Whatever's left of the row past this point (up to the far-right
    // Float/Link group peeled off above) is genuinely spare space
    // (previously always dead — see the left-anchoring comment above). If
    // there's enough of it to lay out the grid-snap choices as their own
    // buttons instead of a dropdown, do that instead. Sized adaptively
    // rather than against one fixed width: a docked host is anywhere from
    // "no wider than it needs to be" to "stretched across an ultrawide
    // monitor", so requiring the same generous per-button width regardless
    // of what's actually available meant a host with real (if modest)
    // spare room — e.g. an arranger docked in a maximised window, ~330px
    // free here — still fell back to the dropdown, just short of a fixed
    // ~450px ask. Buttons now claim anywhere between a legible minimum and
    // a comfortable maximum, filling whatever's actually on offer in
    // between (see resized(), which divides gridButtonsField evenly)
    // instead of only ever appearing at one exact width. Below the
    // minimum, there just isn't room for six legible buttons at all, and
    // the compact dropdown (gridField, grid*9 — same width as before) is
    // used instead.
    {
        constexpr int minButtonW   = BenchMetrics::grid * 6;  // 48px — legibility floor for "1/16" etc.
        constexpr int maxButtonW   = BenchMetrics::grid * 10; // 80px — cap so they don't sprawl on an ultrawide host
        constexpr int buttonGap    = BenchMetrics::halfGrid;
        constexpr int minGridButtonsW = kNumGridOptions * minButtonW + (kNumGridOptions - 1) * buttonGap;
        constexpr int maxGridButtonsW = kNumGridOptions * maxButtonW + (kNumGridOptions - 1) * buttonGap;

        L.gridButtonsFit = row.getWidth() >= minGridButtonsW;
        if (L.gridButtonsFit)
            // Peeled from the right (not the left): keeps the grid-snap
            // block flush against the right-pinned Float/Link group at any
            // host width. Taking it from the left instead left any leftover
            // row space (row wider than maxGridButtonsW, e.g. a docked host
            // maximised on a large external monitor) stranded as a visible
            // gap between the grid buttons and LINK; anchoring to the right
            // pushes that same leftover space behind the BPM field instead,
            // where it was already accounted for as spare row width.
            L.gridButtonsField = row.removeFromRight (juce::jmin (row.getWidth(), maxGridButtonsW));
        else
            L.gridField = row.removeFromRight (BenchMetrics::grid * 9);
    }

 return L;
}


void FloatingTransportBar::resized()
{
 const auto L = computeLayout();


    // The floating title strip's buttons are 24px tall; the docked content
    // row's are 40px. Size the view-switcher text to fit its current home
    // instead of always using the 26pt readout size (clips in the strip).
    const float viewFontSize = docked ? 12.0f : 15.0f;
    for (auto* b : { &mixerButton, &arrangeButton, &eqButton })
        b->getProperties().set ("transportFontSize", viewFontSize);

    {
        // Docked = compact chips + smaller readouts; floating keeps the large look.
        const float big = docked ? 12.0f : transportTextSize;
        for (juce::Button* b : { (juce::Button*) &floatButton, (juce::Button*) &linkButton })
            b->getProperties().set ("transportFontSize", big);
        gridCombo.getProperties().set ("transportFontSize", big);
        for (juce::Button* b : { (juce::Button*) &mixerButton, (juce::Button*) &arrangeButton, (juce::Button*) &eqButton, (juce::Button*) &floatButton, (juce::Button*) &linkButton })
            b->getProperties().set ("chip", docked);
        for (auto* b : { viewMixerBtn, viewArrangeBtn, viewEqBtn })
            if (b != nullptr)
            {
                b->getProperties().set ("transportFontSize", (double) viewFontSize);
                b->getProperties().set ("chip", docked);
            }
        {
            const auto bg = docked ? juce::Colours::transparentBlack : Base::Background;
            for (juce::Label* l : { (juce::Label*) &positionLabel, (juce::Label*) &tempoLabel, (juce::Label*) &leftLocatorLabel, (juce::Label*) &rightLocatorLabel })
                l->setColour (juce::Label::backgroundColourId, bg);
        }
        positionLabel.setFont (XivaLookAndFeel::makeMonoFont (docked ? 18.0f : 26.0f, true));
        tempoLabel.setFont    (XivaLookAndFeel::makeMonoFont (docked ? 17.0f : transportTextSize, true));
        for (auto* f : { &leftLocatorLabel, &rightLocatorLabel })
            f->setFont (XivaLookAndFeel::makeMonoFont (docked ? 16.0f : 26.0f, true));
    }

    if (docked)
    {
        floatButton.setBounds (L.floatField);
    }
    else
    {
        dockButton.setBounds (L.dockField);
        pinButton.setBounds (L.pinField);
    }

    // While docked, the externally-owned buttons (set via setViewButtons())
    // occupy these fields instead of this panel's own mixer/arrange/eq —
    // setDocked()/setViewButtons() already hide whichever set isn't in use.
    if (docked && (viewMixerBtn != nullptr || viewArrangeBtn != nullptr || viewEqBtn != nullptr))
    {
        if (viewMixerBtn   != nullptr) viewMixerBtn->setBounds (L.mixerButtonField);
        if (viewArrangeBtn != nullptr) viewArrangeBtn->setBounds (L.arrangeButtonField);
        if (viewEqBtn      != nullptr) viewEqBtn->setBounds (L.eqButtonField);
    }
    else
    {
        mixerButton.setBounds (L.mixerButtonField);
        arrangeButton.setBounds (L.arrangeButtonField);
        eqButton.setBounds (L.eqButtonField);
    }


 // L/R captions sit outside their fields so the numerical values stay truly centred.
 auto locators = L.locatorsField;
    if (docked)
    {
        // The labels fill exactly the field backgrounds painted in paint(); before, they were a
        // fixed, narrower width starting inside the first field, so the digits spilled over the
        // neighbouring field and the right one was cut to "005...".
        leftLocatorLabel.setBounds (L.leftLocField);
        rightLocatorLabel.setBounds (L.rightLocField);
        // 10 mono characters (~0.6 em each) must fit with a little margin.
        const float fs = juce::jmin (16.0f, (float) (L.leftLocField.getWidth() - 10) / 6.2f);
        for (auto* f : { &leftLocatorLabel, &rightLocatorLabel })
            f->setFont (XivaLookAndFeel::makeMonoFont (fs, true));
    }
    else
    {
        locators.removeFromLeft (BenchMetrics::grid * 2);
        leftLocatorLabel.setBounds (locators.removeFromLeft (BenchMetrics::grid * 21));
        locators.removeFromLeft (BenchMetrics::grid * 2);
        rightLocatorLabel.setBounds (locators.removeFromLeft (BenchMetrics::grid * 21));
    }

    positionLabel.setBounds (L.positionField);
 auto transport = L.transportRow;
 const int btnGap = docked ? 4 : BenchMetrics::halfGrid;
 const int n = 6;
 const int btnW = (transport.getWidth() - btnGap * (n - 1)) / n;
 for (auto* b : { &toStartButton, &backButton, &playButton, &stopButton, &recordButton, &cycleButton })
    {
        b->setBounds (transport.removeFromLeft (btnW));
        transport.removeFromLeft (btnGap);
    }


    setLeftButton.setVisible (false);
    setRightButton.setVisible (false);
    tempoLabel.setBounds (L.tempoField);

    // Grid snap: dropdown or button row, whichever computeLayout() found
    // room for (see gridButtonsFit there).
    gridCombo.setVisible (! L.gridButtonsFit);
    if (! L.gridButtonsFit)
    {
        gridCombo.setBounds (L.gridField);
    }
    else
    {
        auto buttons = L.gridButtonsField;
        const int gap = BenchMetrics::halfGrid;
        for (int i = 0; i < kNumGridOptions; ++i)
        {
            const int w = buttons.getWidth() / (kNumGridOptions - i);
            gridButtons[i].setBounds (buttons.removeFromLeft (w));
            if (i < kNumGridOptions - 1)
                buttons.removeFromLeft (gap);
        }
    }
    for (auto& b : gridButtons)
        b.setVisible (L.gridButtonsFit);

 if (linkPtr != nullptr)
        linkButton.setBounds (L.linkField);
}


//==============================================================================
void FloatingTransportBar::paint (juce::Graphics& g)
{
 const auto L = computeLayout();


    if (docked)
    {
        const auto& th = getTheme();
        g.fillAll (th.darkBar);
        const auto card = getLocalBounds().toFloat().reduced (2.0f);
        g.setColour (th.waveformBg);
        xivaSharp::fill (g, card, th.cornerRadius);
        g.setColour (th.separator);
        xivaSharp::draw (g, card.reduced (0.5f), th.cornerRadius, 1.0f);

        g.setFont (XivaLookAndFeel::makeFont (10.0f));
        g.setColour (th.foreground.withAlpha (0.55f));
        g.drawText ("POSITION", L.posCap, juce::Justification::centredLeft);
        g.drawText ("L",        L.lCap,   juce::Justification::centredLeft);
        g.drawText ("R",        L.rCap,   juce::Justification::centredLeft);
        g.drawText ("BPM",      L.bpmCap, juce::Justification::centredLeft);
        g.drawText ("GRID",     L.gridCap, juce::Justification::centredLeft);

        // Readout wells
        g.setColour (th.darkBar);
        for (auto r : { L.positionField, L.leftLocField, L.rightLocField, L.tempoField })
            xivaSharp::fill (g, r.toFloat(), 6.0f);
        return;
    }

    g.fillAll (Base::Background);


    if (! L.titleStrip.isEmpty())   // docked: no title strip
    {
        g.setColour (Base::SurfaceAlt);
        g.fillRect (L.titleStrip);
        g.setColour (Base::Border);
        g.drawHorizontalLine (L.titleStrip.getBottom(), 0.0f, (float) getWidth());
    }


 // Drag grip — two short bars centred in the strip, matching the mockup.
 // Floating-only: a docked instance can't be dragged (it's parented
 // inline, not on the desktop), so the grip would be a false affordance.
 if (! docked)
    {
        g.setColour (Text::Muted);
 const auto stripCentre = L.titleStrip.getCentre();
 for (int i = 0; i < 2; ++i)
            xivaSharp::fill (g, (float) stripCentre.x - 23.0f, (float) stripCentre.y - 4.0f + i * 6.0f,
 46.0f, 3.0f, 1.5f);
    }


 // Locator captions are painted in the two-grid slots immediately before
 // their editable fields. Keep the caption rectangles two grids wide; using
 // a translated copy of the full label bounds paints L/R over the locator
 // values instead of inside the space reserved for them in resized().
 //
 // Same font as the BPM caption just to the right of these fields
 // (transportTextSize, i.e. the same size as the numeric values
 // themselves) rather than the much smaller BenchTypography::caption() —
 // a single condensed capital letter at that size still fits easily
 // inside the 16px slot (BPM fits three letters in twice that width), and
 // matching size keeps every caption on this row reading at the same
 // weight instead of L/R looking like an afterthought next to it.
    g.setColour (Text::Muted);
    g.setFont (XivaLookAndFeel::makeFont (transportTextSize));
 const auto captionWidth = BenchMetrics::grid * 2;
 const auto leftCaption  = leftLocatorLabel.getBounds().withWidth (captionWidth)
                                                .translated (-captionWidth, 0);
 const auto rightCaption = rightLocatorLabel.getBounds().withWidth (captionWidth)
                                                 .translated (-captionWidth, 0);
    g.drawText ("L", leftCaption,  juce::Justification::centred);
    g.drawText ("R", rightCaption, juce::Justification::centred);


 // BPM is the one far-right field whose value alone ("120.00") wouldn't
 // otherwise be self-explanatory the way GRID (shows "1/16") and LINK
 // (shows its own name) already are — everything else reads fine without
 // a caption, which is what let row 1 shrink down to just the readouts.
    g.setColour (Text::Muted);
    g.setFont (XivaLookAndFeel::makeFont (transportTextSize));
    g.drawText ("BPM", L.tempoCaption, juce::Justification::centredLeft);


    g.setColour (Base::Border);
 for (int x : { L.divider0, L.divider1, L.divider2 })
        g.drawVerticalLine (x, docked ? (float) L.positionField.getY()
                                      : (float) (L.titleStrip.getBottom() + BenchMetrics::grid),
                           docked ? (float) L.positionField.getBottom()
                                  : (float) (getHeight() - BenchMetrics::grid));

 // ── Per-element frames — every functional cluster on the content row
 // gets its own bordered box instead of relying on the thin dividers
 // alone to imply grouping: position, transport buttons, locators, BPM,
 // grid snap, float (docked only), link.
 //
 // Clamped to a 1px-inset safe area rather than drawn from the raw
 // expanded rect: docked height leaves zero margin below the content row
 // (title + gap + row already sums to the full component height), so an
 // unclamped pad could push a box's bottom edge past this component's own
 // bounds and visually collide with whatever ArrangeView draws directly
 // beneath it. Intersecting keeps every frame strictly inside this panel.
    const auto safeArea = getLocalBounds().reduced (1);
    auto frameField = [&] (juce::Rectangle<int> field, int pad = 3)
    {
        if (field.isEmpty())
            return;
        const auto box = field.expanded (pad).getIntersection (safeArea);
        if (box.isEmpty())
            return;
        g.setColour (Base::Border);
        xivaSharp::draw (g, box.toFloat(), 4.0f, 1.0f);
    };
    frameField (L.positionField);
    frameField (L.transportRow);
    frameField (L.locatorsField);
    frameField (L.tempoCaption.getUnion (L.tempoField));
    if (! L.gridButtonsFit)
        frameField (L.gridField);
 if (docked)
        frameField (L.floatField);
    frameField (L.linkField);

    // Grid-snap button row (see gridButtonsFit) reads as one bordered group,
    // same treatment as the MIXER/ARRANGER/GLOBAL EQ switcher below —
    // individual buttons already carry their own chrome, so this just wraps
    // them so they read as one control rather than six loose buttons.
    if (L.gridButtonsFit)
        frameField (L.gridButtonsField);

 // ── Tab-strip group border — wraps MIXER / ARRANGER / GLOBAL EQ in one
 // bordered group so the three read as a single switcher instead of three
 // buttons loose in open space. ──────────────────────────────────────────
    if (! L.mixerButtonField.isEmpty() && ! L.eqButtonField.isEmpty())
    {
        auto tabGroup = L.mixerButtonField.getUnion (L.eqButtonField).expanded (3, 3);
        g.setColour (Base::Border);
        xivaSharp::draw (g, tabGroup.toFloat(), 4.0f, 1.0f);
    }

    // ── Outer frame — a full border around the whole panel, so it reads as
    // one closed, framed surface rather than bleeding into whatever sits
    // beside or beneath it (ArrangeView's header when docked).
    g.setColour (Base::Border);
    g.drawRect (getLocalBounds(), 1);
}


//==============================================================================
void FloatingTransportBar::timerCallback()
{
    {
        auto& map = engine.transportMidi;
        if (map.consumeChanged()) map.save();
        const int armed = map.getArmed();
        if (armed >= 0)
        {
            learnHint.setText (juce::String ("MIDI Learn: ") + TransportMidiMap::actionName (armed)
                               + " - press a key or button on your controller (click here to cancel)",
                               juce::dontSendNotification);
            learnHint.setBounds (getLocalBounds().withSizeKeepingCentre (juce::jmin (getWidth() - 8, 640), juce::jmin (getHeight(), 30)));
            learnHint.setVisible (true);
            learnHint.toFront (false);
        }
        else if (learnHint.isVisible())
            learnHint.setVisible (false);

        const auto list = transportButtonList();
        for (size_t i = 0; i < list.size(); ++i)
        {
            const auto d = TransportMidiMap::describe (map.getMapping ((int) i));
            const auto want = baseTooltips[i] + (d.isNotEmpty() ? "  [MIDI: " + d + "]" : "") + "  - right-click for MIDI Learn";
            if (list[i]->getTooltip() != want) list[i]->setTooltip (want);
        }
    }

 const bool playing = engine.isPlaying();
 if (playButton.getToggleState() != playing)
        playButton.setToggleState (playing, juce::dontSendNotification);


 const bool recording = engine.isRecording();
 if (recordButton.getToggleState() != recording)
        recordButton.setToggleState (recording, juce::dontSendNotification);


 const bool looping = engine.isLooping();
 if (cycleButton.getToggleState() != looping)
        cycleButton.setToggleState (looping, juce::dontSendNotification);


 if (! tempoLabel.isBeingEdited())
        tempoLabel.setText (juce::String ((int) std::round (engine.getBpm())), juce::dontSendNotification);


    positionLabel.setText (formatMusicalPosition (engine.getPlayheadBeats()), juce::dontSendNotification);


 // Re-read the engine's loop range every tick so changes made outside
    // this bar (arranger ruler drags, Alt-drag, right-click reset, "set loop
    // to clip length") show up here, and so the nudge/edit handlers below
    // never write a stale cached value back to the engine. A field that is
    // being typed into keeps its cached value until the edit finishes.
    if (! leftLocatorLabel.isBeingEdited())
        leftLocatorTick = engine.getLoopStartTick();
    if (! rightLocatorLabel.isBeingEdited())
        rightLocatorTick = engine.getLoopEndTick();

 if (! leftLocatorLabel.isBeingEdited())
        // No "L " prefix here - the separate muted caption in paint() supplies
        // that, so the field shows a pure numeric value at the same
        // width/font as positionField instead of a longer, prefixed string.
        leftLocatorLabel.setText (formatMusicalPosition ((double) leftLocatorTick / (double) MidiClip::kPPQ),
                                  juce::dontSendNotification);
 if (! rightLocatorLabel.isBeingEdited())
        rightLocatorLabel.setText (formatMusicalPosition ((double) rightLocatorTick / (double) MidiClip::kPPQ),
                                   juce::dontSendNotification);


 if (linkPtr != nullptr)
    {
 const int peers = linkPtr->getPeerCount();
        linkButton.setButtonText (peers > 0 ? ("LINK " + juce::String (peers)) : "LINK");
        linkButton.setToggleState (linkPtr->isEnabled(), juce::dontSendNotification);
    }

 // Mirror gridCombo's current selection onto the radio-button alternative
 // (see kNumGridOptions above) — keeps them in sync however the selection
 // last changed, whether that was a button click, the dropdown itself, or
 // external code calling gridCombo.setSelectedId() directly.
 const int selectedGridId = gridCombo.getSelectedId();
 if (selectedGridId >= 1 && selectedGridId <= kNumGridOptions)
    {
 auto& selectedButton = gridButtons[selectedGridId - 1];
 if (! selectedButton.getToggleState())
            selectedButton.setToggleState (true, juce::dontSendNotification);
    }
}
void FloatingTransportBar::updateTempoFromEditor()
{
 const float bpm = tempoLabel.getText().getFloatValue();
 if (bpm >= 20.0f && bpm <= 999.0f)
        engine.setBpm (bpm);
}


void FloatingTransportBar::setLeftLocatorToPlayhead()
{
    leftLocatorTick = engine.getPlayheadTick();
 if (rightLocatorTick <= leftLocatorTick)
        rightLocatorTick = leftLocatorTick + MidiClip::kPPQ;
    engine.setLoopRange (leftLocatorTick, rightLocatorTick);
}


void FloatingTransportBar::setRightLocatorToPlayhead()
{
    rightLocatorTick = engine.getPlayheadTick();
 if (rightLocatorTick <= leftLocatorTick)
        rightLocatorTick = leftLocatorTick + MidiClip::kPPQ;
    engine.setLoopRange (leftLocatorTick, rightLocatorTick);
}


int64_t FloatingTransportBar::segmentStepTicks (int segment) noexcept
{
    switch (segment)
    {
        case 0:  return MidiClip::kPPQ * 4;               // bar
        case 1:  return MidiClip::kPPQ;                    // beat
        default: return juce::jmax<int64_t> (1, MidiClip::kPPQ / 32); // tick (fine)
    }
}


void FloatingTransportBar::adjustLeftLocator (int segment, int direction)
{
    const int64_t delta = segmentStepTicks (segment) * (int64_t) direction;
    leftLocatorTick = juce::jmax<int64_t> (0, leftLocatorTick + delta);
 if (rightLocatorTick <= leftLocatorTick)
        rightLocatorTick = leftLocatorTick + MidiClip::kPPQ;
    engine.setLoopRange (leftLocatorTick, rightLocatorTick);
}


void FloatingTransportBar::adjustRightLocator (int segment, int direction)
{
    const int64_t delta = segmentStepTicks (segment) * (int64_t) direction;
    rightLocatorTick = juce::jmax<int64_t> (leftLocatorTick + MidiClip::kPPQ, rightLocatorTick + delta);
    engine.setLoopRange (leftLocatorTick, rightLocatorTick);
}


void FloatingTransportBar::adjustPlayhead (int segment, int direction)
{
    const int64_t delta   = segmentStepTicks (segment) * (int64_t) direction;
    const int64_t newTick = juce::jmax<int64_t> (0, engine.getPlayheadTick() + delta);
    engine.seekToTick (newTick);
}


void FloatingTransportBar::updateLocatorsFromEditors()
{
 const auto left = parseMusicalPosition (leftLocatorLabel.getText());
 const auto right = parseMusicalPosition (rightLocatorLabel.getText());
 if (left < 0 || right < 0)
 return;


    leftLocatorTick = left;
    rightLocatorTick = juce::jmax (right, leftLocatorTick + (int64_t) MidiClip::kPPQ);
    engine.setLoopRange (leftLocatorTick, rightLocatorTick);
}


int64_t FloatingTransportBar::parseMusicalPosition (const juce::String& text)
{
 auto value = text.trim().removeCharacters ("LRlr ");
 const auto parts = juce::StringArray::fromTokens (value, ".", "");
 if (parts.size() != 3)
 return -1;
 const int bar = parts[0].getIntValue();
 const int beat = parts[1].getIntValue();
 const int tick = parts[2].getIntValue();
 if (bar < 1 || beat < 1 || beat > 4 || tick < 0 || tick >= MidiClip::kPPQ)
 return -1;
 return ((int64_t) (bar - 1) * 4 + (beat - 1)) * MidiClip::kPPQ + tick;
}


juce::String FloatingTransportBar::formatMusicalPosition (double beats)
{
 if (beats < 0.0)
        beats = 0.0;
 const int bar  = (int) (beats / 4.0) + 1;
 const int beat = (int) std::fmod (beats, 4.0) + 1;
 const int tick = (int) (std::fmod (beats, 1.0) * (double) MidiClip::kPPQ);
 return juce::String::formatted ("%03d.%02d.%03d", bar, beat, tick);
}


//==============================================================================
juce::File FloatingTransportBar::getPositionFile()
{
 return getSettingsDir().getChildFile ("floating_transport_position.xml");
}


void FloatingTransportBar::restorePosition()
{
 const auto file = getPositionFile();
 int x = 120, y = 120;


 if (file.existsAsFile())
    {
 if (auto xml = juce::XmlDocument::parse (file))
        {
            x = xml->getIntAttribute ("x", x);
            y = xml->getIntAttribute ("y", y);
        }
    }


 // Clamp onto whichever display currently contains that point, in case
 // the panel was last closed on a monitor that is no longer connected.
 const auto& displays = juce::Desktop::getInstance().getDisplays();
 const auto* display  = displays.getDisplayForPoint (juce::Point<int> (x, y));
 const auto  area     = (display != nullptr) ? display->userArea
                                                 : juce::Rectangle<int> (0, 0, 1920, 1080);
    x = juce::jlimit (area.getX(), juce::jmax (area.getX(), area.getRight() - getWidth()), x);
    y = juce::jlimit (area.getY(), juce::jmax (area.getY(), area.getBottom() - getHeight()), y);


 setTopLeftPosition (x, y);
}


void FloatingTransportBar::savePosition() const
{
 const auto dir = getSettingsDir();
 if (! dir.exists())
        dir.createDirectory();


    juce::XmlElement xml ("FLOATING_TRANSPORT");
    xml.setAttribute ("x", getX());
    xml.setAttribute ("y", getY());
    xml.writeTo (getPositionFile());
}
