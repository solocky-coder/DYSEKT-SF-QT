#pragma once
#include <vector>
#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_audio_processors/juce_audio_processors.h>

#include "PluginProcessor.h"
#include "bench/BenchLookAndFeel.h"
#include "ui/LogoBar.h"
#include "ui/HeaderBar.h"
#include "ui/MiniTransportBar.h"
#include "ui/NavRail.h"
#include "ui/GranularPanel.h"
#include "ui/PlayersOverviewPanel.h"
#include "ui/TopBar.h"
#include "ui/SliceTable.h"
#include "ui/SliceHeaderCard.h"
#include "ui/SliceRecordPanel.h"
#include "ui/SliceStrip.h"
#include "params/ParamIds.h"
#include "ui/SliceLane.h"
#include "ui/SliceControlBar.h"
#include "ui/WaveformView.h"
#include "ui/ShortcutsPanel.h"
#include "ui/FileBrowserPanel.h"
#include "ui/MixerPanel.h"
#include "ui/TrimDialog.h"
#include "ui/MidiLearnDialog.h"
#include "ui/ConfirmOverlay.h"
#include "audio/SfzLayoutClassifier.h"
#include "ui/RenameOverlay.h"
#include "ui/MessageOverlay.h"
#include "ui/ThemeEditorPanel.h"
#include "ui/ThemePickOverlay.h"
#include "TrimSession.h"
#include "ui/SliceLcdDisplay.h"
#include "ui/SliceWaveformLcd.h"
#include "ui/Sf2LcdDisplay.h"
#include "ui/Sf2WaveformLcd.h"
#include "ui/MultisamplerWaveformLcd.h"
#include "ui/WaveformOverview.h"
#include "ui/Sf2InstrumentWorkspace.h"
#include "ui/SfzPlayerDropdownPanel.h"
#include "ui/GlobalEqPanel.h"
#include "ui/multisampler/MultisamplerEditor.h"
#if XIVA_STANDALONE
#include "ui/PianoRollPanel.h"
#include "ui/ArrangeView.h"
#include "ui/SlotWindow.h"
#endif

// ── Layout constants ──────────────────────────────────────────────────────────
#include "ui/PluginEditorConstants.h"

class XivaEditor : public juce::AudioProcessorEditor,
                     public juce::FileDragAndDropTarget,
                     private juce::Timer
{
public:
    explicit XivaEditor (XivaProcessor&);
    ~XivaEditor() override;

    void paint              (juce::Graphics&) override;
    void paintOverChildren  (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress& key) override;
    void visibilityChanged() override;

    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void filesDropped (const juce::StringArray& files, int x, int y) override;


    juce::StringArray getAvailableThemes();
    void applyTheme (const juce::String& themeName);

#if XIVA_STANDALONE
    /// Share the standalone app's File / Audio-MIDI / Help menu bar with
    /// every separate editor window, while the MainWindow owns the model.
    void setWindowMenuBar (juce::MenuBarModel* model, int height)
    {
        slotWindow.setSharedMenuBar (model, height);
        pianoRollPanel.setSharedMenuBar (model, height);
    }
#endif

    void toggleBrowserPanel();
    void toggleSoftWave();
    void toggleMidiFollow();

    void showTrimDialog (const juce::File& file, bool isRelink = false);
    void showTrimMode   (const juce::File& file);

    /// Switch between interface modes.
    /// 0 = Waveform View (original), 1 = MULTISAMPLER.
    void setUiMode (int mode);
    void showGrainTab();   // menu entry: close any covering panel, then select the Grain tab
    /** Pushes the current tab / open-panel state into the Bench NavRail. */
    void syncNavRail();

    /** Derive and apply the correct MidiRouteMode from the current uiMode and
     *  activeSlot.  Call this whenever either changes instead of repeating the
     *  inline ternary everywhere.
     *
     *  Rules:
     *    activeSlot == Seq           → Sequencer
     *    uiMode == 1 (SFZ panel)     → SfPlayer
     *    otherwise                   → Slicer
     */
    void syncMidiRouteMode();
    void syncBrowserMode();   // keeps browserPanel's file-type filter matched to uiMode — see toggleBrowserPanel

    /** The editor's full local bounds. No aspect-ratio lock and no letterbox —
     *  the editor accepts whatever size/aspect the host gives it. Kept as a
     *  member + getter (rather than just calling getLocalBounds() inline)
     *  so paint()/paintOverChildren()/the free-function waveformFrameRect()
     *  helper all read the same up-to-date value without needing their own
     *  Component reference plumbing. */
    const juce::Rectangle<int>& getDesignArea() const noexcept { return designArea; }
    int getContentLeft() const noexcept { return navRail.isVisible() && navRail.getWidth() > 0 ? navRail.getRight() : designArea.getX(); }
    juce::Rectangle<int> getInspectorBounds() const noexcept { return sliceControlBar.isVisible() && sliceControlBar.getWidth() > 0 ? sliceControlBar.getBounds() : juce::Rectangle<int>(); }

private:
    void timerCallback() override;
    void showSliceRenameOverlay (int sliceIdx, const juce::String& currentName,
                                 bool targetEngine2 = false);
    void ensureDefaultThemes();
    void saveUserSettings (const juce::String& themeName);
    void loadUserSettings();

    XivaProcessor& processor;
    float    lastZoom              = -1.0f;
    float    lastScroll            = -1.0f;
    int      lastMidiFollowSlice   = -1;
    int      timerHz               = 30;
    bool     lastWaveformAnimating = false;
    bool     lastPreviewActive     = false;
    uint32_t lastUiSnapshotVersion = 0;
    int      lastNumSlices         = -1;
    bool     lastTrimActive        = false;

    /** True once the SF-player zone matrix has been successfully populated
     *  after the current sfzPlayer load.  Reset to false when a new file
     *  is queued so the timer re-runs panelDidShow on the next load. */
    bool sfzPanelRestored = false;

    /** Same for SFZ-Player (sfzPlayer2). */
    bool sfzPlayer2PanelRestored = false;

    /// Which panel occupies the bottom slot (browser or mixer).
    /// Mutually exclusive.
    enum class SlotContent { None, Browser, Mixer, Eq, Seq };
    SlotContent activeSlot   = SlotContent::None;
    juce::TextButton slicerRecButton { "RECORD" };
    SliceRecordPanel recordPanel { processor };
    bool recordPanelOpen = false;
    juce::TextButton slicerLoadButton { "LOAD SAMPLE" };   // Bench Slicer with no sample yet (the header card carries Load otherwise)
    bool browserAddZone      = false;  // Multi tab: browser was opened by ADD ZONE (audio) rather than IMPORT SFZ
    void openBrowserForTab (bool addZone = false);
    bool initBrowserOpen     = false;  // true until the first real sample is loaded

#if JUCE_WINDOWS && ! XIVA_STANDALONE
    // State for the host editor-window resize desync watchdog — see
    // timerCallback() in PluginEditor.cpp for the full explanation.
    int peerMismatchTicks = 0;
    int lastPeerMismatchW  = 0;
    int lastPeerMismatchH  = 0;
#endif
    int  waveformMode = 0;  // 0=Hard 1=Soft 2=Outline 3=Rectified 4=Mirrored 5=Bars 6=RMS 7=Stepped

    /// Current interface layout mode.
    /// 0 = Waveform View (original UI — never overwritten).
    /// 1 = MULTISAMPLER.
    int  uiMode = 0;

    /// Sticky "last shown" zone for syncMultisamplerDisplay()'s fallback tier —
    /// tracked by id (not index) so it survives zone reordering/insertion, and
    /// resolved back to an index by scanning the current zone list each time.
    /// Deliberately starts (and is reset back to) juce::Uuid::null() so the SCB/
    /// LCDs stay genuinely blank on init and on every fresh entry into the
    /// MULTISAMPLER tab, only picking up a default once the user has actually
    /// hovered or selected a zone at least once this tab-visit — see
    /// syncMultisamplerDisplay()'s doc comment.
    juce::Uuid lastMultisamplerZoneId = juce::Uuid::null();
    bool hasSampleLoaded = false;   // true once a sample with audio is loaded
    bool hasSampleLoaded2 = false;  // true once SFZ-PLAYER (sliceManager2/sampleData2) has a real sample loaded

    /// MULTISAMPLER tab (native MultisamplerInstrument model — see
    /// METRO-UI Multisampler Implementation Plan). MultisamplerEditor is
    /// the permanent content of this tab (uiMode == 1) — there is no
    /// separate open/close state any more. isMultisamplerTabActive() exists
    /// only so call sites read the same way they used to (previously
    /// checking showMultisamplerEditor); it's a pure function of uiMode.
    bool isMultisamplerTabActive() const noexcept { return uiMode == 1; }

    /// Pushes the right zone into both LCDs AND the SliceControlBar's zone
    /// summary/readout for MULTISAMPLER: the hovered zone
    /// (multisamplerEditor.getHoveredZoneIndex()) takes priority whenever
    /// the cursor is over the zone map — including mid-cycle through a
    /// stacked overlap via the wheel — falling back to the click-selected
    /// zone (getSelectedZoneIndex()) once hover goes back to -1. Safe to let
    /// the SCB summary follow hover too, even though that same readout
    /// doubles as the field-edit target: dragging an SCB zone field requires
    /// the mouse to be down on that cell, which is only reachable after the
    /// cursor has left the zone map (firing mouseExit -> hover back to -1 ->
    /// this resync back to the real selection) — see ZoneMapView::mouseExit
    /// and MultisamplerEditor::onZoneHoverChanged's doc comment. So an edit
    /// can never land while a hover preview from a different zone is still
    /// showing. If neither hover nor selection resolves to a zone (mouse off
    /// the map, nothing clicked), falls back to whichever zone was last
    /// legitimately shown this tab-visit (lastMultisamplerZoneId) rather than
    /// going blank — so moving the cursor off a zone you were just looking at
    /// keeps showing it instead of flashing empty. That sticky id is only
    /// ever set from a real hover/selection, and is reset to null on init and
    /// on every fresh entry into the tab, so the SCB/LCDs stay genuinely
    /// blank until the user actually hovers or clicks a zone — they never
    /// pop up a default on their own. Called from resized() (every layout
    /// pass, self-correcting), onZoneSelectionOrEditChanged, and
    /// onZoneHoverChanged.
    void syncMultisamplerDisplay();

    bool iconNeedsApplying = true;   // set icon once peer is available

    // Classifies an SFZ-PLAYER file's zones (see SfzLayoutClassifier.h) and,
    // if it reads as a drum kit, shows a ConfirmOverlay offering to
    // auto-assign each zone its own output bus. Shared by every load path
    // that can put a .sfz into sfzPlayer2 (file browser, drag-and-drop onto
    // the waveform view) so the prompt behaves identically regardless of how
    // the file got loaded.
    void offerDrumKitAutoRouting (const juce::File& sfzFile);

    // The one authoritative ".sfz replaces the MULTISAMPLER instrument"
    // load path (METRO-UI Multisampler Implementation Plan §5.5) — shared
    // by browserPanel.onLoadRequest's uiMode==1 branch and
    // waveformView.onSfzPlayerFileDropped. Guards against silently
    // discarding unsaved MULTISAMPLER edits (plan §5.8) via the same
    // ConfirmOverlay pattern offerDrumKitAutoRouting uses; proceeds
    // immediately when there's nothing to lose. offerDrumKitAutoRouting()
    // only fires after the import actually happens (never before a discard
    // the user might still cancel). createArrangerTrack: browser loads
    // create/update the SFZ-Player's Arranger track on load (standalone
    // only); the drag-and-drop path never had this wiring and this stays
    // that way — pass false to preserve that.
    void loadSfzIntoMultisampler (const juce::File& f, bool createArrangerTrack);

    /// The editor's full local bounds, cached each resized() so paint()/
    /// paintOverChildren()/waveformFrameRect() can read it. See
    /// getDesignArea() above.
    juce::Rectangle<int> designArea;

    std::unique_ptr<TrimSession>       trimSession;
    std::unique_ptr<TrimDialog>        trimDialog;
    std::unique_ptr<juce::Component>   midiLearnBackdrop;
    std::unique_ptr<MidiLearnDialog>   midiLearnDialog;
    std::unique_ptr<ConfirmOverlay>    confirmOverlay;
    std::unique_ptr<RenameOverlay>     renameOverlay;
    std::unique_ptr<MessageOverlay>    messageOverlay;   // themed replacement for AlertWindow::showMessageBoxAsync
    std::unique_ptr<ThemeEditorPanel>  themeEditorPanel;

    // ── Theme Editor "PICK" mode ─────────────────────────────────────────
    // A transparent, click-intercepting overlay covering the whole editor,
    // shown only while the Theme Editor's PICK button is active. Lets the
    // user click any widget in the *live* plugin UI to select the matching
    // row in the Theme Editor's list, instead of only the small preview
    // strip. Widgets opt in by tagging themselves with a "xivaThemeKey"
    // component property (see components tagged in the constructor below).
    // In standalone builds, slotWindow gets its own independent overlay
    // (see SlotWindowContent) since it's a genuinely separate OS window —
    // see wireUpPickModeForSlotWindow() in the .cpp.
    std::unique_ptr<ThemePickOverlay> pickOverlay;

    /// Resolves the theme key (e.g. "waveformBg", "slice7") represented by
    /// whatever's under the given point, walking up from the hit-tested
    /// component to find one tagged with a "xivaThemeKey" property.
    /// PadGridView is special-cased so a click resolves to the specific
    /// slice pad under the cursor rather than the whole grid.
    juce::String resolveThemeKeyAt (juce::Component* hit, juce::Point<int> posInEditor);

#if XIVA_STANDALONE
    /// Mirrors the PICK-mode wiring above, but for slotWindow — a genuinely
    /// separate OS-level window (Mixer/EQ/Arranger in standalone builds)
    /// that the main editor's pickOverlay can never see clicks in. Installs
    /// slotWindow.content's own pick overlay the first time PICK mode is
    /// turned on, then just shows/hides it in step with the main one.
    void setSlotWindowPickModeActive (bool active);
#endif

    XivaLookAndFeel lnf;
    BenchLookAndFeel  benchLnf;   // swapped in via setLookAndFeel() while a flat (Bench) theme is active

    TopBar          topBar { processor, processor.sequencer };   // Bench layout only; declared first so it sits behind logo/header/transport
    LogoBar         logoBar;
    HeaderBar       headerBar;
    SliceStrip      sliceStrip     { processor };   // Bench slicer chip strip under the waveform
    SliceTable      sliceTable     { processor };   // Bench slicer dock — see resized()
    std::unique_ptr<GranularPanel> grainPanel;   // created on first use
    bool overviewLocked = false;   // overview lock: selecting an arranger track doesn't switch away from the overview
    int  arrangerPlayer = -1;      // player (0..3) used by the arranger's selected track, -1 none
    void loadFromOverview (int player, const juce::File& f);
    void openBrowserForPlayer (int player);   // XIVA browser, aimed at one player (0 Slicer, 1 Multi, 2 SF2, 3 Grain)
    int  browserTarget = -1;                  // player the open browser loads into, -1 = by current tab
    std::unique_ptr<PlayersOverviewPanel> overviewPanel;   // PLAYERS tab (uiMode 4), created on first use
    NavRail         navRail;      // Bench layout only — see resized() / syncNavRail()
    MiniTransportBar transportBar { processor.sequencer };   // STOP/PLAY/REC/LOOP — where the UNDO/REDO row used to be

    SliceLcdDisplay  sliceLcd;
    SliceWaveformLcd sliceWaveformLcd;
    Sf2LcdDisplay    sf2Lcd;
    Sf2WaveformLcd   sf2WaveformLcd;
    MultisamplerWaveformLcd multisamplerWaveformLcd; // MULTISAMPLER's own dedicated right LCD (uiMode == 1)

    SliceLane        sliceLane;
    WaveformView     waveformView;
    SliceHeaderCard  sliceHeader    { processor, waveformView };   // Bench slicer header above the waveform
    WaveformOverview waveformOverview;
    SliceControlBar  sliceControlBar;

    FileBrowserPanel browserPanel;
    MixerPanel       mixerPanel;
    MultisamplerEditor multisamplerEditor { processor }; // MULTISAMPLER tab — permanent content, sole zone editor
    Sf2InstrumentWorkspace sfzDropdown;   // name kept — see all call sites below
    SfzPlayerDropdownPanel sfzPlayerDropdown;
    ShortcutsPanel   shortcutsPanel { processor };
    GlobalEqPanel    eqPanel;
#if XIVA_STANDALONE
    ArrangeView      arrangeView    { processor.sequencer, &processor.abletonLink };
    SlotWindow       slotWindow     { mixerPanel, eqPanel, arrangeView, lnf };
    PianoRollWindow  pianoRollPanel { processor.sequencer, lnf, &processor.abletonLink };
#endif

    juce::TooltipWindow tooltipWindow { this, 500 };

    void toggleMixerPanel();
    void toggleEqPanel();
    void toggleShortcutsPanel();

    void toggleThemeEditor();
    /** Live theme refresh: re-tints cached component colours, swaps flat/skinned look-and-feel,
        re-lays out if needed and repaints every window. Coalesced to one run per message-loop turn. */
    void refreshTheme();
    void refreshThemeNow();
    ThemeData colourBase;              // theme the components' explicit colours currently reflect
    bool themeRefreshPending = false;
    void toggleSeqPanel();

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (XivaEditor)
};
