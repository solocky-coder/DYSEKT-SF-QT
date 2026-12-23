#include "PluginEditor.h"
#include "ui/SharpCorners.h"
#include "util/AppDataDir.h"
#include "ui/XivaLookAndFeel.h"
#include "ui/PluginEditorConstants.h"
#include "ui/LogoIcon.h"
#include "ui/UIHelpers.h"

#if JUCE_WINDOWS && ! XIVA_STANDALONE
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
#endif

// ========================== FILEPATH HELPERS ==========================
static juce::File getSettingsDir()
{
 return XivaPaths::appDataDir();
}
static juce::File getUserSettingsFile() { return getSettingsDir().getChildFile ("settings.yaml"); }
static juce::File getThemesDir() { return getSettingsDir().getChildFile ("themes"); }

// ========================= CLASS CONSTRUCTOR ==========================
XivaEditor::XivaEditor (XivaProcessor& p)
 : AudioProcessorEditor (p),
 processor (p),
 logoBar (p),
 headerBar (p),
 sliceLcd (p),
 sliceWaveformLcd (p),
 sf2Lcd (p),
 sf2WaveformLcd (p),
 multisamplerWaveformLcd (p),
 sliceLane (p),
 waveformView (p),
 waveformOverview (p),
 sliceControlBar (p),
 browserPanel (p),
 mixerPanel (p),
      eqPanel (p),
 sfzDropdown (p),
 sfzPlayerDropdown (p),
 shortcutsPanel (p)
{
 juce::LookAndFeel::setDefaultLookAndFeel (&lnf);
 setLookAndFeel (&lnf);
 colourBase = getTheme();

#if XIVA_STANDALONE
 // Standalone only: MainWindow constructs a single NetworkAudioProcessor
 // and passes it in as our XivaProcessor&. Reuse that same instance here
 // rather than creating a second one (see ArrangeView::setNetworkAudioProcessor).
 arrangeView.setNetworkAudioProcessor (dynamic_cast<NetworkAudioProcessor*> (&p));
#endif

 addChildComponent (sliceHeader);
 addChildComponent (sliceStrip);
 addChildComponent (sliceTable);   // Bench slicer dock; shown/placed in resized()
 addChildComponent (topBar);   // Bench layout only; shown/placed in resized()
 addAndMakeVisible (logoBar);
 logoBar.getProperties().set ("xivaThemeKey", "header");
 addAndMakeVisible (headerBar);
 headerBar.getProperties().set ("xivaThemeKey", "header");
 addChildComponent (navRail);   // Bench layout only; shown/placed in resized()
 for (auto* btn : { &headerBar.undoBtn, &headerBar.redoBtn, &headerBar.panicBtn, &headerBar.shortcutsBtn })
 btn->getProperties().set ("xivaThemeKey", "button");

 addAndMakeVisible (sliceLcd);
 sliceLcd.onMultisamplerZoneFieldEdited = [this] (int zoneIndex, int field, float value)
 {
     // Same target function as multisamplerWaveformLcd.onZoneParamEdited
     // below — SliceLcdDisplay's REV/LOOP/1SH flags and the waveform's
     // envelope-node drags both just report a SliceControlBar::SfzZoneField
     // id/value pair back to whichever SampleZone is at zoneIndex.
     multisamplerEditor.applySliceControlBarFieldEdit (zoneIndex, field, value);
 };
 addAndMakeVisible (sliceWaveformLcd);
 addAndMakeVisible (sf2Lcd);
 addAndMakeVisible (sf2WaveformLcd);
 sfzDropdown.setWaveformComponent (&sf2WaveformLcd);   // lives inside the SF2 panel (waveform + envelope nodes)
 addAndMakeVisible (multisamplerWaveformLcd);
 sf2Lcd.setVisible (false);
 sf2WaveformLcd.setVisible (false);
 multisamplerWaveformLcd.setVisible (false);   // shown only while uiMode == 1 (MULTISAMPLER)
 multisamplerWaveformLcd.onZoneParamEdited = [this] (int zoneIndex, int field, float value)
 {
     multisamplerEditor.applySliceControlBarFieldEdit (zoneIndex, field, value);
 };
 if (auto* cf = headerBar.getControlFrame())
 addAndMakeVisible (*cf);
 // UNDO/REDO/PANIC/cog now live inside the bottom of the control frame, so
 // headerBar must stack above it (the frame was added after headerBar).
 headerBar.toFront (false);
 addAndMakeVisible (transportBar);
 transportBar.getProperties().set ("xivaThemeKey", "header");

 addAndMakeVisible (sliceLane);
 sliceLane.getProperties().set ("xivaThemeKey", "darkBar");
 addAndMakeVisible (waveformView);
 waveformView.getProperties().set ("xivaThemeKey", "waveformBg");
 addAndMakeVisible (waveformOverview);
 addAndMakeVisible (sliceControlBar);
 sliceControlBar.getProperties().set ("xivaThemeKey", "darkBar");
  browserPanel.setVisible (false);
 addChildComponent (browserPanel);
 browserPanel.getProperties().set ("xivaThemeKey", "waveformBg");
 #if ! XIVA_STANDALONE
 mixerPanel.setVisible (false);
 addChildComponent (mixerPanel);
 mixerPanel.getProperties().set ("xivaThemeKey", "waveformBg");
 eqPanel.setVisible (false);
 addChildComponent (eqPanel);
#endif

 sfzDropdown.setVisible (false);
 addChildComponent (sfzDropdown);

 sfzPlayerDropdown.setVisible (false);
 addChildComponent (sfzPlayerDropdown);
 sfzPlayerDropdown.keysPanel.getProperties().set ("xivaThemeKey", "accent");
 sfzPlayerDropdown.onFileLoaded = [this] (const juce::File&)
 {
     sfzPlayer2PanelRestored = false;
 };

 // SliceControlBar::onSfzZoneParamEdited is intentionally left unwired —
// the SCB has no MULTISAMPLER-facing role any more, now that
// multisamplerEditor's own zoneLcd is both the display and edit surface
// for zone fields (see MultisamplerEditor.h's zoneLcd doc comment), and
// its own SAVE button (see MultisamplerEditor.h's saveButton doc comment)
// replaces the SCB's former SAVE button too — the SCB is never shown at
// all while MULTISAMPLER is the active tab any more, see resized(). This
// doesn't touch multisamplerWaveformLcd.onZoneParamEdited below, which is
// unrelated (ADSR envelope-node dragging on the waveform) and still wired
// to multisamplerEditor.applySliceControlBarFieldEdit as before.

 addChildComponent (multisamplerEditor); // hidden until the MULTISAMPLER tab (uiMode == 1) is active
 multisamplerEditor.getProperties().set ("xivaThemeKey", "accent");
 multisamplerEditor.onInstrumentChanged = [this]
 {
     // Keep the normal SFZ-PLAYER view's live keyboard highlighting
     // (sfzPlayerDropdown.keysPanel) in sync with MULTISAMPLER edits.
     // MULTISAMPLER's own SAVE button (on multisamplerEditor's toolbar)
     // already reflects its dirty state directly — see MultisamplerEditor::
     // paint() — so there's no SCB counterpart left to push it to any more.
     const auto keyzones = MultisamplerEditor::toKeyzones (multisamplerEditor.getInstrument());
     sfzPlayerDropdown.keysPanel.setKeyzones (keyzones);

#if XIVA_STANDALONE
     // The MULTISAMPLER instrument's Arranger track (the same singleton
     // .sfz-instrument track a browser/drop load creates via
     // pianoRollPanel.addSfzInstrumentTrack() below — see
     // SequencerTrack::makeSfzInstrument()'s doc comment for why this is
     // one track, not two) tracks the instrument's zone count 1:1: created
     // the moment the first zone is added (e.g. via Add Zone), removed the
     // moment none are left. addSfzTrack()/removeSfzTrack() are both
     // idempotent, so it's safe to call this on every edit — including the
     // one fired mid-way through a browser/drop load — rather than trying
     // to detect the exact 0<->nonzero transition or which workflow
     // triggered it here.
     static const juce::Colour kSfzTrackColour (0xFF9060D0);
     const auto& instrument = multisamplerEditor.getInstrument();
     if (instrument.zones.empty())
         processor.sequencer.removeSfzTrack();
     else
         processor.sequencer.addSfzTrack (instrument.name, 1, kSfzTrackColour);

     // One layer child track per zone (note range) of the instrument.
     {
         std::vector<SfzZone> zonesForLayers;
         for (const auto& kz : keyzones)
             zonesForLayers.push_back ({ kz.name.toStdString(), kz.loKey, kz.hiKey });

         int scannerDropped = 0;
         const auto layers = SfzLayerScanner::buildLayers (zonesForLayers, &scannerDropped);
         int budgetDropped = 0;
         processor.sequencer.syncSfzLayerTracks (layers, &budgetDropped);
         const int totalDropped = scannerDropped + budgetDropped;

         // This callback can fire repeatedly while editing zones. Warn once
         // while truncation persists, then re-arm after the instrument fits.
         static bool layerLimitWarningShown = false;
         if (totalDropped > 0 && ! layerLimitWarningShown)
         {
             juce::AlertWindow::showMessageBoxAsync (
                 juce::MessageBoxIconType::WarningIcon,
                 "SFZ Arranger Layer Limit",
                 juce::String (totalDropped) + " SFZ layer(s) could not get Arranger tracks because of the layer or 64-track project limit. Existing layers with MIDI clips were preserved. Reduce the number of distinct note ranges or remove unused tracks to show more layers.");
             layerLimitWarningShown = true;
         }
         else if (totalDropped == 0)
             layerLimitWarningShown = false;
     }
#endif

     // An edit here can be exactly the add/import/delete that changes what
     // the zone map/keyboard have to lay out, so re-run layout rather than
     // waiting for the next window resize to pick it up.
     resized();

     // Nothing to persist yet (Phase 4 / .metrokit isn't wired to plugin
     // state), but repaint so the panel's own dirty-dot indicator and any
     // future window-title "*" affordance stay current.
     repaint();
 };
 multisamplerEditor.onZoneSelectionOrEditChanged = [this]
 {
     // Pushes the selected zone's fields into sliceLcd and
     // multisamplerWaveformLcd via syncMultisamplerDisplay() — fires on a
     // selection click, a live drag, a drag commit, and a zoneLcd field
     // edit (see this callback's doc comment), so both waveform displays
     // stay in sync with MULTISAMPLER's selection/edits. zoneLcd's own
     // readout is handled entirely inside MultisamplerEditor and doesn't
     // need this callback.
     if (! isMultisamplerTabActive()) return;
     syncMultisamplerDisplay();
 };
 multisamplerEditor.onZoneHoverChanged = [this]
 {
     // Read-only preview: takes priority over the selection-driven display
     // (sliceLcd/multisamplerWaveformLcd) while the cursor is over a zone,
     // or cycling a stack via the wheel — falls back to the normal
     // selection display the moment it goes back to -1 (cursor left the
     // map).
     if (! isMultisamplerTabActive()) return;
     syncMultisamplerDisplay();
 };
 multisamplerEditor.onImportWarnings = [this] (const juce::String& sourceFileName,
                                                bool importSucceeded,
                                                const std::vector<SfzImporter::Warning>& warnings)
 {
     static const auto kindLabel = [] (SfzImporter::Warning::Kind k) -> juce::String
     {
         switch (k)
         {
             case SfzImporter::Warning::Kind::unsupportedOpcode:  return "Unsupported opcode";
             case SfzImporter::Warning::Kind::unsupportedHeader:  return "Unsupported header";
             case SfzImporter::Warning::Kind::missingSample:      return "Missing sample";
             case SfzImporter::Warning::Kind::malformedOpcode:    return "Import error";
             case SfzImporter::Warning::Kind::unresolvedInclude:  return "Unresolved #include";
             default:                                             return "Warning";
         }
     };

     // Cap the listed lines so a file with hundreds of stray opcodes doesn't
     // produce an unreadable wall of text — the point is to flag that
     // something was dropped/preserved-but-unedited, not to be a full lint
     // report. warnings is never empty when this fires (see
     // MultisamplerEditor::importSfzClicked()).
     constexpr int kMaxLines = 8;
     juce::StringArray lines;
     for (int i = 0; i < (int) warnings.size() && i < kMaxLines; ++i)
     {
         const auto& w = warnings[(size_t) i];
         juce::String line = kindLabel (w.kind);
         if (w.lineNumber > 0) line << " (line " << w.lineNumber << ")";
         if (w.detail.isNotEmpty()) line << ": " << w.detail;
         lines.add (line);
     }
     if ((int) warnings.size() > kMaxLines)
         lines.add (juce::String::fromUTF8 ("… and ") + juce::String ((int) warnings.size() - kMaxLines) + " more");

     messageOverlay = std::make_unique<MessageOverlay> (
         importSucceeded ? "Import Completed With Warnings" : "Import Failed",
         (importSucceeded ? juce::String ("Imported ") : juce::String ("Could not import "))
             + sourceFileName + (importSucceeded ? juce::String (juce::String::fromUTF8 (" — some data may not round-trip:")) : juce::String())
             + "\n\n" + lines.joinIntoString ("\n"),
         MessageOverlay::Kind::Warning);
     addAndMakeVisible (*messageOverlay);
     messageOverlay->setBounds (getLocalBounds());
     messageOverlay->toFront (true);
     messageOverlay->onDismiss = [this] { messageOverlay.reset(); };
 };
 multisamplerEditor.onConfirmDiscardIfDirty = [this] (std::function<void()> proceed)
 {
     // NEW / IMPORT SFZ clicked (inside MultisamplerEditor's own UI) while
     // the current instrument has unsaved edits — see that callback's
     // declaration comment and plan §5.6/§5.7. Same ConfirmOverlay pattern
     // as loadSfzIntoMultisampler() below uses for the browser/drop paths
     // (plan §5.8), just triggered from inside the panel instead of from a
     // load PluginEditor already knew about.
     confirmOverlay = std::make_unique<ConfirmOverlay> (
         "Unsaved Multisampler Changes",
         "This will replace the current MULTISAMPLER instrument. Unsaved "
         "changes will be lost.",
         "Replace",
         "Cancel");
     addAndMakeVisible (*confirmOverlay);
     confirmOverlay->setBounds (getLocalBounds());
     confirmOverlay->toFront (true);
     confirmOverlay->onResult = [this, proceed] (bool replace)
     {
         confirmOverlay.reset();
         if (replace)
             proceed();
     };
 };
 // When a new SF2/SFZ is loaded from the dropdown, reset the restore flag
 // so the timer re-populates the zone matrix on the next completed load.
 sfzDropdown.onFileLoaded = [this] (const juce::File&)
 {
     sfzPanelRestored = false;
 };

#if XIVA_STANDALONE
 // SFZ loaded → add one sequencer track automatically (channel 15, 0-based).
 // SF2 loaded → fires once preset list is ready; no tracks yet — user assigns
 // per-preset channels by right-clicking preset rows in the program grid.
#endif

 // SF2 preset right-clicked → user assigned a MIDI channel → create track.
 // NOTE: must run in BOTH standalone and plugin builds — mixerPanel is an
 // unconditional member (see PluginEditor.h), not standalone-only.
 // Only the sequencer piano-roll track is standalone-specific.
 sfzDropdown.onPresetChannelAssigned = [this] (const Sf2PresetInfo& preset, int midiChannel1Based)
 {
     // Keep the inline channel-FX panel in sync
     sfzDropdown.notifyPresetChannelChanged (preset, midiChannel1Based);

     // Update the SF2 mixer panel — rebuild strips from the current
     // preset→channel map so the new assignment appears immediately.
     mixerPanel.setActiveChannels (sfzDropdown.getProgramGrid().getPresets(),
                                   sfzDropdown.getProgramGrid().getPresetChannels());

#if XIVA_STANDALONE
     // Pick a colour based on the preset number (bank*128 + program).
     static const juce::Colour kPalette[] = {
         juce::Colour (0xFF4060A0), juce::Colour (0xFF60A040),
         juce::Colour (0xFFA04060), juce::Colour (0xFF40A0A0),
         juce::Colour (0xFFA0A040), juce::Colour (0xFF8060C0),
     };
     const int colIdx = (preset.bank * 128 + preset.preset) % 6;
     pianoRollPanel.addOrUpdateSfPresetTrack (preset, midiChannel1Based, kPalette[colIdx]);
#endif
 };

#if XIVA_STANDALONE
 // Track-header right-click on an SF track → change MIDI channel.
 pianoRollPanel.onSfTrackChannelChanged = [this] (int trackIndex, int midiChannel1Based)
 {
     const auto info = pianoRollPanel.getTrackInfo (trackIndex);
     if (info.type == TrackType::SfPlayer)
         pianoRollPanel.addOrUpdateSfPresetTrack (info.preset, midiChannel1Based, info.colour);
 };

 // Loading a real .sfz file previously never created its Arranger track —
 // addSfzInstrumentTrack() existed but nothing called it. Wire the one
 // official "load committed" callback so the SFZ-PLAYER gets an Arranger
 // track the same way SF2 presets do via onPresetChannelAssigned above.
 // Known gap: a few call sites in SfzPlayerDropdownPanel.cpp invoke
 // sfzPlayer2.loadFile() directly instead of routing through onFileChosen
 // (which is what fires onSfzFileLoaded), so those paths still won't
 // create/update the Arranger track. Left as-is for now — fixing every
 // load call site is a larger, separate cleanup.
 sfzPlayerDropdown.onSfzFileLoaded = [this] (const juce::File& f, bool isSfz)
 {
     if (! isSfz) return;
     static const juce::Colour kSfzTrackColour (0xFF9060D0);
     pianoRollPanel.addSfzInstrumentTrack (f.getFileNameWithoutExtension(), kSfzTrackColour);
 };
#endif
 shortcutsPanel.setVisible (false);
 addChildComponent (shortcutsPanel);
#if XIVA_STANDALONE
    // Both windows are genuine top-level windows. Arrange clips open the
    // piano roll independently rather than overlaying the main editor.
    arrangeView.onClipDoubleClicked = [this] (int trackIndex, int clipIndex)
    {
        pianoRollPanel.openFor (trackIndex, clipIndex);
    };

    // Chromatic Arranger rows rename the same source slice as other views.
    arrangeView.onTrackRenameRequested = [this] (int trackIndex)
    {
        const auto info = processor.sequencer.getTrackInfo (trackIndex);
       #if XIVA_STANDALONE
        // A MULTISAMPLER zone's layer track renames the zone itself (its name is the zone's name).
        if (info.isSfzLayer)
        {
            multisamplerEditor.promptRenameZoneForKeyRange (info.layerLoKey, info.layerHiKey);
            return;
        }
       #endif
        if (info.type != TrackType::ChromaticSlice || info.sliceIdx < 0)
            return;

        showSliceRenameOverlay (info.sliceIdx, info.name);
    };

    slotWindow.onCloseRequested = [this]
    {
        activeSlot = SlotContent::None;
        headerBar.setBodeActive (false);
        headerBar.setEqActive (false);
        headerBar.setSeqActive (false);
        syncMidiRouteMode();
        repaint();
    };

    // Keep the main header and MIDI routing in sync when the floating window's
    // own Mixer / Arranger switcher is used.
    slotWindow.onViewSelected = [this] (SlotWindowContent::Content selected)
    {
        const bool mixerSelected = selected == SlotWindowContent::Content::Mixer;
        activeSlot = mixerSelected ? SlotContent::Mixer : SlotContent::Seq;
        headerBar.setBodeActive (mixerSelected);
        headerBar.setEqActive (false);
        headerBar.setSeqActive (! mixerSelected);

        if (! mixerSelected)
            arrangeView.notifyCurrentTrack();

        syncMidiRouteMode();
        resized();
        repaint();
    };

    // Route live MIDI to the right engine based on which track type is selected.
    // SF-player track → Sequencer mode (channel mask already set by ArrangeView).
    // Slicer track (MainSlice / ChromaticSlice) → Slicer mode.
    // Nothing selected → Sequencer mode with mask=0 (no live input).
    arrangeView.onTrackTypeSelected = [this] (TrackType type, bool hasSelection, bool isSfzInstrument,
                                               int midiChannel1Based, int presetBank, int presetProgram)
    {
        if (activeSlot != SlotContent::Seq) return;
        using Mode = XivaProcessor::MidiRouteMode;
        processor.setMidiRouteMode (
            (hasSelection && type != TrackType::SfPlayer && type != TrackType::Granular)
                ? Mode::Slicer
                : Mode::Sequencer);

        // Switch the main UI (Slicer / SFZ-PLAYER / SF2-PLAYER tab) to match
        // whichever track was just selected in the Arranger, so the player
        // showing on screen always agrees with the selected track.
        arrangerPlayer = hasSelection ? (type == TrackType::SfPlayer ? (isSfzInstrument ? 1 : 2)
                                                                     : (type == TrackType::Granular ? 3 : 0))
                                      : -1;
        if (overviewPanel != nullptr) overviewPanel->setHighlightedPlayer (arrangerPlayer);

        // A locked overview stays on screen; the selected track's player is highlighted on it instead.
        if (hasSelection && ! (overviewLocked && uiMode == 4))
            setUiMode (arrangerPlayer);

        // A genuine SF2 preset track (SfPlayer, not the .sfz-instrument
        // flavour) was selected — follow the selection all the way and make
        // the SF2-PLAYER panel show the actual preset assigned to that
        // track, not just switch tabs and leave whatever was last clicked
        // highlighted. midiChannel1Based is unused here now (routing/mask
        // wiring already handled elsewhere) — presetBank/presetProgram are
        // the track's own preset link and what actually identifies the row.
        juce::ignoreUnused (midiChannel1Based);
        if (hasSelection && type == TrackType::SfPlayer && ! isSfzInstrument
            && presetBank >= 0 && presetProgram >= 0)
            sfzDropdown.selectPresetForTrack (presetBank, presetProgram);
    };

    // Arranger mute -> SF2 mixer mute. Only meaningful for genuine SF2
    // preset tracks; other track types have no matching channel strip.
    arrangeView.onTrackMutedForSync = [this] (int trackIndex, bool muted)
    {
        const auto info = processor.sequencer.getTrackInfo (trackIndex);
        if (info.type == TrackType::SfPlayer && ! info.isSfzInstrument
            && info.midiChannel >= 0 && info.midiChannel < 16)
        {
            processor.sfzPlayer.setChannelMuted (info.midiChannel, muted);
            mixerPanel.repaint();
        }
    };
#endif

    // Selecting a Mixer row switches the main UI to that track's player,
    // mirroring the Arranger behaviour above.
    mixerPanel.onTrackSelected = [this] (int mode) { setUiMode (mode); };

#if XIVA_STANDALONE
    // Keep SFZ zone selection synchronized in both directions. ArrangeView is
    // only part of the standalone build, so these callbacks must be guarded too.
    mixerPanel.onSfzZoneSelected = [this] (int loKey, int hiKey)
    {
        arrangeView.selectTrackForSfzZone (loKey, hiKey);
    };
    arrangeView.onSfzLayerSelected = [this] (int loKey, int hiKey)
    {
        mixerPanel.setSelectedSfzZoneRange (loKey, hiKey);
    };
#endif

#if XIVA_STANDALONE
    // Clicking an SF2 channel strip also focuses the matching arranger
    // track, and toggling its mute badge mirrors onto that track's own
    // mute (M button) — the two mute states would otherwise silently
    // diverge since they're stored independently (SfzPlayer::ChannelStrip
    // vs. SequencerTrack::enabled).
    mixerPanel.onSf2ChannelSelected = [this] (int channel0Based)
    {
        arrangeView.selectTrackForSfChannel (channel0Based);
    };
    mixerPanel.onSf2ChannelMuted = [this] (int channel0Based, bool muted)
    {
        const int trackIdx = processor.sequencer.findSfTrackForChannel (channel0Based);
        if (trackIdx >= 0)
            processor.sequencer.setTrackEnabled (trackIdx, ! muted);
        arrangeView.repaint();
    };

    // Same idea for the SF2 INSTRUMENT PANEL's own CHANNEL MIXER
    // (Sf2InstrumentWorkspace's channelFxPanel) — clicking a channel row
    // there focuses the matching arranger track, and its mute badge stays
    // in sync with that track's own mute (M button).
    sfzDropdown.onChannelSelectedForArranger = [this] (int channel0Based)
    {
        arrangeView.selectTrackForSfChannel (channel0Based);
    };
    sfzDropdown.onChannelMutedForArranger = [this] (int channel0Based, bool muted)
    {
        const int trackIdx = processor.sequencer.findSfTrackForChannel (channel0Based);
        if (trackIdx >= 0)
            processor.sequencer.setTrackEnabled (trackIdx, ! muted);
        arrangeView.repaint();
    };
#endif
 shortcutsPanel.onDismiss = [this] { toggleShortcutsPanel(); };
 shortcutsPanel.onThemeRequest = [this]
 {
 shortcutsPanel.setVisible (false);
 toggleThemeEditor();
 };
 // Interface mode toggle — switching routes through setUiMode() so the
 // original waveform UI is never destroyed, just hidden.
 headerBar.dualFrame().onUiModeChanged = [this] (int mode) { setUiMode (mode); };

 sliceLane.setWaveformView (&waveformView);

 browserPanel.onFileLoaded = [this]
 {
 // Close whichever browser mode is active once a file has been chosen
 if (initBrowserOpen)
 {
 initBrowserOpen = false;
 browserPanel.setVisible (false);
 headerBar.setBrowserActive (false);
 resized(); repaint();
 }
 else if (activeSlot == SlotContent::Browser)
 {
 toggleBrowserPanel();
 }
 };
 browserPanel.onLoadRequest = [this] (const juce::File& f)
 {
     const auto ext = f.getFileExtension().toLowerCase();
     // Opened from the overview / Grain Load button, or with the Overview / Grain tab showing:
     // route by the aimed player, or by file type and the arranger's selected track.
     if (browserTarget >= 0 || uiMode >= 3)
     {
         int player = browserTarget;
         if (player < 0)
         {
             if (ext == ".sfz")       player = 1;
             else if (ext == ".sf2")  player = 2;
             else if (uiMode == 3)    player = 3;
             else                     player = (arrangerPlayer == 1 || arrangerPlayer == 3) ? arrangerPlayer : 0;
         }
         browserTarget = -1;
         loadFromOverview (player, f);
         if (initBrowserOpen || activeSlot == SlotContent::Browser) toggleBrowserPanel();
         return;
     }
     if (uiMode == 0)
     {
         // SLICER: audio files only — SFZ/SF2 are silently ignored
         if (ext != ".sfz" && ext != ".sf2")
             showTrimDialog (f);
         return;
     }
     if (uiMode == 1)
     {
         // SFZ-PLAYER: .sfz only. MULTISAMPLER is now the one authoritative
         // load path for this — see loadSfzIntoMultisampler()'s declaration
         // comment (plan §5.5/§5.8).
         if (ext == ".sfz")
             loadSfzIntoMultisampler (f, true);
         else if (browserAddZone)
         {
             // ADD ZONE: close the browser so the trim / key-mapping overlays are visible.
             toggleBrowserPanel();
             multisamplerEditor.addZoneFromFile (f);
         }
         return;
     }
     if (uiMode == 2)
     {
        // SF2-PLAYER: SF2 files only. Routing through sfzDropdown.onFileChosen()
        // (rather than duplicating the load logic here) keeps that as the single
        // source of truth -- it also stores sfPlayerChannelMask, opens the SF2
        // program grid, and fires onFileLoaded, matching the drag-and-drop path.
         if (ext == ".sf2")
             sfzDropdown.onFileChosen (f);
     }
 };
 waveformView.onLoadRequest = [this] (const juce::File& f)
 {
     const auto ext = f.getFileExtension().toLowerCase();
     if (ext != ".sfz" && ext != ".sf2")
         showTrimDialog (f);
 };
 waveformView.onSfzPlayerFileDropped = [this] (const juce::File& f)
 {
     // Drag-and-drop equivalent of browserPanel.onLoadRequest's uiMode==1
     // branch — same loadSfzIntoMultisampler() authoritative path (plan
     // §5.5/§5.8), just never creates an Arranger track (see that method's
     // createArrangerTrack parameter comment — this path never did).
     loadSfzIntoMultisampler (f, false);
 };
 waveformView.onShortcutsToggle = [this] { toggleShortcutsPanel(); };
 waveformView.onRenameRequest = [this] (int sliceIdx, const juce::String& currentName)
 {
     showSliceRenameOverlay (sliceIdx, currentName);
 };
 waveformView.onTrimApplied = [this] (int s, int e)
 {
 processor.applyTrimToCurrentSample (s, e);
 processor.trimModeActive.store (false, std::memory_order_relaxed);
 waveformView.setTrimMode (false);
 trimSession.reset();

 // Destruction is deferred (callAsync) because this callback fires from
 // inside TrimDialog's button onClick — deleting it synchronously would
 // cause a use-after-free on the button.  We remove it as a child component
 // immediately though, so resized() no longer sees it and the trim bar
 // cannot flash behind the waveform view that opens right after.
 if (trimDialog != nullptr)
 {
     trimDialog->setVisible (false);
     trimDialog->setBounds ({});
     removeChildComponent (trimDialog.get());
 }
 juce::MessageManager::callAsync ([dlg = std::shared_ptr<TrimDialog> (std::move (trimDialog))] {});
 resized();
 repaint();
 };
 waveformView.onTrimCancelled = [this]
 {
 processor.trimModeActive.store (false, std::memory_order_relaxed);
 waveformView.setTrimMode (false);
 trimSession.reset();

 if (trimDialog != nullptr)
 {
     trimDialog->setVisible (false);
     trimDialog->setBounds ({});
     removeChildComponent (trimDialog.get());
 }
 juce::MessageManager::callAsync ([dlg = std::shared_ptr<TrimDialog> (std::move (trimDialog))] {});
 resized();
 repaint();
 };

 headerBar.onBodeToggle  = [this] { toggleMixerPanel(); };
 headerBar.onEqToggle    = [this] { toggleEqPanel(); };
 headerBar.onBrowserToggle = [this] { toggleBrowserPanel(); };
 headerBar.onWaveToggle = [this] { toggleSoftWave(); };
 headerBar.onMidiFollowToggle = [this] { toggleMidiFollow(); };
 headerBar.onShortcutsToggle = [this] { toggleShortcutsPanel(); };
#if XIVA_STANDALONE
    headerBar.onSeqToggle   = [this] { toggleSeqPanel(); };
#else
    headerBar.onSeqToggle   = nullptr;   // sequencer not present in VST3
#endif

 // Bench rail: forwards to exactly the same handlers the control frame uses.
#if XIVA_STANDALONE
 navRail.setSeqAvailable (true);
#else
 navRail.setSeqAvailable (false);
#endif
 browserPanel.onCloseRequested = [this] { if (initBrowserOpen || activeSlot == SlotContent::Browser) toggleBrowserPanel(); };
 addChildComponent (slicerLoadButton);
 slicerLoadButton.onClick = [this] { openBrowserForTab(); };
 sliceHeader.onLoad = [this] { openBrowserForTab(); };
 addChildComponent (slicerRecButton);
 addChildComponent (recordPanel);
 {
     auto openRec = [this] { recordPanelOpen = true; resized(); repaint(); };
     slicerRecButton.onClick = openRec;
     sliceHeader.onRecord    = openRec;
     recordPanel.onClose     = [this] { recordPanelOpen = false; resized(); repaint(); };
 }
 multisamplerEditor.onRequestBrowser = [this] (bool addZone) { openBrowserForTab (addZone); };
 sfzDropdown.onRequestBrowser = [this] { openBrowserForTab(); };
 navRail.onItem = [this] (NavRail::Item item)
 {
     // Choosing a tab (Slicer / Multi / SF2) while a panel covers the workspace closes that panel first,
     // otherwise the tab switches underneath the panel and nothing visibly happens.
     auto openTab = [this] (int mode)
     {
         if (initBrowserOpen || activeSlot == SlotContent::Browser) toggleBrowserPanel();
#if ! XIVA_STANDALONE
         // In the plugin these panels cover the workspace, so a tab click has to close them. In the
         // standalone app they are their own windows and stay open until the user closes them.
         else if (activeSlot == SlotContent::Mixer)                 toggleMixerPanel();
         else if (activeSlot == SlotContent::Eq)                    toggleEqPanel();
#endif
         setUiMode (mode);
         resized();
         repaint();
     };
     switch (item)
     {
         case NavRail::Slicer:   openTab (0);            break;
         case NavRail::Multi:    openTab (1);            break;
         case NavRail::Sf2:      openTab (2);            break;
         case NavRail::Browser:  toggleBrowserPanel(); break;
         case NavRail::Mixer:    toggleMixerPanel();   break;
         case NavRail::Eq:       toggleEqPanel();      break;
#if XIVA_STANDALONE
         case NavRail::Seq:      toggleSeqPanel(); break;
#endif
         case NavRail::Grain:    openTab (3);            break;
         case NavRail::Overview: openTab (4);            break;
         case NavRail::Settings: toggleShortcutsPanel(); break;
         default: break;
     }
 };

 ensureDefaultThemes();
 loadUserSettings();

 // If SF-Player mode was restored from settings, set up the panel.
 // loadUserSettings() sets uiMode directly (bypassing setUiMode), so
 // the timer-driven sfzPanelRestored path will call panelDidShow() once
 // sfzPlayer.isLoaded() becomes true (async after setStateInformation).
 if (uiMode == 1)
 {
     // SFZ-PLAYER: waveform view — no dropdown panel to restore
 }
 else if (uiMode == 2)
 {
     sfzDropdown.setVisible (true);
     // sfzPlayer2PanelRestored not needed for SF2 (preset grid populates via panelDidShow)
 }

 // Restore the correct MIDI route mode that matches the saved uiMode.
 // setUiMode() wasn't called by loadUserSettings(), so we must do this here.
 syncMidiRouteMode();
 processor.activeUiTab.store (uiMode, std::memory_order_relaxed);

 // Keep the tab strip in sync with the restored uiMode — without this the
 // tab highlight defaults to SLICER regardless of which mode was actually
 // restored, so it visually disagrees with the panels resized() shows.
 headerBar.dualFrame().setUiTab (uiMode);

 // Match the browser's file-type filter to the restored uiMode too — without
 // this it stays in kAddZone (Slicer: any audio file) even when uiMode is 1
 // or 2, so a non-.sf2/.sfz file picked from the browser silently fails to
 // load once onLoadRequest routes it by the real (restored) uiMode.
 syncBrowserMode();

 if (processor.sampleData.getSnapshot() == nullptr)
 processor.loadDefaultSampleIfNeeded();

 // Open the browser immediately so the user picks a sample on first launch.
 // initBrowserOpen is cleared automatically once a real sample is loaded.
 {
 auto snap = processor.sampleData.getSnapshot();
 const bool hasReal = snap != nullptr
 && snap->buffer.getNumSamples() > 0
 && ! snap->filePath.containsIgnoreCase ("XIVA_default.wav");
 if (! hasReal)
 {
 initBrowserOpen = true;
 browserPanel.setVisible (true);
 headerBar.setBrowserActive (true);
 }
 }

 // Initialise hasSampleLoaded from the real processor state NOW, before
 // setSize() triggers the first resized(). Without this, resized() runs
 // with hasSampleLoaded=false even when a sample is already present
 // (restored via setStateInformation), so the SCB and overview bounds are
 // wrong for the very first paint. The timerCallback would correct them
 // ~33ms later, but hosts often request a paint synchronously during
 // construction — producing the flash of broken layout that disappears on
 // the next open once async state has settled.
 {
     auto initSnap = processor.sampleData.getSnapshot();
     hasSampleLoaded = (initSnap != nullptr && initSnap->buffer.getNumSamples() > 0);
 }
 {
     // Same rationale, for the SFZ-PLAYER tab (sliceManager2/sampleData2).
     auto initSnap2 = processor.sampleData2.getSnapshot();
     hasSampleLoaded2 = (initSnap2 != nullptr && initSnap2->buffer.getNumSamples() > 0);
 }

 setWantsKeyboardFocus (true);
 setResizable (true, true);
 setResizeLimits (kBaseW / 2, kTotalH / 2, 3840, 2160);
 // No setFixedAspectRatio() here — see getDesignArea()/resized() for why:
 // we accept whatever size/aspect the host gives us. Vertical layout (sf)
 // tracks height; extra/less width reflows into the side LCD columns and
 // panel widths instead of forcing a uniform zoom or being letterboxed.
    //
    // Default to 90% of the primary display's usable area on BOTH axes,
    // independently — not capped at kInitW/kInitH ("1.5x design units").
    // That flat 1695x1317 cap used to be the actual ceiling on any screen
    // roomy enough to fit it uncapped (basically anything 1920x1200 or
    // bigger), so the window opened at the same modest fixed size
    // regardless of how much larger the display actually was — looking
    // like a small window sitting in the middle of the screen rather than
    // a window that fills it. There's no aspect lock and no reason to
    // prefer a fixed design size over the screen's own dimensions; just
    // fill 90% of whatever display we're on, leaving a small margin so
    // the title bar/edges stay visibly distinct from the screen edge.
    {
        const auto& displays = juce::Desktop::getInstance().getDisplays();
        const auto* primary  = displays.getPrimaryDisplay();
        const auto  userArea = (primary != nullptr)
                                   ? primary->userArea
                                   : juce::Rectangle<int> (0, 0, 1920, 1080);

        const int w = juce::roundToInt (userArea.getWidth()  * 0.90);
        const int h = juce::roundToInt (userArea.getHeight() * 0.90);
        setSize (w, h);
    }
 lastUiSnapshotVersion = processor.getUiSliceSnapshotVersion();
 startTimerHz (30);
}

XivaEditor::~XivaEditor()
{
 GranularWindow::closeIfOpen();
 recordPanel.discardIfRecording();
 juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
 setLookAndFeel (nullptr);
}

void XivaEditor::visibilityChanged()
{
 // applyWindowIcon() requires a peer (see LogoIcon.h) — the editor doesn't
 // have one yet during construction, so set the icon here once it's
 // actually shown rather than relying solely on the applyTheme() call sites.
 if (isVisible())
     applyWindowIcon (this);
}

// ── MIDI route mode helper ────────────────────────────────────────────────────
void XivaEditor::syncMultisamplerDisplay()
{
    const bool multiActive = isMultisamplerTabActive();
    const MultisamplerInstrument* instr = multiActive ? &multisamplerEditor.getInstrument() : nullptr;

    // Hover takes priority whenever the cursor is actually over the zone
    // map — including mid-cycle through a stacked overlap via the wheel
    // (see ZoneMapView::mouseWheelMove) — and falls back to the real
    // click-selection the instant hover goes back to -1 (cursor left the
    // map). This only drives sliceLcd/multisamplerWaveformLcd now — zoneLcd
    // (the MULTISAMPLER zone-field readout/editor) resolves its own display
    // independently inside MultisamplerEditor::refreshZoneLcdDisplay().
    //
    // If neither applies (mouse off the map, nothing clicked), fall back to
    // whichever zone was last legitimately shown this tab-visit rather than
    // going blank — tracked by id (lastMultisamplerZoneId), not index, so it
    // survives inserts/reordering, and re-resolved against the current zone
    // list every call so a deleted/replaced zone correctly drops back out.
    // That id is ONLY ever written from an actual hover/selection below —
    // never from this fallback branch — and is reset to null the instant the
    // tab isn't active, so a fresh entry into MULTISAMPLER (or the very first
    // paint on plugin load) always starts genuinely blank instead of popping
    // up a default zone nobody asked to see.
    //
    // Root-cause fix: the fallback is gated on getSelectedZoneCount() == 0,
    // not merely on getSelectedZoneIndex() < 0, which used to be true for
    // BOTH "0 selected" and "2+ selected" (getSelectedZoneIndex()'s -1
    // sentinel can't tell those apart — see its doc comment). A 2+
    // selection now falls through and blanks instead of freezing on
    // whatever single zone was selected right before.
    int zone = -1;
    if (multiActive)
    {
        const auto& zonesNow = multisamplerEditor.getInstrument().zones;
        const int hovered  = multisamplerEditor.getHoveredZoneIndex();
        const int selected = multisamplerEditor.getSelectedZoneIndex();
        const int selCount = multisamplerEditor.getSelectedZoneCount();
        if (hovered >= 0)
            zone = hovered;
        else if (selected >= 0)              // exactly one zone selected
            zone = selected;
        else if (selCount == 0 && lastMultisamplerZoneId != juce::Uuid::null())
        {
            for (size_t i = 0; i < zonesNow.size(); ++i)
                if (zonesNow[i].id == lastMultisamplerZoneId) { zone = (int) i; break; }
        }

        if (zone >= 0)
            lastMultisamplerZoneId = zonesNow[(size_t) zone].id;
    }
    else
    {
        lastMultisamplerZoneId = juce::Uuid::null();
    }

    sliceLcd.setMultisamplerSource (multiActive, instr, zone);
    if (multiActive)
        multisamplerWaveformLcd.setSource (instr, zone);
    else
        multisamplerWaveformLcd.clearSource();
}

void XivaEditor::syncMidiRouteMode()
{
    using Mode = XivaProcessor::MidiRouteMode;
    const Mode mode = (activeSlot == SlotContent::Seq) ? Mode::Sequencer
                    : (uiMode == 1)                    ? Mode::SfzPlayer2
                    : (uiMode == 2)                    ? Mode::SfPlayer
                                                       : Mode::Slicer;
    processor.setMidiRouteMode (mode);
}

void XivaEditor::syncBrowserMode()
{
    // Filter browser files to match the active tab:
    // Slicer → audio files only, SFZ-PLAYER → .sfz only, SF2-PLAYER → .sf2 only
    const int bt = browserTarget >= 0 ? browserTarget : uiMode;
    browserPanel.setBrowserMode (bt == 0 ? SfzFileBrowser::Mode::kAddZone
                                : bt == 1 ? ((browserAddZone && browserTarget < 0) ? SfzFileBrowser::Mode::kAddZone : SfzFileBrowser::Mode::kSfz)
                                : bt >= 3 ? SfzFileBrowser::Mode::kAddZone
                                             : SfzFileBrowser::Mode::kSf2);
}

// ── Interface mode switch ─────────────────────────────────────────────────────
// Loads a file picked on one of the overview cards, with the same code the
// player's own tab uses. Slicer samples and Multisampler zones need their trim /
// key-mapping overlays, so those two switch to their tab; the rest load in place.
void XivaEditor::openBrowserForPlayer (int player)
{
    browserTarget = player;
    browserAddZone = false;
    if (initBrowserOpen || activeSlot == SlotContent::Browser)
    {
        syncBrowserMode();
        resized();
        repaint();
        return;
    }
    toggleBrowserPanel();   // opens it; syncBrowserMode() runs inside
}

void XivaEditor::loadFromOverview (int player, const juce::File& f)
{
    const auto ext = f.getFileExtension().toLowerCase();
    switch (player)
    {
        case 0:
            if (ext == ".sfz" || ext == ".sf2") return;
            setUiMode (0);  resized();  repaint();
            showTrimDialog (f);
            break;
        case 1:
            if (ext == ".sf2") return;
            if (ext == ".sfz") { loadSfzIntoMultisampler (f, true); break; }
            setUiMode (1);  resized();  repaint();
            multisamplerEditor.addZoneFromFile (f);
            break;
        case 2:
            if (ext == ".sf2") sfzDropdown.onFileChosen (f);
            break;
        case 3:
            if (ext != ".sfz" && ext != ".sf2") processor.loadGranularFile (f);
            break;
        default: break;
    }
}

void XivaEditor::setUiMode (int mode)
{
 if (uiMode == mode) return;
 uiMode = mode;
 browserTarget = -1;   // a tab switch forgets any player aimed from the Overview / Grain Load button
 // Arranger-independent "which tab is active" signal — see the activeUiTab
 // doc comment in PluginProcessor.h. Must be set here (not derived from
 // midiRouteMode) because syncMidiRouteMode() below overwrites midiRouteMode
 // to Sequencer whenever the Arranger has focus.
 processor.activeUiTab.store (uiMode, std::memory_order_relaxed);
 // Leaving Slicer while a trim session is still pending (file load hasn't
 // finished yet, so trimSession->active is still false) must cancel that
 // session outright. Otherwise the timerCallback poll at the bottom of this
 // file later sees the load complete, flips trimSession->active to true, and
 // resized()'s `uiMode == 0 || trimActive` check then forces the Slicer's
 // waveform/trim layout back on top of whatever tab the user has since
 // switched to (e.g. SFZ-PLAYER) — trim is exclusively a Slicer flow (see
 // showTrimDialog's SF2/SFZ guard) and must never survive a tab switch away
 // from it.
 if (uiMode != 0 && trimSession != nullptr)
 {
     if (trimSession->active)
     {
         // A trim that's actually in progress (dialog open, waveform in trim
         // mode) needs the same teardown as onTrimCancelled — just resetting
         // trimSession isn't enough, since resized()'s trimActive check also
         // looks at trimDialog and waveformView's own trim-mode flag.
         processor.trimModeActive.store (false, std::memory_order_relaxed);
         waveformView.setTrimMode (false);
         if (trimDialog != nullptr)
         {
             trimDialog->setVisible (false);
             trimDialog->setBounds ({});
             removeChildComponent (trimDialog.get());
             juce::MessageManager::callAsync ([dlg = std::shared_ptr<TrimDialog> (std::move (trimDialog))] {});
         }
     }
     trimSession.reset();
 }
 // The SCB has no MULTISAMPLER-facing zone readout left to clear on tab
 // exit (zoneLcd lives inside MultisamplerEditor and keeps its own state
 // regardless of which tab is active — see MultisamplerEditor.h's zoneLcd
 // doc comment). multisamplerEditor's in-memory edits and dirty flag are
 // untouched by a tab switch either way (per §5.4 of the Multisampler
 // Implementation Plan — ordinary tab navigation must not lose edits).

 syncBrowserMode();

 // Keep the tab strip in sync (0=SLICER, 1=SFZ-PLAYER, 2=SF2-PLAYER)
 headerBar.dualFrame().setUiTab (uiMode);

 // Slicer note highlights must not appear on SF-player keyboards.
 sfzPlayerDropdown.keysPanel.setSlicerHighlightEnabled (uiMode == 0);

 // Route live MIDI to the active front-end.
 syncMidiRouteMode();

 // SFZ-player mode has no slice cap

 // Show waveform overview for slicer and sfz-player mode
 waveformOverview.setVisible (uiMode == 0);

 // Show/hide sfzDropdown based on mode. sfzPlayerDropdown is no longer
 // shown for any mode: SFZ-PLAYER is now a full second Slicer instance
 // (sliceManager2/voicePool2 — see WaveformView::activeSliceManager and
 // SliceLcdDisplay/SliceWaveformLcd's mode-aware paths), which fully
 // supersedes this panel's knobs/ADSR/file-loading UI built around the
 // now-disconnected sfzPlayer2 live engine.
 // Real tab order (see DualLcdControlFrame::drawTab): 0=SLICER, 1=SFZ-PLAYER, 2=SF2-PLAYER.
 // sfzDropdown drives sfPlayerChannelMask (FluidSynth / SF2-PLAYER), despite its name.
 sfzPlayerDropdown.setVisible (false);
 if (uiMode == 2)
 {
     // SF2-PLAYER: show sfzDropdown (SF2 program grid)
     sfzDropdown.setVisible (true);
     // Re-sync presetList from the processor and restore/reopen the program
     // grid. Without this, switching away to Slicer/SFZ-PLAYER and back left
     // the grid's own cached state stale — it never got a chance to refresh
     // between setVisible(false) and setVisible(true), so it came back empty
     // even though the file was still loaded the whole time.
     sfzDropdown.panelDidShow();
 }
 else
 {
     sfzDropdown.setVisible (false);
 }

 // Persist the new mode
 saveUserSettings (getTheme().name);

 resized();
 repaint();
}

// ─────────────────────────────────────────────────────────────────────────────
void XivaEditor::toggleBrowserPanel()
{
    if (initBrowserOpen || activeSlot == SlotContent::Browser) browserTarget = -1;   // closing: forget the aimed player

    // If the init browser is open, the first browser-button press simply
    // closes it — exactly like a normal close — so the view behind
    // (waveform or SFZ player) becomes immediately visible.
    if (initBrowserOpen)
    {
        initBrowserOpen = false;
        browserAddZone = false;
        syncBrowserMode();
        browserPanel.setVisible (false);
        headerBar.setBrowserActive (false);
        resized();
        repaint();
        return;
    }

    if (activeSlot == SlotContent::Browser)
    {
        activeSlot = SlotContent::None;
        browserAddZone = false;
        syncBrowserMode();
        browserPanel.setVisible (false);
        headerBar.setBrowserActive (false);
    }
    else
    {
        if (activeSlot == SlotContent::Mixer)
        {
            activeSlot = SlotContent::None;
#if XIVA_STANDALONE
            slotWindow.closeWindow();
#else
            mixerPanel.setVisible (false);
#endif
            headerBar.setBodeActive (false);
        }
        else if (activeSlot == SlotContent::Eq)
        {
#if XIVA_STANDALONE
            slotWindow.closeWindow();
#else
            eqPanel.setVisible (false);
#endif
            headerBar.setEqActive (false);
        }
        else if (activeSlot == SlotContent::Seq)
        {
#if XIVA_STANDALONE
            pianoRollPanel.closeWindow();
            slotWindow.closeWindow();
#endif
            headerBar.setSeqActive (false);
        }
        activeSlot = SlotContent::Browser;
        syncBrowserMode();   // browserPanel's mode is only otherwise set on an actual
                              // uiMode change (see setUiMode) — without this, opening
                              // the browser while staying on the same tab could leave
                              // it filtering for the wrong file type / previous tab's
                              // mode, so file selection silently failed to load.
        browserPanel.setVisible (true);
        headerBar.setBrowserActive (true);
    }
    resized();
    repaint();
}

// Opens the in-app browser for the current tab (Load / Add zone / Import SFZ / Browse SF2).
void XivaEditor::openBrowserForTab (bool addZone)
{
    browserAddZone = (uiMode == 1) && addZone;
    browserTarget = -1;   // opened from a tab's own Load button: route by that tab, not a stale overview target
    if (initBrowserOpen || activeSlot == SlotContent::Browser)
    {
        syncBrowserMode();
        resized();
        repaint();
        return;
    }
    toggleBrowserPanel();   // opens it; syncBrowserMode() runs inside
}

void XivaEditor::showTrimDialog (const juce::File& file, bool isRelink)
{
 // A new load (or relink) supersedes any previous pending trim session.
 // Without this, starting a second load before the first one's async decode
 // finishes left the old trimSession sitting around pointed at a file that's
 // no longer the one actually loading — the timerCallback poll further down
 // matches purely on sampleData's filePath, so it could later fire trim mode
 // for the wrong (stale) session, or hold trimActive true and force the
 // Slicer layout back on top of another tab for a load that has nothing to
 // do with trimming. Only safe to clear here because trimDialog itself is
 // still nullptr at this point for a genuinely new load — an already-active
 // session (trimDialog open) means the user is mid-trim and this function
 // isn't reached again until they finish or cancel it.
 if (trimSession != nullptr && ! trimSession->active)
     trimSession.reset();

 if (isRelink) {
 processor.loadFileAsync (file);
 return;
 }
 auto ext = file.getFileExtension().toLowerCase();
 // SF2/SFZ files are never routed here — handled exclusively by their own tabs.
 // Guard defensively so a future code path can't accidentally cross-load.
 if (ext == ".sf2" || ext == ".sfz")
     return;
 const int pref = processor.trimPreference.load (std::memory_order_relaxed);
 if (pref == XivaProcessor::TrimPrefNever) {
 processor.loadFileAsync (file);
 processor.zoom.store (1.0f);
 processor.scroll.store (0.0f);
 return;
 }
 if (pref == XivaProcessor::TrimPrefAsk) {
 juce::AudioFormatManager fm;
 fm.registerBasicFormats();
 std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (file));
 double duration = 0.0;
 if (reader != nullptr && reader->sampleRate > 0.0)
 duration = (double) reader->lengthInSamples / reader->sampleRate;

 if (duration < 5.0)
 {
 processor.loadFileAsync (file);
 processor.zoom.store (1.0f);
 processor.scroll.store (0.0f);
 return;
 }

 confirmOverlay = std::make_unique<ConfirmOverlay> (
 "Trim Sample?",
 "This sample is long. Would you like to trim it before slicing?",
 "Trim",
 "No Thanks");
 addAndMakeVisible (*confirmOverlay);
 confirmOverlay->setBounds (getLocalBounds());
 confirmOverlay->toFront (true);
 confirmOverlay->onResult = [this, file] (bool trim)
 {
 confirmOverlay.reset();
 if (trim)
 showTrimMode (file);
 else
 {
 processor.loadFileAsync (file);
 processor.zoom.store (1.0f);
 processor.scroll.store (0.0f);
 }
 };
 return;
 }
 showTrimMode (file);
}

void XivaEditor::showTrimMode (const juce::File& file)
{
 trimSession = std::make_unique<TrimSession>();
 trimSession->file = file;
 trimSession->active = false;

 processor.loadFileAsync (file);
 processor.zoom.store (1.0f);
 processor.scroll.store (0.0f);
}

void XivaEditor::toggleSoftWave()
{
 waveformMode = (waveformMode + 1) % 8;
 waveformView.setWaveformMode (waveformMode);
 waveformOverview.setWaveformMode (waveformMode);
 sf2WaveformLcd.setWaveformMode (waveformMode);
 sliceWaveformLcd.setWaveformMode (waveformMode);
 multisamplerWaveformLcd.setWaveformMode (waveformMode);
 headerBar.setBrowserActive (activeSlot == SlotContent::Browser);
 headerBar.setWaveMode (waveformMode);
 saveUserSettings (getTheme().name);
}

void XivaEditor::toggleMidiFollow()
{
 const bool newVal = ! processor.midiSelectsSlice.load();
 processor.midiSelectsSlice.store (newVal);
 headerBar.setMidiFollowActive (newVal);
}

void XivaEditor::toggleShortcutsPanel()
{
 const bool show = ! shortcutsPanel.isVisible();
 // Sync the current mode into the panel before showing it
 shortcutsPanel.setVisible (show);
 if (show)
 {
 shortcutsPanel.setBounds (getLocalBounds());
 shortcutsPanel.toFront (true);
 shortcutsPanel.grabKeyboardFocus();
 }
}

void XivaEditor::toggleSeqPanel()
{
    if (activeSlot == SlotContent::Seq)
    {
        activeSlot = SlotContent::None;
#if XIVA_STANDALONE
        pianoRollPanel.closeWindow();
        slotWindow.closeWindow();
        processor.sequencer.setSelectedTrack (-1);
        processor.sequencer.setSelectedSfLiveChannels (0);
        processor.sequencer.setRecordingTrack (-1);
#endif
        headerBar.setSeqActive (false);
        syncMidiRouteMode();
    }
    else
    {
        if (activeSlot == SlotContent::Browser)
        {
            browserPanel.setVisible (false);
            headerBar.setBrowserActive (false);
        }
#if XIVA_STANDALONE
        else if (activeSlot == SlotContent::Mixer)
        {
            slotWindow.closeWindow();
            headerBar.setBodeActive (false);
        }
        else if (activeSlot == SlotContent::Eq)
        {
            slotWindow.closeWindow();
            headerBar.setEqActive (false);
        }
#else
        else if (activeSlot == SlotContent::Mixer)
        {
            mixerPanel.setVisible (false);
            headerBar.setBodeActive (false);
        }
        else if (activeSlot == SlotContent::Eq)
        {
            eqPanel.setVisible (false);
            headerBar.setEqActive (false);
        }
#endif
        activeSlot = SlotContent::Seq;
#if XIVA_STANDALONE
        slotWindow.showArrange();
        arrangeView.notifyCurrentTrack();
#endif
        headerBar.setSeqActive (true);
        syncMidiRouteMode();
    }
    resized();
    repaint();
}

juce::String XivaEditor::resolveThemeKeyAt (juce::Component* hit, juce::Point<int> posInEditor)
{
    if (hit == nullptr || hit == this)
        return "background";

    if (hit == &mixerPanel || mixerPanel.isParentOf (hit))
    {
        const auto localPt = mixerPanel.getLocalPoint (this, posInEditor);
        const auto key = mixerPanel.themeKeyAt (localPt);
        if (key.isNotEmpty())
            return key;
        return "waveformBg"; // header / master row / outer shell — no specific cell
    }

    if (hit == &sliceControlBar || sliceControlBar.isParentOf (hit))
    {
        const auto localPt = sliceControlBar.getLocalPoint (this, posInEditor);
        const auto key = sliceControlBar.themeKeyAt (localPt);
        if (key.isNotEmpty())
            return key;
        return "darkBar"; // ADSR knobs, or empty space between cells
    }

    for (auto* c = hit; c != nullptr && c != this; c = c->getParentComponent())
    {
        const auto& key = c->getProperties()["xivaThemeKey"];
        if (! key.isVoid())
            return key.toString();
    }
    return {};
}

#if XIVA_STANDALONE
void XivaEditor::setSlotWindowPickModeActive (bool active)
{
    slotWindow.getContent().setPickModeActive (active, [this] (const juce::String& key)
    {
        if (themeEditorPanel != nullptr)
            themeEditorPanel->selectByKey (key);
    });
}
#endif

// ── Live theme refresh ────────────────────────────────────────────────────────
namespace
{
    // Widgets store explicit colours (setColour (id, getTheme().x)) when they are built, so a plain
    // repaint keeps drawing the OLD theme. Re-tint every stored colour that matches a colour of the
    // previous theme (exact match, or same RGB with another alpha) to the new theme's colour.
    struct ColourMap { std::vector<std::pair<juce::Colour, juce::Colour>> pairs; };

    ColourMap makeColourMap (const ThemeData& o, const ThemeData& n)
    {
        ColourMap m;
        auto add = [&m] (juce::Colour a, juce::Colour b) { if (a != b) m.pairs.emplace_back (a, b); };
        add (o.background, n.background);   add (o.waveformBg, n.waveformBg);
        add (o.darkBar, n.darkBar);         add (o.foreground, n.foreground);
        add (o.header, n.header);           add (o.waveform, n.waveform);
        add (o.selectionOverlay, n.selectionOverlay);
        add (o.lockActive, n.lockActive);   add (o.lockInactive, n.lockInactive);
        add (o.gridLine, n.gridLine);       add (o.accent, n.accent);
        add (o.button, n.button);           add (o.buttonHover, n.buttonHover);
        add (o.separator, n.separator);
        for (int i = 0; i < ThemeData::kSlicePaletteSize; ++i) add (o.slicePalette[i], n.slicePalette[i]);
        return m;
    }

    void retintTree (juce::Component& c, const ColourMap& m)
    {
        auto& props = c.getProperties();
        bool changed = false;
        for (int i = 0; i < props.size(); ++i)
        {
            const auto name = props.getName (i).toString();
            if (! name.startsWith ("jcclr_")) continue;
            const juce::Colour cur ((juce::uint32) (int) props.getValueAt (i));
            for (auto& pr : m.pairs)
            {
                if (cur == pr.first)
                {
                    props.set (props.getName (i), (int) pr.second.getARGB());
                    changed = true; break;
                }
                if (cur.getARGB() << 8 == pr.first.getARGB() << 8 && cur.getAlpha() != pr.first.getAlpha())
                {
                    props.set (props.getName (i), (int) pr.second.withAlpha (cur.getAlpha()).getARGB());
                    changed = true; break;
                }
            }
        }
        if (changed) c.repaint();
        for (auto* child : c.getChildren())
            retintTree (*child, m);
    }
}

void XivaEditor::refreshTheme()
{
    if (themeRefreshPending) return;
    themeRefreshPending = true;
    juce::Component::SafePointer<XivaEditor> safe (this);
    juce::MessageManager::callAsync ([safe]
    {
        if (safe == nullptr) return;
        safe->themeRefreshPending = false;
        safe->refreshThemeNow();
    });
}

void XivaEditor::refreshThemeNow()
{
    const ThemeData& t = getTheme();

    const auto map = makeColourMap (colourBase, t);
    const bool flatChanged = colourBase.isFlat() != t.isFlat();
    colourBase = t;

    if (flatChanged)
    {
        setLookAndFeel (t.isFlat() ? (juce::LookAndFeel*) &benchLnf : (juce::LookAndFeel*) &lnf);
        resized();   // Bench adds/removes the nav rail
    }
    lnf.setColour (juce::ResizableWindow::backgroundColourId, t.background);
    benchLnf.setColour (juce::ResizableWindow::backgroundColourId, t.background);

    if (! map.pairs.empty())
    {
        retintTree (*this, map);
       #if XIVA_STANDALONE
        retintTree (slotWindow, map);
        retintTree (pianoRollPanel, map);
       #endif
    }

    sendLookAndFeelChange();
   #if XIVA_STANDALONE
    slotWindow.sendLookAndFeelChange();
    pianoRollPanel.sendLookAndFeelChange();
   #endif
    repaint();
}

void XivaEditor::toggleThemeEditor()
{
 if (themeEditorPanel != nullptr)
 {
 themeEditorPanel.reset();
 if (pickOverlay != nullptr)
 pickOverlay->setVisible (false);
 #if XIVA_STANDALONE
 setSlotWindowPickModeActive (false);
 #endif
 repaint();
 return;
 }

 themeEditorPanel = std::make_unique<ThemeEditorPanel> (getThemesDir());

 themeEditorPanel->onThemeChanged = [this] (const ThemeData& t)
 {
 setTheme (t);
 processor.sliceManager.setSlicePalette (t.slicePalette);
 refreshTheme();
 };

 themeEditorPanel->onThemeSaved = [this] (const juce::String& name)
 {
 processor.sliceManager.setSlicePalette (getTheme().slicePalette);
 saveUserSettings (name);
 repaint();
 };

 themeEditorPanel->onDismiss = [this] { toggleThemeEditor(); };

 // PICK mode: let the user click a widget in the live plugin UI (not just
 // the Theme Editor's own preview strip) to select the matching row.
 themeEditorPanel->onPickModeChanged = [this] (bool active)
 {
 if (pickOverlay == nullptr)
 {
 pickOverlay = std::make_unique<ThemePickOverlay>();
 addChildComponent (*pickOverlay);
 pickOverlay->onPick = [this] (juce::Point<int> pos)
 {
 pickOverlay->setVisible (false);
 auto* hit = getComponentAt (pos);
 auto key = resolveThemeKeyAt (hit, pos);
 pickOverlay->setVisible (true);
 if (themeEditorPanel != nullptr && key.isNotEmpty())
 themeEditorPanel->selectByKey (key);
 };
 }
 pickOverlay->setBounds (getLocalBounds());
 pickOverlay->setVisible (active);
 if (active) pickOverlay->toFront (false);

 #if XIVA_STANDALONE
 setSlotWindowPickModeActive (active);
 #endif
 };

 themeEditorPanel->show();
}

// ── Waveform frame rect helper ────────────────────────────────────────────────
static juce::Rectangle<float> waveformFrameRect (const XivaEditor& ed,
                                                  const juce::Rectangle<int>& wvBounds,
                                                  bool hasTrimDialog)
{
 const auto& da = ed.getDesignArea();
 const float sf = (float) da.getHeight() / (float) kTotalH;
 const int kFrameInset = juce::roundToInt (4.0f * sf);
 // Start right of the Bench nav rail (if shown) and end at the design area's right edge.
 const int left = ed.getContentLeft();
 const int kFX = left + juce::roundToInt (kMargin * sf);
 int kFW = da.getRight() - juce::roundToInt (kMargin * sf) - kFX;
 // Bench: the inspector panel sits to the right of the frame; stop the frame before it.
 const auto insp = ed.getInspectorBounds();
 if (insp.getWidth() > 0 && insp.getX() > kFX)
     kFW = insp.getX() - juce::roundToInt (kMargin * sf) - kFX;
 const int trimExtra = 0;   // the trim card is its own card below the frame
 (void) hasTrimDialog;
 return { (float) kFX,
 (float) wvBounds.getY() - kFrameInset,
 (float) kFW,
 (float) (wvBounds.getHeight() + trimExtra + kFrameInset * 2) };
}

void XivaEditor::paint (juce::Graphics& g)
{
 g.fillAll (getTheme().background);

 // Draw the CRT frame in waveform mode, or whenever trim mode forces the waveform visible
 const bool wvVisible  = waveformView.isVisible() && waveformView.getHeight() > 0;

 if (wvVisible)
 {
 const auto& frameSrc = waveformView.getBounds();
 const auto outerF = waveformFrameRect (*this, frameSrc, trimDialog != nullptr);

 if (getTheme().isFlat())
 {
     g.setColour (getTheme().waveformBg);
     xivaSharp::fill (g, outerF, getTheme().cornerRadius);
 }
 else
 {
 juce::ColourGradient outerGrad (juce::Colour (0xFF131313), 0.f, outerF.getY(),
 juce::Colour (0xFF0E0E0E), 0.f, outerF.getBottom(), false);
 g.setGradientFill (outerGrad);
 xivaSharp::fill (g, outerF, 0.0f);

 const float sf = (float) designArea.getHeight() / (float) kTotalH;
 const auto screenF = outerF.reduced (4.0f * sf);
 UIHelpers::drawTexturedPanel (g, screenF, getTheme().darkBar.darker (0.55f),
                                UIHelpers::PanelZone::Instrument, 2.0f);

 juce::ColourGradient glow (getTheme().accent.withAlpha (0.06f), 0.f, screenF.getY(),
 juce::Colours::transparentBlack, 0.f, screenF.getY() + 20.f, false);
 g.setGradientFill (glow);
 xivaSharp::fill (g, screenF, 0.0f);
 }
 }
}

void XivaEditor::paintOverChildren (juce::Graphics& g)
{
 const bool modalActive = (midiLearnBackdrop != nullptr)
 || shortcutsPanel.isVisible()
 || (confirmOverlay != nullptr)
 || (renameOverlay != nullptr)
 || (messageOverlay != nullptr)
 || (themeEditorPanel != nullptr);
 if (modalActive) return;

 const bool wvVisible  = waveformView.isVisible() && waveformView.getHeight() > 0;

 // Scale all border pixel amounts proportionally to avoid sub-pixel overlap
 // at non-integer UI scales (1.5×, 1.75× etc.)
 const float sf = (float) designArea.getHeight() / (float) kTotalH;

 if (wvVisible)
 {
 const auto& frameSrc = waveformView.getBounds();
 const auto outerF = waveformFrameRect (*this, frameSrc, trimDialog != nullptr);
 const auto ac = getTheme().accent;

 if (getTheme().isFlat())
 {
     g.setColour (getTheme().separator);
     xivaSharp::draw (g, outerF.reduced (0.5f * sf), getTheme().cornerRadius, 1.0f * sf);
 }
 else
 {
 // Clip to outerF so the expanded outer-glow border cannot bleed into the
 // margin columns or below the SCB boundary, which would produce thin
 // accent-coloured hairlines at the pad-grid edges in pad view.
 {
     juce::Graphics::ScopedSaveState clip (g);
     g.reduceClipRegion (outerF.expanded (1.0f * sf).toNearestInt());
     g.setColour (ac.withAlpha (0.18f));
     xivaSharp::draw (g, outerF.expanded (1.0f * sf), 0.0f, 1.0f * sf);
 }

 g.setColour (ac.withAlpha (0.60f));
 xivaSharp::draw (g, outerF.reduced (0.5f * sf), 0.0f, 1.5f * sf);

 const auto screenF = outerF.reduced (4.0f * sf);
 g.setColour (ac.withAlpha (0.30f));
 xivaSharp::draw (g, screenF.expanded (0.5f * sf), 0.0f, 1.0f * sf);
 }
 }

 // SFZ player frame border — identical recipe and width as the waveform frame
 const bool sfzVisible = (sfzDropdown.isVisible() && sfzDropdown.getHeight() > 0)
                        || (sfzPlayerDropdown.isVisible() && sfzPlayerDropdown.getHeight() > 0);
 if (sfzVisible)
 {
 const juce::Rectangle<int> sfzActiveBounds =
     sfzDropdown.isVisible()     ? sfzDropdown.getBounds()
     : sfzPlayerDropdown.isVisible() ? sfzPlayerDropdown.getBounds()
                                     : juce::Rectangle<int>();
 const auto outerF = waveformFrameRect (*this, sfzActiveBounds, false);
 const auto ac = getTheme().accent;

 if (getTheme().isFlat())
 {
     g.setColour (getTheme().separator);
     xivaSharp::draw (g, outerF.reduced (0.5f * sf), getTheme().cornerRadius, 1.0f * sf);
 }
 else
 {

 {
     juce::Graphics::ScopedSaveState clip (g);
     g.reduceClipRegion (outerF.expanded (1.0f * sf).toNearestInt());
     g.setColour (ac.withAlpha (0.18f));
     xivaSharp::draw (g, outerF.expanded (1.0f * sf), 0.0f, 1.0f * sf);
 }

 g.setColour (ac.withAlpha (0.60f));
 xivaSharp::draw (g, outerF.reduced (0.5f * sf), 0.0f, 1.5f * sf);

 g.setColour (ac.withAlpha (0.30f));
 xivaSharp::draw (g, outerF.reduced (4.0f * sf), 0.0f, 1.0f * sf);
 }
 }

 // Slot-panel frame border (Browser / Mixer / EQ / Sequencer) — same recipe
 // as the waveform and SFZ frames above. resized() hides waveformView/
 // padGridView/sfzDropdown/sfzPlayerDropdown whenever one of these slot
 // panels takes over the workspace, so without this block none of them
 // ever got a closing border — the window just stopped abruptly after
 // their content.
 {
 juce::Rectangle<int> slotBounds;
 bool slotPanelVisible = false;

 if (browserPanel.isVisible() && browserPanel.getHeight() > 0)
 { slotBounds = browserPanel.getBounds(); slotPanelVisible = true; }
#if ! XIVA_STANDALONE
 else if (mixerPanel.isVisible() && mixerPanel.getHeight() > 0)
 { slotBounds = mixerPanel.getBounds(); slotPanelVisible = true; }
 else if (eqPanel.isVisible() && eqPanel.getHeight() > 0)
 { slotBounds = eqPanel.getBounds(); slotPanelVisible = true; }
#endif

 if (slotPanelVisible)
 {
 const auto outerF = waveformFrameRect (*this, slotBounds, false);
 const auto ac = getTheme().accent;

 if (getTheme().isFlat())
 {
     g.setColour (getTheme().separator);
     xivaSharp::draw (g, outerF.reduced (0.5f * sf), getTheme().cornerRadius, 1.0f * sf);
 }
 else
 {

 {
     juce::Graphics::ScopedSaveState clip (g);
     g.reduceClipRegion (outerF.expanded (1.0f * sf).toNearestInt());
     g.setColour (ac.withAlpha (0.18f));
     xivaSharp::draw (g, outerF.expanded (1.0f * sf), 0.0f, 1.0f * sf);
 }

 g.setColour (ac.withAlpha (0.60f));
 xivaSharp::draw (g, outerF.reduced (0.5f * sf), 0.0f, 1.5f * sf);

 g.setColour (ac.withAlpha (0.30f));
 xivaSharp::draw (g, outerF.reduced (4.0f * sf), 0.0f, 1.0f * sf);
 }
 }
 }

 // Logo frame border
 if (logoBar.isVisible() && logoBar.getHeight() > 0)
 {
 const auto ac = getTheme().accent;
 const juce::Rectangle<float> logoF (logoBar.getBounds().toFloat()
 .withTrimmedTop (4.0f * sf));
 if (getTheme().isFlat())
 {
     g.setColour (getTheme().separator);
     xivaSharp::draw (g, logoF.reduced (0.5f * sf), 0.0f, 1.0f * sf);
 }
 else
 {
 g.setColour (ac.withAlpha (0.18f));
 xivaSharp::draw (g, logoF.expanded (1.0f * sf), 0.0f, 1.0f * sf);
 g.setColour (ac.withAlpha (0.72f));
 xivaSharp::draw (g, logoF.reduced (0.5f * sf), 0.0f, 1.5f * sf);
 g.setColour (ac.withAlpha (0.18f));
 xivaSharp::draw (g, logoF.reduced (2.0f * sf), 0.0f, 1.0f * sf);
 }
 }

 // Full-window accent frame
 {
 const auto ac = getTheme().accent;
 const juce::Rectangle<float> win (getLocalBounds().toFloat());
 if (getTheme().isFlat())
 {
     g.setColour (getTheme().separator);
     xivaSharp::draw (g, win.reduced (2.0f * sf), 0.0f, 1.0f * sf);
 }
 else
 {
 g.setColour (ac.withAlpha (0.60f));
 xivaSharp::draw (g, win.reduced (2.0f * sf), 0.0f, 1.5f * sf);
 g.setColour (ac.withAlpha (0.14f));
 xivaSharp::draw (g, win.reduced (4.0f * sf), 0.0f, 1.0f * sf);
 }
 }
}

void XivaEditor::resized()
{
 // Re-clamp the live resize ceiling to whichever monitor we're currently
 // on. setResizeLimits() in the constructor set a flat, screen-agnostic
 // max of 3840x2160 — fine for the corner-resizer's min/max plumbing in
 // general, but on any monitor smaller than that, nothing stops the user
 // from dragging the handle taller/wider than the actual screen. Hosts
 // generally trust whatever max size a plugin reports rather than
 // re-clamping it themselves, so the window just runs off the bottom/
 // right edge of the display with no scrolling — clipping whatever
 // painted content (e.g. a panel's closing border) happens to land past
 // the visible edge. setResizeLimits() only updates stored numbers on
 // the constrainer, not the component's own bounds, so calling it here
 // on every resized() (including mid-drag) is safe and won't recurse.
 {
     const auto& displays = juce::Desktop::getInstance().getDisplays();
     const auto* display  = displays.getDisplayForRect (getScreenBounds());
     const auto  userArea = (display != nullptr) ? display->userArea
                                                   : juce::Rectangle<int> (0, 0, 3840, 2160);

     // No safety-margin shrink here (e.g. ×0.95) — that was leaving a strip
     // of dead host background on one edge whenever the host maximized its
     // own floating window to exactly userArea: the host's frame filled the
     // full screen, but our component refused to grow that last few percent
     // to match. userArea is already the screen's usable area (monitor
     // minus OS taskbar etc.), so clamping our own ceiling to exactly that
     // is the correct "don't run off-screen" limit with no extra shrink.
     const int maxW = juce::jmax (kBaseW  / 2, userArea.getWidth());
     const int maxH = juce::jmax (kTotalH / 2, userArea.getHeight());

     setResizeLimits (kBaseW / 2, kTotalH / 2, maxW, maxH);
 }

 // ── Layout area: no aspect lock ─────────────────────────────────────────────
 // The editor accepts whatever size the host gives it (see the constructor —
 // no setFixedAspectRatio()). designArea is just the full local bounds now;
 // kept as a member/getter so the helper functions below don't need a
 // separate code path. The scale factor `sf` is derived from HEIGHT only —
 // every vertical region in this layout (logo, LCD rows, button bar, slice
 // control bar, etc.) is a fixed proportion of kTotalH stacked top-to-bottom
 // with no slack to absorb extra/less height, so it has to track height
 // directly. Width has no such constraint: the side LCD columns and the
 // waveform/browser/panel widths below are already computed as "whatever's
 // left after the fixed-width centre column," so extra width from a wider
 // host window flows straight into those instead of needing a letterbox —
 // a wider window just reveals more side-panel space, it doesn't zoom the
 // whole UI up.
 designArea = getLocalBounds();
 const float sf = (float) getHeight() / (float) kTotalH;
 auto si = [sf](int v) -> int { return juce::roundToInt ((float) v * sf); };

 // Keep popup menu item heights in sync with the window scale.
 XivaLookAndFeel::setMenuScale (sf);

 auto area = designArea;
 if (grainPanel != nullptr) grainPanel->setVisible (false);   // re-shown by the Grain tab branch below
 if (overviewPanel != nullptr) overviewPanel->setVisible (false);   // re-shown by the Players tab branch below

 // ── Bench layout: left navigation rail ───────────────────────────────────
 // Takes a strip off the left edge; everything below flows into what is left.
 // Other themes never show the rail, so their layout is unchanged.
 if (getTheme().isBench())
 {
     navRail.setVisible (true);
     navRail.setBounds (area.removeFromLeft (si (NavRail::kDesignWidth)));
     syncNavRail();
 }
 else
 {
     navRail.setVisible (false);
     navRail.setBounds ({});
 }

 // ── Top strip ─────────────────────────────────────────────────────────────
 // In PAD mode shrink LCD rows to 65% — frees ~116px for the pad grid
 const bool bench = getTheme().isBench();
 juce::Rectangle<int> trimCardRect;
 // (old note) Bench slicer: the top LCD row is slimmed to a single readout (the main waveform view
 // below already shows the waveform), which gives the waveform and slice list more room.
 bool benchInspector = false;
 {
#if XIVA_STANDALONE
     const bool slotBlocks = (activeSlot == SlotContent::Browser);
#else
     const bool slotBlocks = (activeSlot != SlotContent::None);
#endif
     auto snap = processor.sampleData.getSnapshot();
     const bool realSample = hasSampleLoaded && snap != nullptr
                             && ! snap->filePath.containsIgnoreCase ("XIVA_default.wav");
     benchInspector = bench && uiMode == 0 && trimDialog == nullptr && realSample && ! slotBlocks;
 }
 // Bench slicer view: the LCD row becomes a slim header card (file, slicing controls).
 // Bench slicer tab with a panel open (browser / mixer / EQ / sequencer) or no sample yet: the LCD row is
 // not needed, so the panel gets the whole area under the top bar.
 const bool benchMulti = bench && isMultisamplerTabActive() && trimDialog == nullptr;   // Multi tab: LCD row folds into the layout below
 const bool benchNoLcd = (bench && uiMode == 0 && trimDialog == nullptr && ! benchInspector) || benchMulti
                       || (bench && (uiMode >= 2) && trimDialog == nullptr);   // SF2 tab: the workspace fills the area
 const bool benchTrim = bench && uiMode == 0 && trimDialog != nullptr;   // trim bar open: header card + trim card
 const int lcdRowH = (benchInspector || benchTrim) ? si (SliceHeaderCard::kDesignHeight + 8)
                   : benchNoLcd     ? 0
                                    : si (kLcdRowH);
 const int ctrlFrmH = si (kCtrlFrameH);
 // Bench: a slim top bar replaces the logo strip, and the centre control column goes away.
 juce::Rectangle<int> topBarBounds;
 if (bench) topBarBounds = area.removeFromTop (si (TopBar::kDesignHeight));
 const int centreW = bench ? 0 : si (kCtrlFrameW);
 const int kTopStripH = (bench ? 0 : si (kLogoH)) + lcdRowH;
 auto topArea = area.removeFromTop (kTopStripH);
 auto topRow = topArea.reduced (si (kMargin), benchNoLcd ? 0 : si (4));
 const auto topRowFull = topRow;

 // Leftover horizontal space after the fixed-width centre column and its
 // margins, split evenly between the two side LCD columns. This is what
 // actually reflows on a wider/narrower host window now that width isn't
 // aspect-locked to height — clamped at 0 so an extremely narrow window
 // (near the resize-limit floor) can't drive this negative.
 const int sideW = juce::jmax (0, (topRow.getWidth() - centreW - si (kMargin) * 2) / 2);
 // Show/hide LCD panels per mode.
 // Real tab order: 0=SLICER, 1=SFZ-PLAYER, 2=SF2-PLAYER.
 // sliceLcd/sliceWaveformLcd are mode-aware (see WaveformView's
 // activeSliceManager/activeVoicePool pattern) and cover BOTH the Slicer
 // and SFZ-PLAYER tabs. SF2-PLAYER still uses its own dedicated panels.
 // MULTISAMPLER is a third case: its zones live in MultisamplerInstrument,
 // a model that isn't synced back into sliceManager2/sampleData2 (see
 // SliceControlBar::paint's identical carve-out for the SCB's own zone
 // readout). Both LCDs now read directly from the selected SampleZone via
 // setMultisamplerSource() (see the sync call below and
 // onZoneSelectionOrEditChanged's hookup near the constructor) instead of
 // going blank while MULTISAMPLER is open.
 const bool sf2Mode = (uiMode == 2);
 const bool multiMode = isMultisamplerTabActive();
 const bool grainMode = (uiMode == 3 || uiMode == 4);   // full-area panel tabs: no LCD row
 sliceLcd.setVisible (! grainMode && ! sf2Mode && ! benchInspector && ! benchTrim && ! benchNoLcd);
 sliceWaveformLcd.setVisible (! grainMode && ! sf2Mode && ! multiMode && ! benchInspector && ! benchTrim && ! benchNoLcd);
 sf2Lcd.setVisible (sf2Mode && ! benchNoLcd);
 multisamplerWaveformLcd.setVisible (multiMode);

 // Keep both LCDs' and the SCB summary's MULTISAMPLER read-only view in
 // sync with the tab's active state and current selection/hover every
 // layout pass — cheap, and this runs on every resized() so it
 // self-corrects regardless of what triggered the layout pass.
 syncMultisamplerDisplay();

 sliceLcd.setBounds (topRow.removeFromLeft (sideW));
 sf2Lcd.setBounds (sliceLcd.getBounds());
 topRow.removeFromLeft (si (kMargin));

 auto centreCol = topRow.removeFromLeft (centreW);
 auto logoRow = centreCol.removeFromTop (si (kLogoH));
 // logoBar placed after cfY is known — centred vertically between plugin top and CF top
 {
 const int btnBarY = centreCol.getBottom() - si (kBtnBarH) - si (4);
 // Transport (STOP/PLAY/REC/LOOP) takes the old UNDO/REDO/PANIC slot beneath the frame.
 transportBar.setBounds (centreCol.getX(), btnBarY, centreCol.getWidth(), si (kBtnBarH));
 if (auto* cf = headerBar.getControlFrame())
 {
 const int cfY = centreCol.getY() + (btnBarY - centreCol.getY() - ctrlFrmH) / 2;
 cf->setBounds (centreCol.getX(), cfY, centreCol.getWidth(), ctrlFrmH);
 // UNDO/REDO/PANIC/cog sit in the strip at the bottom of the control frame,
 // just under the GLOBAL PITCH / EQ / VOL knobs.
 headerBar.setBounds (cf->getX(), cf->getBottom() - si (kBtnBarH) - si (2), cf->getWidth(), si (kBtnBarH));
 // Centre logo: equal margin above and below between plugin top (y=0) and CF top
 const int logoY = (cfY - si (kLogoH)) / 2;
 logoBar.setBounds (logoRow.getX(), logoY, logoRow.getWidth(), si (kLogoH));
 }
 else
 {
 headerBar.setBounds (centreCol.getX(), btnBarY, centreCol.getWidth(), si (kBtnBarH));
 logoBar.setBounds (logoRow); // fallback: top-aligned
 }
 }

 topRow.removeFromLeft (si (kMargin));
 sliceWaveformLcd.setBounds (topRow);
 multisamplerWaveformLcd.setBounds (topRow);
 sliceHeader.setTrimMode (benchTrim);
 if (benchInspector || benchTrim) { sliceLcd.setBounds ({}); sliceWaveformLcd.setBounds ({}); sliceHeader.setBounds (topRowFull); sliceHeader.setVisible (true); }
 else { sliceHeader.setVisible (false); sliceHeader.setBounds ({}); }
 if (benchNoLcd) { sliceLcd.setBounds ({}); sliceWaveformLcd.setBounds ({}); }

 // ── Bench top bar: place the existing transport / undo-redo row into its slots ──
 if (bench)
 {
     const float barSf = (float) topBarBounds.getHeight() / (float) TopBar::kDesignHeight;
     topBar.setVisible (true);
     topBar.setBounds (topBarBounds);
     topBar.setModeTitle (uiMode == 1 ? "Multisampler" : (uiMode == 2 ? "SF2 player" : (uiMode == 3 ? "Granular player" : (uiMode == 4 ? "Players" : "Slicer"))));
     const auto slots = TopBar::computeSlots (topBarBounds, barSf);
     transportBar.setBounds (slots.transport);
     headerBar.setBounds (slots.buttons);
     logoBar.setVisible (false);
     if (auto* cf = headerBar.getControlFrame()) cf->setVisible (false);
 }
 else
 {
     topBar.setVisible (false);
     topBar.setBounds ({});
     logoBar.setVisible (true);
     if (auto* cf = headerBar.getControlFrame()) cf->setVisible (true);
 }

 auto actionArea = area.removeFromTop (si (kActionH));
 {
     const bool showLoad = bench && uiMode == 0 && trimDialog == nullptr && ! benchInspector
                           && ! initBrowserOpen && activeSlot == SlotContent::None;
     slicerLoadButton.setVisible (showLoad);
     slicerRecButton.setVisible (showLoad && ! recordPanelOpen);
     if (showLoad)
     {
         auto row = actionArea.withTrimmedLeft (si (kMargin));
         slicerLoadButton.setBounds (row.removeFromLeft (si (120)));
         row.removeFromLeft (si (8));
         slicerRecButton.setBounds (row.removeFromLeft (si (100)));
     }
     else
     {
         slicerLoadButton.setBounds ({});
         slicerRecButton.setBounds ({});
     }
 }

 // ── Bench slicer inspector ────────────────────────────────────────────────
 // In the Bench layout the slice control bar becomes a tall panel on the right
 // of the slicer view instead of a strip under the waveform. Same conditions as
 // the strip (Slicer tab, a real sample loaded, no trim bar, nothing covering).
 const int inspW   = benchInspector ? si (280) : 0;
 const int inspGap = benchInspector ? si (kMargin) : 0;
 const int kFX = area.getX() + si (kMargin);
 const int kFW = area.getWidth() - si (kMargin) * 2 - inspW - inspGap;

 // multisamplerEditor's own header row centres its zoneTagLabel beneath
 // this DualLcdControlFrame (centreCol, still in scope from above) — it's
 // a sibling panel with no way to see centreCol itself, so hand it the
 // x-centre already converted into multisamplerEditor's own coordinate
 // space (kFX is multisamplerEditor's left edge — see its setBounds()
 // call below). Runs every layout pass like syncMultisamplerDisplay()
 // above, so it self-corrects on any resize regardless of what triggered it.
 multisamplerEditor.setControlFrameCentreX (centreCol.getX() + centreCol.getWidth() / 2 - kFX);

 area.removeFromBottom (si (kMargin));

 // Panel slot: open for mixer, or for the normal (non-init) browser.
 // initBrowserOpen uses the waveform frame area instead — no slot needed.
 // At scale > 1.0 (host inflates bounds) we clamp to avoid overlap: the
 // scaled slot must never exceed what the remaining height can accommodate.
 #if XIVA_STANDALONE
 const bool hasActiveSlot = (activeSlot == SlotContent::Browser && ! initBrowserOpen);
#else
 const bool hasActiveSlot = (activeSlot != SlotContent::None && ! initBrowserOpen);
#endif
 const int wantedSlotH = hasActiveSlot ? si (kPanelSlotH) : 0;
 const int slotH = juce::jmin (wantedSlotH, juce::jmax (0, area.getHeight() - si (80)));
 auto slot = area.removeFromBottom (slotH);
 if (hasActiveSlot) area.removeFromBottom (si (kMargin));

 if (activeSlot == SlotContent::Mixer) {
#if ! XIVA_STANDALONE
 // Expand mixer to fill ALL available area (waveformView space + slot).
 const int mixTop = actionArea.getY();
 const int mixBot = slot.getBottom();
 mixerPanel.setBounds (kFX, mixTop, kFW, mixBot - mixTop);
 mixerPanel.setVisible (true);
 browserPanel.setBounds ({});
 eqPanel.setBounds ({});
#if XIVA_STANDALONE
 arrangeView.setBounds ({});
#endif
#endif
 }
 else if (activeSlot == SlotContent::Browser && ! initBrowserOpen) {
 // Expand browser to fill ALL available area (waveformView space + slot)
 const int browserTop = actionArea.getY();
 const int browserBot = slot.getBottom();
 browserPanel.setBounds (kFX, browserTop, kFW, browserBot - browserTop);
 mixerPanel.setBounds ({});
 eqPanel.setBounds ({});
#if XIVA_STANDALONE
 arrangeView.setBounds ({});
#endif
 }
 else if (activeSlot == SlotContent::Eq) {
#if ! XIVA_STANDALONE
     const int eqTop = actionArea.getY();
     const int eqBot = slot.getBottom();
     eqPanel.setBounds (kFX, eqTop, kFW, eqBot - eqTop);
     mixerPanel.setBounds ({});
     browserPanel.setBounds ({});
#if XIVA_STANDALONE
     arrangeView.setBounds ({});
#endif
#endif
 }
 else if (activeSlot == SlotContent::Seq) {
#if ! XIVA_STANDALONE
     const int seqTop = actionArea.getY();
     const int seqBot = slot.getBottom();
     const int seqH   = seqBot - seqTop;

#if XIVA_STANDALONE
     arrangeView.setBounds (kFX, seqTop, kFW, seqH);
#endif

     // PianoRollPanel floats as overlay on top of ArrangeView when visible
#if XIVA_STANDALONE
     if (pianoRollPanel.isVisible())
     {
         const int overlayH = juce::jmax (250, seqH * 3 / 4);
         pianoRollPanel.setBounds (kFX, seqTop, kFW, juce::jmin (seqH, overlayH));
         pianoRollPanel.toFront (false);
     }
     else
     {
     }
#endif

     mixerPanel.setBounds ({});
     browserPanel.setBounds ({});
     eqPanel.setBounds ({});
#endif
 } else {
#if ! XIVA_STANDALONE
 mixerPanel.setBounds ({});
 eqPanel.setBounds ({});
#if XIVA_STANDALONE
 arrangeView.setBounds ({});
#endif
#endif
 if (! initBrowserOpen)
 browserPanel.setBounds ({});
 // initBrowserOpen browser is sized below, in the waveform frame area
 }

 const int kFrameInset = si (4);
 const int kOverviewH = si (28);
 const int kInterGap = si (kMargin) + kFrameInset;
 const int kOverviewRowH = kInterGap + kOverviewH + si (kMargin);

 int overviewTopGuard = area.getBottom();

 // SCB and zoom bar (overview) are only shown when a real user sample is loaded —
 // the default Empty.wav placeholder does not count. Slicer-only now (see
 // the SCB-strip block below) — MULTISAMPLER's own toolbar carries its
 // SAVE button directly (MultisamplerEditor.h's saveButton), so nothing in
 // this tab needs hasRealSample any more, but hasSampleLoaded still isn't
 // meaningful outside the Slicer tab either way, so this stays as-is.
 auto sampleSnap = processor.sampleData.getSnapshot();
 const bool hasRealSample = (hasSampleLoaded
       && sampleSnap != nullptr
       && ! sampleSnap->filePath.containsIgnoreCase ("XIVA_default.wav"));

 const bool normalBrowserOpen = (activeSlot == SlotContent::Browser && ! initBrowserOpen);
#if XIVA_STANDALONE
 const bool inlineMixerOpen = false;
#else
 const bool inlineMixerOpen = (activeSlot == SlotContent::Mixer);
#endif

 if (trimDialog != nullptr) {
 trimCardRect = area.removeFromBottom (si (kTrimBarH)).withX (kFX).withWidth (kFW);
 area.removeFromBottom (si (kMargin));
 sliceControlBar.setBounds ({});
 waveformOverview.setVisible (false);
 waveformOverview.setBounds ({});
 } else {
 // SCB first (bottommost), then overview row sits immediately above it.
 //
 // Slicer-only now: MULTISAMPLER used to borrow this strip for a single
 // SAVE button (no per-slice param cells applied there — see
 // SliceControlBar::drawViewToggleButtons' now-removed sfzMode SAVE
 // branch), but that button now lives directly on multisamplerEditor's
 // own toolbar (see MultisamplerEditor.h's saveButton doc comment), so
 // the SCB has no MULTISAMPLER-facing role left at all and is never
 // reserved/shown while uiMode == 1 — that height folds back into
 // zoneMapView/the keyboard below instead of sitting empty above it.
 sliceControlBar.setInspectorMode (benchInspector);
 if (benchInspector)
 {
     const int inspTop = actionArea.getY();
     sliceControlBar.setBounds (kFX + kFW + inspGap, inspTop, inspW, juce::jmax (0, area.getBottom() - inspTop));

     // Slice list dock under the waveform (the inspector keeps the full height).
     const int dockH = si (SliceTable::kDesignHeight);
     auto dock = area.removeFromBottom (dockH);
     sliceTable.setBounds (kFX, dock.getY(), kFW, dockH);
     sliceTable.setVisible (true);
     area.removeFromBottom (si (kMargin));
 }
 else if (hasRealSample && uiMode == 0 && ! inlineMixerOpen && !normalBrowserOpen)
 {
     const int scbH = si (kSliceCtrlH);
     auto scbStrip = area.removeFromBottom (scbH);
     sliceControlBar.setBounds (kFX, scbStrip.getY(), kFW, scbH);
 }
 else
 {
     sliceControlBar.setBounds ({});
 }

 // Overview row: allocate space and show only when the Slicer's waveform
 // view is active. This bar zooms/scrolls sliceManager2's waveform, which
 // is never the content on screen in the MULTISAMPLER tab any more (that
 // tab's permanent content is zoneMapView, a 2D key/velocity grid with no
 // zoom concept of its own yet) — so it's Slicer-only now.
 if (uiMode == 0 && ! inlineMixerOpen && !normalBrowserOpen && hasRealSample)
 {
     auto overviewRow = area.removeFromBottom (kOverviewRowH);
     const int overviewY = overviewRow.getY() + kInterGap;
     waveformOverview.setVisible (true);
     waveformOverview.setBounds (kFX, overviewY, kFW, kOverviewH);
     overviewTopGuard = overviewRow.getY();
     if (benchInspector)
     {
         const int stripH = si (28);
         auto stripRow = area.removeFromBottom (stripH + si (4));
         sliceStrip.setBounds (kFX, stripRow.getY() + si (2), kFW, stripH);
         sliceStrip.setVisible (true);
         overviewTopGuard = stripRow.getY();
     }
 }
 else
 {
     waveformOverview.setVisible (false);
     waveformOverview.setBounds ({});
 }
 }

 if (! benchInspector) { sliceTable.setVisible (false); sliceTable.setBounds ({}); sliceStrip.setVisible (false); sliceStrip.setBounds ({}); }

 const int kFrameX = kFX;
 const int kFrameW = kFW;
 const int frameTop = actionArea.getY();
 const int frameBot = juce::jmin (area.getBottom(), overviewTopGuard);
 const int screenX = kFrameX + kFrameInset;
 const int screenW = kFrameW - kFrameInset * 2;
 const int screenTop = frameTop + kFrameInset;
 const int screenBot = frameBot - kFrameInset;

  int y = screenTop;
 sliceLane.setBounds ({});

 int trimH = 0;   // the trim card was reserved from `area` above
 int h = juce::jmax (si (80), screenBot - trimH - y);

 #if XIVA_STANDALONE
 const bool slotCoveringFrame = normalBrowserOpen;
#else
 const bool slotCoveringFrame = (activeSlot != SlotContent::None && ! initBrowserOpen);
#endif
 const int  waveH      = juce::jmax (si (80), h);

 // ── Route the main content area to the active view ────────────────────────
 // Trim mode always requires the waveform view, regardless of uiMode.
 const bool trimActive = (trimDialog != nullptr || (trimSession != nullptr && trimSession->active));

 recordPanel.setVisible (false);   // shown again by the Slicer branch while it is open

 if (slotCoveringFrame)
 {
     // Mixer or normal browser is open — hide all main views
     waveformView.setVisible (false);       waveformView.setBounds ({});
     sfzDropdown.setVisible  (false);       sfzDropdown.setBounds  ({});
     sfzPlayerDropdown.setVisible (false);  sfzPlayerDropdown.setBounds ({});
     multisamplerEditor.setVisible (false);  multisamplerEditor.setBounds ({});
 }
 else if (initBrowserOpen)
 {
     // No real sample yet — browser occupies the full waveform frame area
     browserPanel.setBounds (screenX, y, screenW, h);
     waveformView.setVisible (false);       waveformView.setBounds ({});
     sfzDropdown.setVisible  (false);       sfzDropdown.setBounds  ({});
     sfzPlayerDropdown.setVisible (false);  sfzPlayerDropdown.setBounds ({});
     multisamplerEditor.setVisible (false);  multisamplerEditor.setBounds ({});
 }
 else if (uiMode == 0 || trimActive)
 {
     // Slicer mode — WaveformView
     waveformView.setVisible (true);
     waveformView.setBounds (juce::Rectangle<int> (screenX, y, screenW, waveH));
     if (recordPanelOpen && trimDialog == nullptr)
     {
         recordPanel.setBounds (waveformView.getBounds());
         recordPanel.setVisible (true);
         recordPanel.toFront (false);
     }

     sfzDropdown.setVisible (false);
     sfzDropdown.setBounds ({});
     sfzPlayerDropdown.setVisible (false);
     sfzPlayerDropdown.setBounds ({});
     multisamplerEditor.setVisible (false);
     multisamplerEditor.setBounds ({});
 }
 else if (uiMode == 1)
 {
    // MULTISAMPLER: MultisamplerEditor is the tab's permanent content —
    // there is no more WaveformView/PadGridView alternation within this
    // tab (removed per METRO-UI Multisampler Implementation Plan §5.2).
    // trimActive is still honoured defensively even though trim is a
    // Slicer-only flow (see setUiMode()'s trimSession reset when leaving
    // uiMode 0) — it should never actually be true here.
    const bool showMulti1 = ! trimActive;

    waveformView.setVisible (false);
    waveformView.setBounds ({});

    // multisamplerEditor draws its own complete LCD-style frame internally,
    // unlike waveformView/padGridView which rely on PluginEditor's
    // paintOverChildren() to draw an external bezel that expands their
    // inset content bounds back out to the full kFrameX/kFrameW width.
    // Since nothing does that expansion here, it gets the full, un-inset
    // frame bounds directly instead.
    const int zbTop    = frameTop;
    const int zbHeight = juce::jmax (si (80), (frameBot - trimH) - frameTop);
    // Bench: the zone waveform readout (formerly the top-right LCD) becomes a card along the bottom.
    const int benchWaveH   = (benchMulti && showMulti1) ? juce::jmin (si (200), zbHeight / 3) : 0;
    const int benchWaveGap = benchWaveH > 0 ? si (kMargin) : 0;
    multisamplerEditor.setVisible (showMulti1);
    multisamplerEditor.setBounds (showMulti1 ? juce::Rectangle<int> (kFrameX, zbTop, kFrameW, zbHeight - benchWaveH - benchWaveGap)
                                              : juce::Rectangle<int>());
    if (benchWaveH > 0)
        multisamplerWaveformLcd.setBounds (kFrameX, zbTop + zbHeight - benchWaveH, kFrameW, benchWaveH);
    // Keep ZoneMapView/MultisamplerZoneLcd's text sized in step with the
    // rest of the app's host-window scaling — see MultisamplerEditor::
    // setUiScale()'s doc comment.
    multisamplerEditor.setUiScale (sf);

    sfzDropdown.setVisible (false);
    sfzDropdown.setBounds ({});
    sfzPlayerDropdown.setVisible (false);
    sfzPlayerDropdown.setBounds ({});
}
 else if (uiMode == 3)
 {
     // GRAIN player layout: the granular panel is this tab's permanent content
     if (grainPanel == nullptr)
     {
         grainPanel = std::make_unique<GranularPanel> (processor);
         grainPanel->onBrowse = [this] { openBrowserForPlayer (3); };
         addChildComponent (*grainPanel);
     }
     const int gTop = frameTop;
     const int gH   = juce::jmax (si (80), (frameBot - trimH) - frameTop);
     grainPanel->setBounds (kFrameX, gTop, kFrameW, gH);
     grainPanel->setVisible (true);
     sfzDropdown.setVisible (false);  sfzDropdown.setBounds ({});
     sfzPlayerDropdown.setVisible (false);  sfzPlayerDropdown.setBounds ({});
     waveformView.setVisible (false);  waveformView.setBounds ({});
     multisamplerEditor.setVisible (false);  multisamplerEditor.setBounds ({});
 }
 else if (uiMode == 4)
 {
     // PLAYERS overview: all four players on one screen
     if (overviewPanel == nullptr)
     {
         overviewPanel = std::make_unique<PlayersOverviewPanel> (processor, multisamplerEditor, sfzDropdown);
         overviewPanel->onOpenTab = [this] (int tab) { setUiMode (tab); resized(); repaint(); };
         overviewPanel->onBrowseRequest = [this] (int player) { openBrowserForPlayer (player); };
         overviewPanel->onLoadFile = [this] (int player, const juce::File& f) { loadFromOverview (player, f); };
         overviewPanel->onLockChanged = [this] (bool on) { overviewLocked = on; };
         overviewPanel->setLocked (overviewLocked);
         overviewPanel->setHighlightedPlayer (arrangerPlayer);
         addChildComponent (*overviewPanel);
     }
     overviewPanel->setBounds (kFrameX, frameTop, kFrameW, juce::jmax (si (80), (frameBot - trimH) - frameTop));
     overviewPanel->setVisible (true);
     sfzDropdown.setVisible (false);  sfzDropdown.setBounds ({});
     sfzPlayerDropdown.setVisible (false);  sfzPlayerDropdown.setBounds ({});
     waveformView.setVisible (false);  waveformView.setBounds ({});
     multisamplerEditor.setVisible (false);  multisamplerEditor.setBounds ({});
 }
 else
 {
     // SF2-PLAYER layout (uiMode == 2)
     sfzDropdown.setVisible (true);
     sfzDropdown.setBounds (juce::Rectangle<int> (screenX, y, screenW, waveH));
     sfzPlayerDropdown.setVisible (false);
     sfzPlayerDropdown.setBounds ({});
     waveformView.setVisible (false);
     waveformView.setBounds ({});
     multisamplerEditor.setVisible (false);
     multisamplerEditor.setBounds ({});
 }

  // ── Trim bar: hide behind browser or mixer, restore when they close ───────
 if (trimDialog != nullptr)
 {
 if (normalBrowserOpen || inlineMixerOpen)
 trimDialog->setBounds ({}); // hide trim bar — browser/mixer is covering the workspace
 else
 trimDialog->setBounds (trimCardRect);
 }

 if (shortcutsPanel.isVisible())
 shortcutsPanel.setBounds (getLocalBounds());

 if (midiLearnBackdrop != nullptr)
 midiLearnBackdrop->setBounds (getLocalBounds());
 if (midiLearnDialog != nullptr)
 midiLearnDialog->setBounds (getLocalBounds().reduced (40));
 if (confirmOverlay != nullptr)
 confirmOverlay->setBounds (getLocalBounds());
 if (renameOverlay != nullptr)
 renameOverlay->setBounds (getLocalBounds());
 if (messageOverlay != nullptr)
 messageOverlay->setBounds (getLocalBounds());
 // ThemeEditorPanel is always a floating, independently-positioned and
 // resizable desktop window (see ThemeEditorPanel::show()) — it manages
 // its own bounds via restorePosition()/savePosition() and must not be
 // resized/repositioned here using the editor's local coordinate space.
 if (pickOverlay != nullptr)
 pickOverlay->setBounds (getLocalBounds());
}

void XivaEditor::showGrainTab()
{
    if (initBrowserOpen || activeSlot == SlotContent::Browser) toggleBrowserPanel();
    else if (activeSlot == SlotContent::Mixer)                 toggleMixerPanel();
    else if (activeSlot == SlotContent::Eq)                    toggleEqPanel();
#if XIVA_STANDALONE
    else if (activeSlot == SlotContent::Seq)                   toggleSeqPanel();
#endif
    setUiMode (3);
    resized();
    repaint();
}

void XivaEditor::syncNavRail()
{
    // While the file browser covers the workspace no player tab is showing, so none is lit.
    navRail.setTab ((initBrowserOpen || activeSlot == SlotContent::Browser) ? -1 : uiMode);
    navRail.setPanelActive (NavRail::Browser, activeSlot == SlotContent::Browser);
    navRail.setPanelActive (NavRail::Mixer,   activeSlot == SlotContent::Mixer);
    navRail.setPanelActive (NavRail::Eq,      activeSlot == SlotContent::Eq);
    navRail.setPanelActive (NavRail::Seq,     activeSlot == SlotContent::Seq);
        navRail.setPanelActive (NavRail::Settings, shortcutsPanel.isVisible());
}

void XivaEditor::toggleMixerPanel()
{
    if (activeSlot == SlotContent::Mixer)
    {
        activeSlot = SlotContent::None;
#if XIVA_STANDALONE
        slotWindow.closeWindow();
#else
        mixerPanel.setVisible (false);
#endif
        headerBar.setBodeActive (false);
    }
    else
    {
        if (activeSlot == SlotContent::Browser)
        {
            browserPanel.setVisible (false);
            headerBar.setBrowserActive (false);
        }
#if XIVA_STANDALONE
        else if (activeSlot == SlotContent::Seq)
        {
            slotWindow.closeWindow();
            headerBar.setSeqActive (false);
        }
        else if (activeSlot == SlotContent::Eq)
        {
            slotWindow.closeWindow();
            headerBar.setEqActive (false);
        }
#else
        else if (activeSlot == SlotContent::Eq)
        {
            eqPanel.setVisible (false);
            headerBar.setEqActive (false);
        }
        else if (activeSlot == SlotContent::Seq)
        {
            headerBar.setSeqActive (false);
        }
#endif
        activeSlot = SlotContent::Mixer;
#if XIVA_STANDALONE
        slotWindow.showMixer();
#else
        mixerPanel.setVisible (true);
#endif
        headerBar.setBodeActive (true);
    }
    syncMidiRouteMode();
    resized();
    repaint();
}

void XivaEditor::toggleEqPanel()
{
    if (activeSlot == SlotContent::Eq)
    {
        activeSlot = SlotContent::None;
#if XIVA_STANDALONE
        slotWindow.closeWindow();
#else
        eqPanel.setVisible (false);
#endif
        headerBar.setEqActive (false);
    }
    else
    {
        if (activeSlot == SlotContent::Browser)
        {
            browserPanel.setVisible (false);
            headerBar.setBrowserActive (false);
        }
#if XIVA_STANDALONE
        else if (activeSlot == SlotContent::Seq)
        {
            slotWindow.closeWindow();
            headerBar.setSeqActive (false);
        }
        else if (activeSlot == SlotContent::Mixer)
        {
            slotWindow.closeWindow();
            headerBar.setBodeActive (false);
        }
#else
        else if (activeSlot == SlotContent::Mixer)
        {
            mixerPanel.setVisible (false);
            headerBar.setBodeActive (false);
        }
        else if (activeSlot == SlotContent::Seq)
        {
            headerBar.setSeqActive (false);
        }
#endif
        activeSlot = SlotContent::Eq;
#if XIVA_STANDALONE
        slotWindow.showEq();
#else
        eqPanel.setVisible (true);
#endif
        headerBar.setEqActive (true);
    }
    syncMidiRouteMode();
    resized();
    repaint();
}

// ── Keyboard shortcuts ────────────────────────────────────────────────────────
bool XivaEditor::keyPressed (const juce::KeyPress& key)
{
 auto mods = key.getModifiers();
 int code = key.getKeyCode();

 if (code == 'Z' && mods.isCommandDown() && mods.isShiftDown())
 { XivaProcessor::Command c; c.type = XivaProcessor::CmdRedo; processor.pushCommand (c); return true; }
 if (code == 'Z' && mods.isCommandDown())
 { XivaProcessor::Command c; c.type = XivaProcessor::CmdUndo; processor.pushCommand (c); return true; }

 if (mods.isCommandDown()) return false;

 // Esc cancels an in-progress MIDI Learn (armed, waiting for a CC) before
 // any other Esc behaviour below — takes priority since it's a modal-ish
 // "waiting for input" state. Covers both the Slicer/SF2-Player field
 // learn (SliceControlBar) and the Multisampler zone field learn
 // (MultisamplerEditor) since both arm/disarm the same shared
 // processor.midiLearn.armedSlot.
 if (code == juce::KeyPress::escapeKey && processor.midiLearn.isArmed())
 { processor.midiLearn.cancelLearn(); repaint(); return true; }

 if (code == juce::KeyPress::escapeKey && shortcutsPanel.isVisible())
 { toggleShortcutsPanel(); return true; }

 // Esc dismisses the PianoRoll overlay, returning to ArrangeView-only
#if XIVA_STANDALONE
 if (code == juce::KeyPress::escapeKey &&
     activeSlot == SlotContent::Seq &&
     pianoRollPanel.isVisible())
 {
     pianoRollPanel.closeWindow();
     repaint();
     return true;
 }
#endif

 if (code == '?') { toggleShortcutsPanel(); return true; }

 // MULTISAMPLER tab shortcut — jumps straight to the MULTISAMPLER tab from
 // anywhere (SLICER/SF2-PLAYER included), same as clicking the tab itself.
 // Previously this toggled a temporary overlay open/closed within the tab;
 // now that MultisamplerEditor is that tab's permanent content, there's
 // nothing left to toggle — see METRO-UI Multisampler Implementation Plan §5.3.
 if (code == 'K') { setUiMode (1); return true; }

 if (code == 'M')
 {
 if (midiLearnDialog != nullptr)
 {
 midiLearnDialog.reset();
 midiLearnBackdrop.reset();
 resized();
 }
 else
 {
 struct Backdrop : public juce::Component {
 void paint (juce::Graphics& g) override {
 g.fillAll (juce::Colours::black.withAlpha (0.55f));
 }
 };
 midiLearnBackdrop = std::make_unique<Backdrop>();
 addAndMakeVisible (*midiLearnBackdrop);
 midiLearnBackdrop->toFront (false);

 midiLearnDialog = std::make_unique<MidiLearnDialog> (
 processor.midiLearn,
 processor,
 [this] { midiLearnDialog.reset(); midiLearnBackdrop.reset(); resized(); }
 );
 addAndMakeVisible (*midiLearnDialog);
 midiLearnDialog->toFront (true);
 resized();
 }
 return true;
 }

 if (code == 'L' && uiMode == 0)
 {
 XivaProcessor::Command c;
 c.type = processor.lazyChop.isActive() ? XivaProcessor::CmdLazyChopStop
 : XivaProcessor::CmdLazyChopStart;
 processor.pushCommand (c); repaint(); return true;
 }
 if (code == juce::KeyPress::deleteKey)
 {
 const auto& ui = processor.getUiSliceSnapshot();
 if (ui.selectedSlice >= 0)
 { XivaProcessor::Command c; c.type = XivaProcessor::CmdDeleteSlice; c.intParam1 = ui.selectedSlice; processor.pushCommand (c); }
 return true;
 }
 if (code == 'F') { toggleMidiFollow(); return true; }

 if (code == juce::KeyPress::rightKey)
 {
 const auto& ui = processor.getUiSliceSnapshot();
 if (ui.numSlices > 0)
 { XivaProcessor::Command c; c.type = XivaProcessor::CmdSelectSlice; c.intParam1 = juce::jlimit (0, ui.numSlices-1, ui.selectedSlice+1); processor.pushCommand (c); repaint(); }
 return true;
 }
 if (code == juce::KeyPress::leftKey)
 {
 const auto& ui = processor.getUiSliceSnapshot();
 if (ui.numSlices > 0)
 { XivaProcessor::Command c; c.type = XivaProcessor::CmdSelectSlice; c.intParam1 = juce::jlimit (0, ui.numSlices-1, ui.selectedSlice-1); processor.pushCommand (c); repaint(); }
 return true;
 }

 return false;
}

void XivaEditor::timerCallback()
{
 processor.refreshGranularSource();   // keeps the GRAIN arranger track in step with the granular sample
 if (navRail.isVisible()) syncNavRail();
 bool uiChanged = false, viewportChanged = false;
 const bool previewActive = waveformView.hasActiveSlicePreview();
 const bool waveformInteracting = waveformView.isInteracting();

 const auto snapshotVersion = (uint32_t) processor.getUiSliceSnapshotVersion();
 if (snapshotVersion != lastUiSnapshotVersion) { lastUiSnapshotVersion = snapshotVersion; uiChanged = true; }

 {
 const bool procState = processor.midiSelectsSlice.load (std::memory_order_relaxed);
 headerBar.setMidiFollowActive (procState);
 }

 {
 const int curSlices = processor.sliceManager.getNumSlices();
 if (lastNumSlices == 0 && curSlices > 0)
 {
 processor.midiSelectsSlice.store (true, std::memory_order_relaxed);
 headerBar.setMidiFollowActive (true);
 }
 lastNumSlices = curSlices;
 }

 const float zoom = processor.zoom.load(), scroll = processor.scroll.load();
 if (zoom != lastZoom || scroll != lastScroll) { lastZoom = zoom; lastScroll = scroll; viewportChanged = true; }

 // MIDI follow: scroll waveform viewport
 if (processor.midiSelectsSlice.load (std::memory_order_relaxed))
 {
 const int followSlice = processor.midiFollowTriggeredSlice.load (std::memory_order_relaxed);
 if (followSlice >= 0 && followSlice != lastMidiFollowSlice)
 {
 lastMidiFollowSlice = followSlice;
 const float z = processor.zoom.load();
 if (z > 1.0f)
 {
 auto snap = processor.sampleData.getSnapshot();
 if (snap != nullptr && snap->buffer.getNumSamples() > 0)
 {
 const int numFrames = snap->buffer.getNumSamples();
 const int visibleLen = (int) ((float) numFrames / z);
 const int maxStart = numFrames - visibleLen;
 const auto& uiSnap = processor.getUiSliceSnapshot();
 if (maxStart > 0 && followSlice < uiSnap.numSlices)
 {
 const int sliceStart = uiSnap.slices[(size_t) followSlice].startSample;
 const int sliceEnd = (followSlice + 1 < uiSnap.numSlices)
 ? uiSnap.slices[(size_t)(followSlice + 1)].startSample
 : numFrames;
 const int sliceCenter = (sliceStart + sliceEnd) / 2;
 const int newStart = juce::jlimit (0, maxStart, sliceCenter - visibleLen / 2);
 processor.scroll.store ((float) newStart / (float) maxStart,
 std::memory_order_relaxed);
 viewportChanged = true;
 }
 }
 }
 }
 }

 {
 const bool trimNow = processor.trimModeActive.load (std::memory_order_relaxed);
 if (trimNow != lastTrimActive)
 {
 lastTrimActive = trimNow;
 }
 }

 const bool playbackActive = std::any_of (processor.voicePool.voicePositions.begin(),
 processor.voicePool.voicePositions.end(),
 [] (const std::atomic<float>& pos) { return pos.load (std::memory_order_relaxed) > 0.0f; })
 || std::any_of (processor.voicePool2.voicePositions.begin(),
 processor.voicePool2.voicePositions.end(),
 [] (const std::atomic<float>& pos) { return pos.load (std::memory_order_relaxed) > 0.0f; });

 const bool slicingActive    = (uiMode == 0);
 const bool waveformAnimating = waveformInteracting || previewActive
 || playbackActive || (slicingActive && processor.lazyChop.isActive())
 || (slicingActive && processor.liveDragSliceIdx.load (std::memory_order_relaxed) >= 0);
 const bool waveformShowing = (uiMode == 0 || uiMode == 1) || processor.trimModeActive.load (std::memory_order_relaxed);
 const bool waveformNeedsRepaint = waveformShowing && (uiChanged || viewportChanged || waveformAnimating || lastWaveformAnimating);
 const bool laneNeedsRepaint = slicingActive && waveformShowing && (uiChanged || viewportChanged || previewActive || lastPreviewActive);

 lastWaveformAnimating = waveformAnimating;
 lastPreviewActive = previewActive;

 if (trimSession != nullptr && ! trimSession->active)
 {
 auto snap = processor.sampleData.getSnapshot();
 if (snap != nullptr && snap->filePath == trimSession->file.getFullPathName())
 {
 // Trim mode requires the Slicer's waveform view specifically — uiMode 1 is
 // MULTISAMPLER now (zoneMapView, no waveform/trim of its own), not the old
 // second-Slicer SFZ-PLAYER instance this check used to also allow through.
 // Auto-switch away from *any* other tab, including Pad Grid, so the trim
 // bar can never surface over MULTISAMPLER (or SF2-PLAYER).
 if (uiMode != 0)
 setUiMode (0);

 trimSession->active = true;
 const int totalFrames = snap->buffer.getNumSamples();
 waveformView.enterTrimMode (0, totalFrames);

 processor.trimModeActive.store (true, std::memory_order_relaxed);
 processor.trimRegionStart.store (0, std::memory_order_relaxed);
 processor.trimRegionEnd .store (totalFrames, std::memory_order_relaxed);

 if (trimDialog == nullptr)
 {
 trimDialog = std::make_unique<TrimDialog> (processor, waveformView);
 addAndMakeVisible (*trimDialog);
 trimDialog->toFront (false);
 resized();
 }
 }
 }

 if (processor.trimModeActive.load (std::memory_order_relaxed)
 && ! waveformView.isTrimDragging())
 {
 const int procStart = processor.trimRegionStart.load (std::memory_order_relaxed);
 const int procEnd = processor.trimRegionEnd .load (std::memory_order_relaxed);
 if (procStart != waveformView.getTrimIn() || procEnd != waveformView.getTrimOut())
 waveformView.setTrimPoints (procStart, procEnd);
 }

 const int targetHz = waveformAnimating ? 60 : 30;
 if (targetHz != timerHz) { startTimerHz (targetHz); timerHz = targetHz; }

 if (waveformNeedsRepaint) waveformView.repaint();
 if (laneNeedsRepaint) sliceLane.repaint();

 // SFZ player refresh

 // uiMode==1 (SFZ-PLAYER) uses waveformView — repainted above with uiMode==0 path.
 // uiMode==2 (SF2-PLAYER): repaint sfzDropdown (SF2 program grid)
 if (uiMode == 2 && (uiChanged || playbackActive))
     sfzDropdown.repaint();

 sliceLcd.repaintLcd();
 sliceWaveformLcd.repaintLcd();
 sf2Lcd.repaintLcd();
 sf2WaveformLcd.repaintLcd();
 multisamplerWaveformLcd.repaintLcd();
 {
 auto timerSnap = processor.sampleData.getSnapshot();
 const bool hasSample = (timerSnap != nullptr
 && timerSnap->buffer.getNumSamples() > 0);
 if (hasSample != hasSampleLoaded)
 {
 hasSampleLoaded = hasSample;
 resized(); // expand/collapse SCB + zoom bar
 }

 // SFZ-PLAYER (sliceManager2/sampleData2): same expand/collapse-on-load
 // detection as above, reading sampleData2's own snapshot directly —
 // not the UI snapshot — for the same reason resized()'s hasRealSample
 // does: it's one hop closer to the actual load completion than waiting
 // on uiSnapshotDirty to be consumed inside processBlock().
 {
     auto timerSnap2 = processor.sampleData2.getSnapshot();
     const bool hasSample2 = (timerSnap2 != nullptr && timerSnap2->buffer.getNumSamples() > 0);
     if (hasSample2 != hasSampleLoaded2)
     {
         hasSampleLoaded2 = hasSample2;
         resized(); // expand/collapse SCB for the SFZ-PLAYER tab
     }
 }
 // Only show the overview / zoom bar for a real user sample, not the default placeholder.
 const bool hasRealSampleNow = hasSample && timerSnap != nullptr
 && ! timerSnap->filePath.containsIgnoreCase ("XIVA_default.wav");

 // Auto-close the init browser once the user has loaded a real sample.
 if (initBrowserOpen && hasRealSampleNow)
 {
 initBrowserOpen = false;
 browserPanel.setVisible (false);
 headerBar.setBrowserActive (false);
 resized(); repaint();
 }

 const bool overviewShouldShow = hasRealSampleNow && (uiMode == 0);
 if (overviewShouldShow != waveformOverview.isVisible())
 {
 waveformOverview.setVisible (overviewShouldShow);
 resized();
 }
 }
 if (waveformOverview.isVisible())
 waveformOverview.repaintOverview();
 if (activeSlot == SlotContent::Mixer) mixerPanel.repaint();
 if (activeSlot == SlotContent::Eq)    eqPanel.repaint();

 headerBar.repaint();
 if (uiMode == 0 || uiMode == 1) { sliceControlBar.updateMidiLearnPulse(); sliceControlBar.repaint(); }
if (activeSlot == SlotContent::Mixer)
{
    // Refresh strips in case a preset was just assigned or un-assigned.
    mixerPanel.setActiveChannels (sfzDropdown.getProgramGrid().getPresets(),
                                  sfzDropdown.getProgramGrid().getPresetChannels());
    mixerPanel.updateFromSnapshot();
}
#if XIVA_STANDALONE
if (activeSlot == SlotContent::Seq)   pianoRollPanel.syncSnap();
#endif

    // ── Chromatic track sync ────────────────────────────────────────────────
    // Whenever the UI snapshot changes, walk slices and keep the sequencer
    // engine's ChromaticSlice tracks in sync with chromaticChannel settings.
    // addChromaticTrack / removeChromaticTrack are both idempotent.
    if (uiChanged)
    {
        const auto& snap = processor.getUiSliceSnapshot();
        for (int i = 0; i < snap.numSlices; ++i)
        {
            const auto& sl = snap.slices[(size_t) i];
            if (sl.chromaticChannel > 0)
            {
                // Use the model's actual slice name so Mixer renames
                // flow through to an existing chromatic Arranger track.
                const juce::String sliceName = sl.name;
#if XIVA_STANDALONE
                pianoRollPanel.onSliceChromaticToggled (
                    i, true, sl.chromaticChannel, sliceName, sl.colour);
#endif
            }
            else
            {
#if XIVA_STANDALONE
                pianoRollPanel.onSliceChromaticToggled (
                    i, false, 0, {}, juce::Colours::transparentBlack);
#endif
            }
        }
    }

#if JUCE_WINDOWS && ! XIVA_STANDALONE
    // ── Host editor-window resize desync watchdog ───────────────────────────
    // Reproduces the bug where reopening the plugin (or restoring a session)
    // after the floating editor window was previously maximised/fullscreen
    // leaves our UI laid out at our own small requested size (90% of the
    // primary display, set in the constructor) while the HOST's outer
    // window is left at its remembered larger size — some VST3 hosts
    // restore the floating window's OS-level size without ever routing that
    // through IPlugView::onSize(), so our resized() never sees it and the
    // extra space around our UI is just blank host background.
    //
    // We have no way to intercept a resize the host never tells us about,
    // but we can detect it: our own native window's PARENT (the host's
    // outer view) reports its true client size independently of what JUCE
    // thinks our size is. Require the mismatch to persist for a couple of
    // ticks before acting, so a live corner-drag (which legitimately
    // changes size through the normal path tick-to-tick) is never fought.
    if (auto* hwnd = (HWND) getWindowHandle())
    {
        if (auto* parentHwnd = ::GetParent (hwnd))
        {
            RECT r;
            if (::GetClientRect (parentHwnd, &r))
            {
                const int parentW = (int) (r.right  - r.left);
                const int parentH = (int) (r.bottom - r.top);
                const bool mismatched = parentW > 0 && parentH > 0
                                      && (parentW != getWidth() || parentH != getHeight());

                if (mismatched && parentW == lastPeerMismatchW && parentH == lastPeerMismatchH)
                {
                    if (++peerMismatchTicks >= 2)
                    {
                        setSize (parentW, parentH);
                        peerMismatchTicks = 0;
                    }
                }
                else
                {
                    peerMismatchTicks = 0;
                    lastPeerMismatchW = parentW;
                    lastPeerMismatchH = parentH;
                }
            }
        }
    }
#endif
}

void XivaEditor::showSliceRenameOverlay (int sliceIdx, const juce::String& currentName,
                                           bool targetEngine2)
{
    if (sliceIdx < 0)
        return;

    renameOverlay = std::make_unique<RenameOverlay> (sliceIdx + 1, currentName);
    addAndMakeVisible (*renameOverlay);
    renameOverlay->setBounds (getLocalBounds());
    renameOverlay->toFront (true);
    renameOverlay->onResult = [this, sliceIdx, targetEngine2] (const juce::String& newName,
                                                               bool cancelled)
    {
        renameOverlay.reset();
        if (cancelled)
            return;

        XivaProcessor::Command cmd;
        cmd.type = XivaProcessor::CmdSetSliceName;
        cmd.intParam1 = sliceIdx;
        cmd.stringParam = newName;
        cmd.targetEngine2 = targetEngine2;
        processor.pushCommand (cmd);
    };
}

void XivaEditor::ensureDefaultThemes()
{
 auto dir = getThemesDir(); dir.createDirectory();
 auto write = [&] (const juce::String& name, const ThemeData& t)
 {
 auto f = dir.getChildFile (name + ".dsk");
 if (! f.existsAsFile()) f.replaceWithText (t.toThemeFile());
 };
 // The Bench themes are the only shipped/seeded themes — everything else is
 // user-created via the theme editor. Any of the old built-in preset
 // files left over from a previous version are removed below so they
 // don't linger in the picker after an update.
 write ("bench", ThemeData::benchTheme());
 write ("bench-light", ThemeData::benchLightTheme());
 write ("bench-black", ThemeData::benchBlackTheme());

 static const char* kRetiredBuiltIns[] = {
     "dark", "shell", "lazy", "snow", "ghost", "hack",
     "midnight", "pigments", "cr8", "xiva", "serum", "opendaw", "glass", "metro"
 };
 for (auto* name : kRetiredBuiltIns)
 {
     auto f = dir.getChildFile (juce::String (name) + ".dsk");
     if (f.existsAsFile()) f.deleteFile();
 }
}

juce::StringArray XivaEditor::getAvailableThemes()
{
 juce::StringArray names;
 for (auto& f : getThemesDir().findChildFiles (juce::File::findFiles, false, "*.dsk"))
 {
 auto t = ThemeData::fromThemeFile (f.loadFileAsString());
 if (t.name.isNotEmpty()) names.add (t.name);
 }
 if (names.isEmpty()) { names.add ("bench"); }
 return names;
}

void XivaEditor::applyTheme (const juce::String& themeName)
{
 for (auto& f : getThemesDir().findChildFiles (juce::File::findFiles, false, "*.dsk"))
 {
 auto t = ThemeData::fromThemeFile (f.loadFileAsString());
 if (t.name == themeName)
 {
 setTheme (t);
 setLookAndFeel (t.isFlat() ? (juce::LookAndFeel*) &benchLnf : (juce::LookAndFeel*) &lnf);
 processor.sliceManager.setSlicePalette (getTheme().slicePalette);
 saveUserSettings (themeName);
 applyWindowIcon (this);
 resized();   // Bench adds/removes the nav rail, so the layout must be redone
 refreshThemeNow();
 repaint(); return;
 }
 }
 // Any other name should already have matched a .dsk file above (a
 // user-created theme). If not found (including the retired "metro" and
 // "glass" themes), fall back to Bench.
 setTheme (ThemeData::benchTheme());
 setLookAndFeel ((juce::LookAndFeel*) &benchLnf);
 processor.sliceManager.setSlicePalette (getTheme().slicePalette);
 saveUserSettings ("bench");
 applyWindowIcon (this);
 resized();
 repaint();
}


void XivaEditor::saveUserSettings (const juce::String& themeName)
{
 auto file = getUserSettingsFile();
 file.getParentDirectory().createDirectory();

 file.replaceWithText ("theme: " + themeName
 + "\nwaveStyle: " + juce::String (waveformMode)
 + "\nuiMode: " + juce::String (uiMode) + "\n");
}

void XivaEditor::loadUserSettings()
{
 juce::String themeName = "bench";
 auto file = getUserSettingsFile();
 if (file.existsAsFile())
 {
 for (auto line : juce::StringArray::fromLines (file.loadFileAsString()))
 {
 line = line.trim();
 if (line.startsWith ("theme:"))
 {
 themeName = line.fromFirstOccurrenceOf (":", false, false).trim();
  if (themeName == "glass" || themeName == "metro" || themeName == "xiva") themeName = "bench"; // retired themes fall back to Bench
 }
 else if (line.startsWith ("waveStyle:"))
 {
 auto val = line.fromFirstOccurrenceOf (":", false, false).trim();
 if (val == "soft") waveformMode = 1;
 else if (val == "hard") waveformMode = 0;
 else waveformMode = juce::jlimit (0, 7, val.getIntValue());
 }
 else if (line.startsWith ("uiMode:"))
 {
 auto val = line.fromFirstOccurrenceOf (":", false, false).trim().getIntValue();
 uiMode = juce::jlimit (0, 4, val);
 }
 }
 }
 applyTheme (themeName);

 waveformView.setWaveformMode (waveformMode);
 waveformOverview.setWaveformMode (waveformMode);
 sf2WaveformLcd.setWaveformMode (waveformMode);
 sliceWaveformLcd.setWaveformMode (waveformMode);
 multisamplerWaveformLcd.setWaveformMode (waveformMode);
 headerBar.dualFrame().setPadGridActive (false);
 headerBar.setWaveMode (waveformMode);
 headerBar.setMidiFollowActive (processor.midiSelectsSlice.load());
}


bool XivaEditor::isInterestedInFileDrag (const juce::StringArray& files)
{
 for (auto& f : files)
 {
 auto ext = juce::File (f).getFileExtension().toLowerCase();
 if (ext == ".wav" || ext == ".aif" || ext == ".aiff" ||
 ext == ".ogg" || ext == ".flac" || ext == ".mp3" ||
 ext == ".sf2" || ext == ".sfz")
 return true;
 }
 return false;
}

void XivaEditor::filesDropped (const juce::StringArray& files, int, int)
{
 if (files.isEmpty()) return;
 juce::File f (files[0]);
 processor.zoom.store (1.0f);
 processor.scroll.store (0.0f);
 showTrimDialog (f);
}

// =============================================================================
// SFZ-PLAYER zone builder — Add Zone / Save SFZ
// =============================================================================
// Ported from SfzPlayerDropdownPanel's existing implementation (that panel is
// never shown live — see PluginEditor investigation history). Logic is
// unchanged: same processor.sfzPlayer2 calls, same <region> block written to
// disk, same overlay classes. Only the sample-picking step differs — the
// dropdown panel used its own private SfzFileBrowser instance; here we use a
// plain native juce::FileChooser instead, since the live browserPanel's
// kAddZone mode is wired specifically for the Slicer's showTrimDialog flow
// (see browserPanel.onLoadRequest, uiMode == 0 branch) and isn't a fit for
// writing SFZ <region> blocks.

// restorePreMultisamplerSfzState() and toggleMultisamplerEditor() have been
// removed. MultisamplerEditor is now the MULTISAMPLER tab's permanent
// content (uiMode == 1) rather than a temporary overlay opened over a
// separate SFZ-PLAYER waveform view, so there's no longer a "previous
// SFZ-PLAYER state" to snapshot and restore on close, and no open/close
// transition to guard with a dirty-instrument prompt — ordinary tab
// navigation must not prompt or discard edits (see setUiMode() and METRO-UI
// Multisampler Implementation Plan §5.4). Dirty-instrument protection lives
// instead at the points that actually replace the instrument — NEW/IMPORT
// SFZ (MultisamplerEditor::onConfirmDiscardIfDirty, plan §5.6–5.7) and
// browser/drop loads that swap the current one (loadSfzIntoMultisampler(),
// plan §5.8) — this tab-switch path never needs to do it.

// Drum-kit detection: offer to auto-assign each zone its own output bus
// (kick/snare/hats etc. to separate DAW channels) rather than leaving
// everything summed into Main, which is only ever correct for a
// single-instrument SFZ (piano, strings, layered patches). See
// SfzLayoutClassifier.h for the heuristic and its caveats -- this is a
// suggestion the user confirms, never a silent decision, since the
// heuristic isn't airtight either way. Called from every load path that
// can put a .sfz into sfzPlayer2: browserPanel.onLoadRequest (file
// browser) and waveformView.onSfzPlayerFileDropped (drag-and-drop onto
// the waveform view). Note: ui/SFZWaveformView.cpp has its own
// filesDropped() -> loadSoundFontAsync(SfzPlayer2) call, but that
// component isn't instantiated anywhere in the editor, so it's dead code
// and not a live drop path -- nothing to wire there.
void XivaEditor::offerDrumKitAutoRouting (const juce::File& sfzFile)
{
    const auto zones = SfzPlayerDropdownPanel::parseSfzZones (sfzFile);
    const auto classification = SfzLayoutClassifier::classify (zones);
    // Require a few zones before bothering the user -- a 2-zone "kit"
    // isn't worth a prompt even if the heuristic fires.
    if (! classification.isPercussive || classification.numZones < 3)
        return;   // not a kit: setInstrument() already opened the ZONES view (or the
                  // file's own xiva_drum_kit flag opened PADS)

    // A detected kit opens in the DRUM PADS view as part of the load -- before
    // the Assign/Skip prompt below, which then appears over the pads. Not
    // user-initiated, so the instrument is not marked dirty.
    multisamplerEditor.setKitMode (true);

    // The standalone app has no Aux 1-15 outputs to route to (the zone panel hides its OUT
    // cell for the same reason), so offering to assign them would only write dead settings.
    if (processor.wrapperType == juce::AudioProcessor::wrapperType_Standalone)
        return;

    confirmOverlay = std::make_unique<ConfirmOverlay> (
        "Drum Kit Detected",
        juce::String (classification.numZones) + " zones look like separate one-shot "
        "hits (kick/snare/hats-style). Auto-assign each to its own output bus?",
        "Assign",
        "Skip");
    addAndMakeVisible (*confirmOverlay);
    confirmOverlay->setBounds (getLocalBounds());
    confirmOverlay->toFront (true);
    const int numZones = classification.numZones;
    confirmOverlay->onResult = [this, numZones] (bool assign)
    {
        confirmOverlay.reset();
        // Writes straight into MultisamplerInstrument::zones[i].outputBus
        // (see MultisamplerEditor::autoAssignOutputBuses) rather than the
        // old SfzDrumKitBusApplier's async sliceManager2-only path — the
        // zones already exist synchronously by this point (importFromFile()
        // already ran, above), so there's nothing left to poll for.
        if (assign)
            multisamplerEditor.autoAssignOutputBuses (numZones);
    };
}

// See declaration comment (PluginEditor.h) — plan §5.5/§5.8.
void XivaEditor::loadSfzIntoMultisampler (const juce::File& f, bool createArrangerTrack)
{
    auto doImport = [this, f, createArrangerTrack]
    {
       #if XIVA_STANDALONE
        if (createArrangerTrack)
        {
            static const juce::Colour kSfzTrackColour (0xFF9060D0);
            pianoRollPanel.addSfzInstrumentTrack (f.getFileNameWithoutExtension(), kSfzTrackColour);
        }
       #else
        juce::ignoreUnused (createArrangerTrack);
       #endif

        // syncEngine defaults true — MultisamplerEditor's own
        // export-to-cache-SFZ/reload pipeline (performEngineSync()) is now
        // the only thing that points sfzPlayer2 at this load. There used
        // to also be a direct processor.sfzPlayer2.loadFile()/
        // loadSoundFontAsync() call right here on the original file, to
        // avoid this round-trip — removed on purpose: keeping both meant
        // two competing sources of truth for what's actually loaded, the
        // exact desync class this plan exists to close (see plan §5.5).
        multisamplerEditor.importFromFile (f);

        offerDrumKitAutoRouting (f);
    };

    if (! multisamplerEditor.isDirty())
    {
        doImport();
        return;
    }

    confirmOverlay = std::make_unique<ConfirmOverlay> (
        "Unsaved Multisampler Changes",
        "Loading " + f.getFileName() + " will replace the current MULTISAMPLER "
        "instrument. Unsaved changes will be lost.",
        "Replace",
        "Cancel");
    addAndMakeVisible (*confirmOverlay);
    confirmOverlay->setBounds (getLocalBounds());
    confirmOverlay->toFront (true);
    confirmOverlay->onResult = [this, doImport] (bool replace)
    {
        confirmOverlay.reset();
        if (replace)
            doImport();
    };
}

