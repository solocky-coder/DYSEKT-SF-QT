#include "MultisamplerEditor.h"
#include "../../audio/LoopFinder.h"
#include "../SharpCorners.h"
#include "../../PluginProcessor.h"
#include "../../PluginEditor.h"   // XivaEditor — needed for findParentComponentOfClass<XivaEditor>()
                                   // in showMidiLearnMenu's "Open MIDI Learn Dialog..." item below
#include "../XivaLookAndFeel.h"
#include "../SliceControlBar.h"
#include "../../audio/multisampler/SfzImporter.h"
#include "../../audio/multisampler/SfzExporter.h"
#include "../../audio/SfzZoneColours.h"
#include <algorithm>
#include <cmath>

namespace
{
    // juce::Label (like all juce::Component subclasses) has a deleted copy
    // constructor/assignment and no move operations, so it can't be built
    // and returned by value into an existing member. Configure in place
    // via a reference instead.
    void configureStaticLabel (juce::Label& l, const juce::String& text)
    {
        l.setText (text, juce::dontSendNotification);
        l.setJustificationType (juce::Justification::centredLeft);
        l.setInterceptsMouseClicks (false, false);
    }
}

MultisamplerEditor::MultisamplerEditor (XivaProcessor& processorToUse)
    : processor (processorToUse), zoneMapView (processorToUse)
{
    instrument.name = "New Instrument";

    addAndMakeVisible (zoneMapView);
    addAndMakeVisible (drumPads);
    drumPads.setVisible (false);
    drumPads.onPadSelected = [this] (int zoneIndex)
    {
        if (zoneIndex >= 0 && zoneIndex < (int) instrument.zones.size())
            zoneMapView.setSelectedZoneIds ({ instrument.zones[(size_t) zoneIndex].id });
    };
    drumPads.onPadContextMenu = [this] (int note, juce::Point<int> screenPosition)
    {
        showDrumPadContextMenu (note, screenPosition);
    };
    addAndMakeVisible (viewToggle);
    viewToggle.setVisible (true);
    drumPads.onSampleDropped = [this] (const juce::File& f, int note)
    {
        beginAddZoneTrim (f, note);   // trim, then straight onto this pad's key
    };
    viewToggle.onClick = [this]
    {
        if (! instrument.drumKit) setKitMode (true, true);
        else                      showPads (! padsShown);
    };
    updateViewToggle();
    zoneMapView.setInstrument (&instrument);
    zoneMapView.onSelectionChanged = [this] { refreshInspectorFromSelection(); };
    zoneMapView.onZoneHovered = [this] (juce::Uuid hoveredId)
    {
        // Display only — mirrors refreshInspectorFromSelection()'s id
        // bookkeeping but never touches inspectedZoneId/selection state,
        // matching ZoneMapView::onZoneHovered's own contract.
        hoveredZoneId = hoveredId;
        refreshZoneLcdDisplay();   // hover takes priority in zoneLcd too
        if (onZoneHoverChanged) onZoneHoverChanged();
    };
    zoneMapView.onZoneEditing      = [this]
    {
        dirty = true;
        drumPads.rebuild();
        // Live-drag readout — matches ZONES' onZoneEdited pushing into SCB
        // on every drag frame, not just on commit, via the same
        // refreshInspectorFromSelection() -> onZoneSelectionOrEditChanged path.
        refreshInspectorFromSelection();
        repaint();
    };
    zoneMapView.onZoneEditCommitted = [this]
    {
        dirty = true;
        drumPads.rebuild();
        refreshInspectorFromSelection();
        scheduleEngineSync();
        if (onInstrumentChanged) onInstrumentChanged();
    };
    zoneMapView.onZoneDeleted = [this]
    {
        // Same downstream effects as a committed drag edit (dirty flag,
        // debounced resync, chrome notification) — a deletion is just
        // another committed model edit, it just didn't come from a drag.
        dirty = true;
        drumPads.rebuild();
        refreshInspectorFromSelection();
        scheduleEngineSync();
        if (onInstrumentChanged) onInstrumentChanged();
    };
    zoneMapView.onZoneAdded = [this]
    {
        // "Repeat Zone" / "Paste Zone" (right-click menu) — same downstream
        // effects as onZoneEditCommitted/onZoneDeleted above; adding a zone
        // is just another committed model edit.
        dirty = true;
        drumPads.rebuild();
        refreshInspectorFromSelection();
        scheduleEngineSync();
        if (onInstrumentChanged) onInstrumentChanged();
    };
    zoneMapView.onRenameZoneRequested = [this] (juce::Uuid zid) { promptRenameZone (zid); };
    zoneMapView.onTrimZoneRequested = [this] (juce::Uuid zoneIdToTrim)
    {
        beginTrimExistingZone (zoneIdToTrim);
    };

    configureStaticLabel (titleLabel, "MULTISAMPLER");
    // Bumped 13->17 per feedback on the annotated screenshot — the section
    // title read too small next to the rest of the (now taller, kHeaderH
    // 32->40) header row.
    titleLabel.setFont (juce::FontOptions (17.0f, juce::Font::bold));
    addAndMakeVisible (titleLabel);

    // zoneTagLabel/zoneBadgeLabel start blank — refreshZoneLcdDisplay()
    // (called at the end of this constructor) populates them from
    // zoneLcd.getZoneTitleText()/isShowingPreview()/isShowingAuditioning()
    // the same way it already does for zoneLcd itself.
    configureStaticLabel (zoneTagLabel, {});
    // Centred within its slot (set in resized()), which now floats in the
    // middle of the header's blank gap rather than hugging the toolbar —
    // per feedback on the annotated screenshot, sitting flush against the
    // toolbar read as disconnected from the title on the opposite side.
    zoneTagLabel.setJustificationType (juce::Justification::centred);
    // Bumped 12.5->15 alongside the reposition in resized() — floating
    // alone in the header now instead of tucked beside the toolbar, it
    // needed to read as prominently as the buttons across from it.
    zoneTagLabel.setFont (juce::FontOptions (15.0f, juce::Font::bold));
    addAndMakeVisible (zoneTagLabel);

    configureStaticLabel (zoneBadgeLabel, {});
    zoneBadgeLabel.setFont (juce::FontOptions (10.0f, juce::Font::bold));
    addAndMakeVisible (zoneBadgeLabel);

    addAndMakeVisible (editLayerCombo);
    editLayerCombo.setTextWhenNothingSelected ("EDIT LAYER");
    editLayerCombo.setTextWhenNoChoicesAvailable ("EDIT LAYER");
    editLayerCombo.setEnabled (false);
    editLayerCombo.onChange = [this]
    {
        const int idx = editLayerCombo.getSelectedId() - 1;
        if (idx < 0 || idx >= (int) editLayerStackIds.size())
            return;
        // Fires ZoneMapView::onSelectionChanged -> refreshInspectorFromSelection()
        // -> refreshEditLayerCombo(), which re-selects this same entry — see
        // that method's doc comment.
        zoneMapView.bringZoneToFrontForEditing (editLayerStackIds[(size_t) idx]);
    };

    addAndMakeVisible (addZoneButton);
    addZoneButton.onClick = [this] { if (onRequestBrowser) onRequestBrowser (true); else addZoneClicked(); };

    addAndMakeVisible (importButton);
    importButton.onClick = [this] { if (onRequestBrowser) onRequestBrowser (false); else importSfzClicked(); };

    addAndMakeVisible (exportButton);
    exportButton.onClick = [this] { exportSfzClicked(); };

    addAndMakeVisible (newButton);
    newButton.onClick = [this] { newInstrumentClicked(); };

    addAndMakeVisible (saveButton);
    saveButton.setEnabled (false);   // enabled while there are unsaved edits (kept in sync by paint())
    saveButton.onClick = [this] { saveInPlace(); repaint(); };

    // ── Zone LCD ─────────────────────────────────────────────────────────
    addAndMakeVisible (zoneLcd);
    zoneLcd.onFieldEdited = [this] (MultisamplerZoneField field, float value, bool isCommit)
    {
        applyZoneFieldEdit (field, value, isCommit);
    };
    zoneLcd.onFieldLearnMenuRequested = [this] (MultisamplerZoneField field, juce::Point<int> screenPos)
    {
        showMidiLearnMenu (field, screenPos);
    };
    zoneLcd.setMidiLearnManager (&processor.midiLearn);

    // OUT (output bus) only makes sense to show where something can act on
    // an AUX 1–15 choice. In a real DAW host, any bus can be routed
    // freely, but the standalone build hard-caps its audio device to 2
    // output channels and only ever pulls the processor's Main bus into
    // the callback (see standalone/MainWindow.h) — so AUX 1–15 there is a
    // dead end: audio renders internally but never reaches a speaker. Set
    // once at construction (wrapperType doesn't change for the lifetime of
    // an editor instance) via JUCE's own wrapperType, the same mechanism
    // used elsewhere in this app to distinguish standalone from a hosted
    // plugin. See MultisamplerZoneLcd::setOutputBusVisible()'s doc comment
    // for why this removes the field from the layout rather than just
    // disabling it.
    zoneLcd.setOutputBusVisible (processor.wrapperType != juce::AudioProcessor::wrapperType_Standalone);

    refreshZoneLcdDisplay();   // starts empty — nothing selected/hovered yet

    refreshInspectorFromSelection();   // starts disabled — nothing selected yet

    // Steady 30 Hz poll for CC values processMidi() stages into
    // processor.msMidiLearn* — see pollMidiLearnCc()'s doc comment in the
    // header for why the audio thread can't just apply them itself.
    midiLearnPoller.start();
}

MultisamplerEditor::~MultisamplerEditor()
{
    midiLearnPoller.stop();
    trimAuditionPlayheadPoller.stop();
    stopTimer();
}

// ── Layout / paint ───────────────────────────────────────────────────────

void MultisamplerEditor::paint (juce::Graphics& g)
{
    const auto& theme = getTheme();
    auto bounds = getLocalBounds().toFloat();

    const float rad = theme.isBench() ? theme.cornerRadius : 6.0f;
    g.setColour (theme.isBench() ? theme.waveformBg : theme.darkBar);
    xivaSharp::fill (g, bounds, rad);
    g.setColour (theme.isBench() ? theme.separator : theme.accent.withAlpha (0.5f));
    xivaSharp::draw (g, bounds.reduced (0.5f), rad, 1.0f);

    g.setColour (theme.separator);
    g.drawHorizontalLine (kHeaderH, 4.0f, bounds.getWidth() - 4.0f);

    if (saveButton.isEnabled() != dirty)
        saveButton.setEnabled (dirty);
}

void MultisamplerEditor::resized()
{
    auto r = getLocalBounds().reduced (6);

    auto header = r.removeFromTop (kHeaderH - 6);
    const auto headerFull = header;   // full-width row, before left/right consumption below
    titleLabel.setBounds (header.removeFromLeft (140));
    header.removeFromRight (4);
    saveButton.setBounds   (header.removeFromRight (60));
    header.removeFromRight (4);
    newButton.setBounds    (header.removeFromRight (60));
    header.removeFromRight (4);
    exportButton.setBounds (header.removeFromRight (90));
    header.removeFromRight (4);
    importButton.setBounds (header.removeFromRight (90));
    header.removeFromRight (4);
    addZoneButton.setBounds (header.removeFromRight (84));
    header.removeFromRight (4);
    editLayerCombo.setBounds (header.removeFromRight (150));
    header.removeFromRight (4);
    viewToggle.setBounds (header.removeFromRight (74));

    // zoneBadgeLabel (the PREVIEW/AUDITIONING badge) keeps a small fixed
    // slot right against the combo, since it's contextual to editing.
    header.removeFromRight (8);
    zoneBadgeLabel.setBounds (header.removeFromRight (90));
    header.removeFromRight (6);

    // zoneTagLabel ("ZONE NN   name") centres itself on controlFrameCentreX
    // — the x-centre of the DualLcdControlFrame one row up, supplied by
    // PluginEditor every layout pass via setControlFrameCentreX() — so it
    // reads as tied to that frame rather than to this header's own,
    // asymmetric left/right toolbar clusters. Clamped against the FULL
    // header row (headerFull), not the leftover gap between clusters,
    // since the leftover gap is exactly the wrong-answer this replaces —
    // clamping to it would just reproduce the old off-centre behaviour on
    // any window narrow enough for the target point to fall near a
    // button. Falls back to centring in the full header only until
    // PluginEditor has laid out at least once (controlFrameCentreX == -1).
    constexpr int kZoneTagW = 240;
    const int fallbackCentreX = headerFull.getCentreX();
    int tagCentreX = (controlFrameCentreX >= 0) ? controlFrameCentreX : fallbackCentreX;
    tagCentreX = juce::jlimit (headerFull.getX() + kZoneTagW / 2,
                                headerFull.getRight() - kZoneTagW / 2,
                                tagCentreX);
    zoneTagLabel.setBounds (juce::Rectangle<int> (kZoneTagW, headerFull.getHeight())
                                 .withCentre ({ tagCentreX, headerFull.getCentreY() }));

    r.removeFromTop (6);
    zoneLcd.setBounds (r.removeFromTop (MultisamplerZoneLcd::kPreferredHeight));

    r.removeFromTop (6);
    zoneMapView.setBounds (r);
    drumPads.setBounds (r);
    drumPads.toFront (false);
}

// ── Instrument lifecycle ────────────────────────────────────────────────

std::vector<KeysPanel::Keyzone> MultisamplerEditor::toKeyzones (const MultisamplerInstrument& instrument)
{
    std::vector<KeysPanel::Keyzone> zones;
    zones.reserve (instrument.zones.size());

    int colIdx = 0;
    for (const auto& z : instrument.zones)
    {
        if (! z.enabled)
            continue;   // matches SfzExporter — a muted zone was never in the file ZONES would parse either

        KeysPanel::Keyzone kz;
        kz.loKey     = z.lowKey;
        kz.hiKey     = z.highKey;
        kz.loVel     = z.lowVelocity;
        kz.hiVel     = z.highVelocity;
        kz.rootPitch = z.rootKey;
        kz.isLooped  = (z.loopMode != LoopMode::noLoop);
        kz.isSfz     = true;   // editable, same convention as parseSfzZones()

        // A user-picked colour (see ZoneMapView::showZoneContextMenu) always
        // wins over the palette-index default — same preference rule
        // ZoneMapView::rebuildLayout() applies, so the keyboard highlight
        // never disagrees with the zone map about a manually recoloured
        // zone's colour. Otherwise: same palette/indexing as
        // parseSfzZones() so a file's zone colours read identically
        // regardless of which editor produced this list — see
        // toKeyzones()'s header comment.
        kz.colour = z.hasCustomColour ? juce::Colour (z.customColourArgb)
                                       : SfzZoneColours::zoneColour (colIdx);
        ++colIdx;

        kz.name = (z.name.isNotEmpty() || z.sampleFile != juce::File())
                      ? z.displayName()
                      : ("Zone " + juce::String (colIdx));

        kz.volDb      = z.gainDb;
        kz.pan        = z.pan;
        kz.tuneCents  = z.tuneCents;
        kz.releaseSec = z.releaseSeconds;

        zones.push_back (kz);
    }

    return zones;
}

void MultisamplerEditor::setInstrument (MultisamplerInstrument newInstrument, bool syncEngine)
{
    // A wholesale swap must not let a still-pending debounced sync from
    // *this* (about-to-be-replaced) instrument's edits land afterward and
    // misread as an in-place edit against the new one — see
    // cancelPendingEngineSync()'s declaration comment, which already
    // documented this call site as the intended caller. (The background
    // export job dispatched by an already-fired performEngineSync() is a
    // separate race, handled instead by engineSyncGeneration — see that
    // method.)
    cancelPendingEngineSync();

    drumPads.releaseHeldNote();   // never leave an audition note hanging across a swap
    instrument = std::move (newInstrument);
    dirty = false;
    zoneMapView.setInstrument (&instrument);
    // Kits (instrument.drumKit, restored from .metrokit JSON / the SFZ
    // xiva_drum_kit opcode, or set by the load-time classifier right after)
    // open in PADS; everything else in ZONES. Done here, synchronously with the
    // swap, so the zone map is never painted first.
    applyKitView (true);
    refreshInspectorFromSelection();
    if (syncEngine)
        performEngineSync (true);   // not debounced — a wholesale swap should reflect immediately
    if (onInstrumentChanged) onInstrumentChanged();
    repaint();
}

void MultisamplerEditor::newInstrumentClicked()
{
    auto doNew = [this]
    {
        setInstrument (MultisamplerInstrument{});
        instrument.name = "New Instrument";
    };

    // Plan §5.6: NEW is an instrument-replacing action and must not
    // silently discard unsaved edits. See onConfirmDiscardIfDirty's
    // declaration comment — a dirty instrument with no handler wired
    // blocks the action rather than discarding un-prompted.
    if (! dirty)
        doNew();
    else if (onConfirmDiscardIfDirty)
        onConfirmDiscardIfDirty (doNew);
}

void MultisamplerEditor::addZoneClicked()
{
    // Stage 1 of 3: pick a sample. beginAddZoneTrim() opens the trim step,
    // which hands off to beginAddZoneKeyMapping() (the original
    // AddZoneOverlay step), which hands off to commitAddedZone(). See the
    // three-stage split's declaration comment in MultisamplerEditor.h.
    fileChooser = std::make_unique<juce::FileChooser> (juce::String::fromUTF8 ("Add sample as new zone…"), juce::File(),
                                                         "*.wav;*.aif;*.aiff;*.flac;*.ogg");
    fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [this] (const juce::FileChooser& fc)
        {
            const auto chosen = fc.getResult();
            if (! chosen.existsAsFile()) return; // cancelled

            beginAddZoneTrim (chosen);
        });
}

void MultisamplerEditor::beginAddZoneTrim (const juce::File& sampleFile, int forcedNote)
{
    zoneTrimOverlay = std::make_unique<AddZoneTrimOverlay> (sampleFile, processor.fileLoadPool);
    wireZoneTrimOverlayAudition();
    zoneTrimOverlay->onResult = [this, sampleFile, forcedNote] (AddZoneTrimOverlay::Result result, bool confirmed)
    {
        // Stop chromatic audition immediately — the overlay (and whatever
        // was auditioning through it) is closing either way. See
        // wireZoneTrimOverlayAudition()'s declaration comment.
        processor.resetTrimAudition();
        trimAuditionPlayheadPoller.stop();

        // Same deferred-reset use-after-free fix the key-mapping step below
        // uses: let onResult unwind before the overlay (currently on the
        // call stack) is destroyed.
        juce::MessageManager::callAsync ([this]
        {
            if (zoneTrimOverlay)
            {
                removeChildComponent (zoneTrimOverlay.get());
                zoneTrimOverlay.reset();
            }
        });

        if (! confirmed) return;   // cancelled or decode failed — instrument untouched

        if (forcedNote >= 0)       // dropped on a drum pad: key range is already decided
            commitAddedZone (sampleFile, result.start, result.end, result.totalFrames,
                             forcedNote, forcedNote, forcedNote);
        else
            beginAddZoneKeyMapping (sampleFile, result.start, result.end, result.totalFrames);
    };

    addAndMakeVisible (*zoneTrimOverlay);
    zoneTrimOverlay->setBounds (getLocalBounds());
    zoneTrimOverlay->toFront (true);
}

void MultisamplerEditor::wireZoneTrimOverlayAudition()
{
    // Wires zoneTrimOverlay's chromatic-audition hooks (onSampleDecoded/
    // onTrimChanged) to PluginProcessor's trim-audition voice pool, and
    // starts trimAuditionPlayheadPoller so the overlay's playhead tracks
    // playback — shared by both call sites that open the overlay
    // (beginAddZoneTrim() for a brand-new sample, beginTrimExistingZone()
    // for "Trim Sample" on an existing zone). See PluginProcessor.h's
    // trimAuditionActive doc comment for why this stays independent of the
    // live instrument. Chromatic audition itself is physical-MIDI-only now
    // (see processMidi()'s trimAuditionActive branch) — there's no
    // on-screen keyboard here for this class to wire a note callback to.
    jassert (zoneTrimOverlay != nullptr);

    processor.trimAuditionActive.store (true, std::memory_order_relaxed);

    zoneTrimOverlay->onSampleDecoded = [this] (SampleData::SnapshotPtr decoded, double sourceSampleRate)
    {
        processor.trimAuditionSample.applyDecodedSample (std::move (decoded));
        processor.trimAuditionSampleRate.store (sourceSampleRate, std::memory_order_relaxed);
    };
    zoneTrimOverlay->onTrimChanged = [this] (int64_t start, int64_t end)
    {
        processor.trimAuditionRegionStart.store (start, std::memory_order_relaxed);
        processor.trimAuditionRegionEnd.store   (end,   std::memory_order_relaxed);
    };

    trimAuditionPlayheadPoller.start();
}

void MultisamplerEditor::beginAddZoneKeyMapping (const juce::File& sampleFile,
                                                  int64_t trimStart, int64_t trimEnd, int64_t totalFrames)
{
    // Default: start just above the highest key currently mapped, so a
    // second Add Zone doesn't silently overlap the first.
    int prevHiKey = -1;
    for (const auto& z : instrument.zones)
        prevHiKey = juce::jmax (prevHiKey, z.highKey);
    const int defaultLo = (prevHiKey < 0) ? 0 : juce::jmin (prevHiKey + 1, 127);

    zoneAddOverlay = std::make_unique<AddZoneOverlay> (sampleFile.getFileNameWithoutExtension(), defaultLo);
    zoneAddOverlay->onResult = [this, sampleFile, trimStart, trimEnd, totalFrames]
                               (int lo, int hi, int root, bool confirmed)
    {
        // Defer the reset so it runs after onResult has returned and
        // AddZoneOverlay is no longer on the call stack (use-after-free
        // fix — same pattern PluginEditor's equivalent flow uses).
        juce::MessageManager::callAsync ([this]
        {
            if (zoneAddOverlay)
            {
                removeChildComponent (zoneAddOverlay.get());
                zoneAddOverlay.reset();
            }
        });

        if (! confirmed) return;   // cancelled — instrument untouched, even though trim was confirmed

        commitAddedZone (sampleFile, trimStart, trimEnd, totalFrames, lo, hi, root);
    };

    addAndMakeVisible (*zoneAddOverlay);
    zoneAddOverlay->setBounds (getLocalBounds());
    zoneAddOverlay->toFront (true);
}

void MultisamplerEditor::commitAddedZone (const juce::File& sampleFile,
                                           int64_t trimStart, int64_t trimEnd, int64_t totalFrames,
                                           int lo, int hi, int root)
{
    SampleZone zone;
    zone.sampleFile = sampleFile;
    zone.lowKey     = lo;
    zone.highKey    = hi;
    zone.rootKey    = root;

    // Preserve the model convention for an untrimmed selection (see
    // SampleZone.h: "-1 == full sample length") rather than writing the
    // file's current length as a literal sampleEnd — that would freeze a
    // "whole file" selection to whatever length the file happened to be
    // at Add Zone time, instead of tracking the file the way an untouched
    // zone always has.
    const bool spansWholeFile = trimStart == 0 && trimEnd >= totalFrames;
    zone.sampleStart = trimStart;
    zone.sampleEnd   = spansWholeFile ? -1 : trimEnd;

    const auto& added = instrument.addZone (std::move (zone));

    dirty = true;
    zoneMapView.setSelectedZoneIds ({ added.id });
    zoneMapView.refresh();
    drumPads.rebuild();
    if (padsShown && lo == hi)
        drumPads.setSelectedNote (lo);
    refreshInspectorFromSelection();
    scheduleEngineSync();
    if (onInstrumentChanged) onInstrumentChanged();
    repaint();
}

void MultisamplerEditor::promptRenameZone (const juce::Uuid& zoneId)
{
    auto* z = instrument.findZone (zoneId);
    if (z == nullptr) return;

    auto* aw = new juce::AlertWindow ("Rename zone", "Name shown in the zone map, zone display and Arranger track.",
                                      juce::MessageBoxIconType::NoIcon);
    aw->addTextEditor ("name", z->displayName());
    aw->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
    aw->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));

    juce::Component::SafePointer<MultisamplerEditor> safe (this);
    aw->enterModalState (true, juce::ModalCallbackFunction::create ([safe, aw, zoneId] (int result)
    {
        if (result != 1 || safe == nullptr) return;
        const auto text = aw->getTextEditorContents ("name").trim().retainCharacters (
            juce::String ("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 _-.()#+&'")).trim();
        safe->renameZone (zoneId, text);
    }), true);
}

void MultisamplerEditor::promptRenameZoneForKeyRange (int loKey, int hiKey)
{
    for (const auto& z : instrument.zones)
        if (z.lowKey == loKey && z.highKey == hiKey)
        {
            promptRenameZone (z.id);
            return;
        }
}

void MultisamplerEditor::renameZone (const juce::Uuid& zoneId, const juce::String& newName)
{
    auto* z = instrument.findZone (zoneId);
    if (z == nullptr) return;

    // Back to the file name when the field is cleared or equals the file name.
    const auto fileName = z->sampleFile != juce::File() ? z->sampleFile.getFileNameWithoutExtension() : juce::String();
    const auto finalName = (newName.isEmpty() || newName == fileName) ? juce::String() : newName;
    if (z->name == finalName) return;
    z->name = finalName;

    // A label only: no engine re-render needed. Redraw the views, mark dirty and notify the chrome,
    // which rebuilds the Arranger layer tracks from the zone names (so the sequencer follows).
    dirty = true;
    zoneMapView.refresh();
    refreshInspectorFromSelection();
    refreshZoneLcdDisplay();
    repaint();
    if (onInstrumentChanged) onInstrumentChanged();
}

void MultisamplerEditor::beginTrimExistingZone (const juce::Uuid& zoneId)
{
    // "Trim Sample" (right-click menu) — reopens the same overlay used to
    // trim a brand new sample in the Add Zone flow, but seeded with an
    // existing zone's current sampleFile/sampleStart/sampleEnd instead. See
    // this method's declaration comment for why it writes straight back to
    // the zone rather than routing through beginAddZoneKeyMapping()/
    // commitAddedZone().
    auto* zone = instrument.findZone (zoneId);
    if (zone == nullptr) return;

    // Nothing to decode/trim if the sample doesn't currently resolve —
    // same guard AddZoneTrimOverlay's own decode-failure path would hit
    // anyway, just without the wasted round trip through the file system.
    if (zone->hasMissingSample()) return;

    zoneTrimOverlay = std::make_unique<AddZoneTrimOverlay> (zone->sampleFile, processor.fileLoadPool,
                                                             zone->sampleStart, zone->sampleEnd);
    wireZoneTrimOverlayAudition();
    zoneTrimOverlay->onResult = [this, zoneId] (AddZoneTrimOverlay::Result result, bool confirmed)
    {
        // Stop chromatic audition immediately — same reasoning as
        // beginAddZoneTrim()'s onResult.
        processor.resetTrimAudition();
        trimAuditionPlayheadPoller.stop();

        // Same deferred-reset use-after-free fix beginAddZoneTrim() uses:
        // let onResult unwind before the overlay (currently on the call
        // stack) is destroyed.
        juce::MessageManager::callAsync ([this]
        {
            if (zoneTrimOverlay)
            {
                removeChildComponent (zoneTrimOverlay.get());
                zoneTrimOverlay.reset();
            }
        });

        if (! confirmed) return;   // cancelled or decode failed — instrument untouched

        auto* z = instrument.findZone (zoneId);
        if (z == nullptr) return;   // zone was deleted while the overlay was open

        // Same "-1 == full sample length" convention commitAddedZone()
        // writes for a brand new zone — see its comment — so re-trimming
        // back out to the full file round-trips to the same sampleEnd a
        // never-trimmed zone would have, not a literal frame count frozen
        // to this file's length right now.
        const bool spansWholeFile = result.start == 0 && result.end >= result.totalFrames;
        z->sampleStart = result.start;
        z->sampleEnd   = spansWholeFile ? -1 : result.end;

        dirty = true;
        zoneMapView.refresh();
    drumPads.rebuild();
        refreshInspectorFromSelection();
        scheduleEngineSync();
        if (onInstrumentChanged) onInstrumentChanged();
        repaint();
    };

    addAndMakeVisible (*zoneTrimOverlay);
    zoneTrimOverlay->setBounds (getLocalBounds());
    zoneTrimOverlay->toFront (true);
}

// ── SFZ import / export ─────────────────────────────────────────────────

void MultisamplerEditor::importSfzClicked()
{
    fileChooser = std::make_unique<juce::FileChooser> (juce::String::fromUTF8 ("Import SFZ…"), juce::File(), "*.sfz");
    fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [this] (const juce::FileChooser& fc)
        {
            const auto file = fc.getResult();
            if (! file.existsAsFile()) return;

            // Plan §5.7: IMPORT SFZ replaces the whole instrument the same
            // way NEW does — same dirty guard, see newInstrumentClicked()
            // and onConfirmDiscardIfDirty's declaration comment.
            auto doImport = [this, file] { importFromFile (file); };
            if (! dirty)
                doImport();
            else if (onConfirmDiscardIfDirty)
                onConfirmDiscardIfDirty (doImport);
        });
}

bool MultisamplerEditor::importFromFile (const juce::File& file, bool syncEngine)
{
    auto result = SfzImporter::importFile (file);
    if (! result.success)
    {
        if (onImportWarnings)
        {
            SfzImporter::Warning fatal;
            fatal.kind   = SfzImporter::Warning::Kind::malformedOpcode;
            fatal.detail = result.errorMessage.isNotEmpty()
                               ? result.errorMessage : "Import failed.";
            onImportWarnings (file.getFileName(), false, { fatal });
        }
        return false;
    }

    setInstrument (std::move (result.instrument), syncEngine);
    lastSavedFile = file;   // setInstrument() already cleared dirty — this is now the save target
    if (! result.warnings.empty() && onImportWarnings)
        onImportWarnings (file.getFileName(), true, result.warnings);
    return true;
}

void MultisamplerEditor::exportSfzClicked()
{
    fileChooser = std::make_unique<juce::FileChooser> (juce::String::fromUTF8 ("Export SFZ…"), juce::File(), "*.sfz");
    fileChooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
        [this] (const juce::FileChooser& fc)
        {
            auto file = fc.getResult();
            if (file == juce::File()) return;
            if (! file.hasFileExtension ("sfz")) file = file.withFileExtension ("sfz");

            SfzExporter::Options opts;
            opts.useRelativeSamplePaths = true;
            if (SfzExporter::exportToFile (instrument, file, opts))
            {
                // The file just picked is now the thing SAVE / discard-revert
                // operate against, same as an IMPORT SFZ would set it.
                lastSavedFile = file;
                clearDirtyFlag();

                // clearDirtyFlag() alone never reaches the SCB — its SAVE
                // button reads a *cached copy* of isDirty() that only gets
                // refreshed inside onInstrumentChanged (see PluginEditor's
                // sliceControlBar.setInstrumentDirty(...) callback). Without
                // firing it here, the SAVE button silently stays lit and
                // clickable after a successful export, with zero visible
                // sign that anything happened — indistinguishable from the
                // button doing nothing at all.
                if (onInstrumentChanged) onInstrumentChanged();
            }
        });
}

void MultisamplerEditor::saveInPlace()
{
    if (lastSavedFile == juce::File())
    {
        // Never imported from or saved to anything yet (e.g. built from
        // scratch via NEW) — there's nothing to silently overwrite, so
        // fall back to the same Save-As picker EXPORT SFZ uses.
        exportSfzClicked();
        return;
    }

    SfzExporter::Options opts;
    opts.useRelativeSamplePaths = true;
    if (SfzExporter::exportToFile (instrument, lastSavedFile, opts))
    {
        clearDirtyFlag();

        // Same reason as exportSfzClicked()'s success path: without this,
        // the SCB's cached instrumentDirty mirror never learns the save
        // happened, so its SAVE button stays lit/clickable with no visible
        // change — the save silently succeeds on disk but looks like the
        // button did nothing.
        if (onInstrumentChanged) onInstrumentChanged();
    }
}

void MultisamplerEditor::discardPendingEdits()
{
    if (lastSavedFile.existsAsFile())
    {
        // Reload from disk — this both undoes the in-memory edits and
        // resyncs the live engine back to what's actually on disk (it may
        // currently be pointed at a debounced preview of the discarded
        // edits, per performEngineSync()).
        importFromFile (lastSavedFile, true);
    }
    else
    {
        // Never saved anywhere — "discard" just means back to blank.
        setInstrument (MultisamplerInstrument{});
    }
    clearDirtyFlag();   // belt-and-braces: both paths above already do this
}

// ── Engine sync (plan §5 "Playback synchronization") ────────────────────

bool MultisamplerEditor::isLiveZoneField (MultisamplerZoneField f) noexcept
{
    switch (f)
    {
        case MultisamplerZoneField::tune:
        case MultisamplerZoneField::pan:
        case MultisamplerZoneField::gain:
        case MultisamplerZoneField::cutoff:
        case MultisamplerZoneField::resonance:
        case MultisamplerZoneField::eq1Freq: case MultisamplerZoneField::eq1Gain: case MultisamplerZoneField::eq1Bw:
        case MultisamplerZoneField::eq2Freq: case MultisamplerZoneField::eq2Gain: case MultisamplerZoneField::eq2Bw:
        case MultisamplerZoneField::eq3Freq: case MultisamplerZoneField::eq3Gain: case MultisamplerZoneField::eq3Bw:
            return true;
        default:
            return false;
    }
}

void MultisamplerEditor::pushLiveZoneParams()
{
    auto& table = processor.liveZoneTable;

    // Start from "nothing live", then write every enabled zone over its key range. Where zones overlap
    // (velocity layers) the later zone wins — the per-note table is a one-value-per-key approximation.
    for (auto& n : table.notes)
        n.valid.store (false, std::memory_order_relaxed);

    for (const auto& z : instrument.zones)
    {
        if (! z.enabled)
            continue;
        for (int note = juce::jlimit (0, 127, z.lowKey); note <= juce::jlimit (0, 127, z.highKey); ++note)
        {
            auto& n = table.notes[(size_t) note];
            n.gainDb.store    (juce::jlimit (-60.0f, 12.0f, z.gainDb), std::memory_order_relaxed);
            n.pan.store       (juce::jlimit (-1.0f, 1.0f, z.pan),      std::memory_order_relaxed);
            n.tuneCents.store (z.tuneCents,                             std::memory_order_relaxed);
            n.cutoffHz.store  (z.filterCutoffHz,                        std::memory_order_relaxed);
            n.res.store       (z.filterResonance,                       std::memory_order_relaxed);
            n.eqFreq[0].store (z.eq1Freq, std::memory_order_relaxed);  n.eqGain[0].store (z.eq1Gain, std::memory_order_relaxed);  n.eqBw[0].store (z.eq1Bw, std::memory_order_relaxed);
            n.eqFreq[1].store (z.eq2Freq, std::memory_order_relaxed);  n.eqGain[1].store (z.eq2Gain, std::memory_order_relaxed);  n.eqBw[1].store (z.eq2Bw, std::memory_order_relaxed);
            n.eqFreq[2].store (z.eq3Freq, std::memory_order_relaxed);  n.eqGain[2].store (z.eq3Gain, std::memory_order_relaxed);  n.eqBw[2].store (z.eq3Bw, std::memory_order_relaxed);
            n.valid.store (true, std::memory_order_relaxed);
            n.serial.store (n.serial.load (std::memory_order_relaxed) + 1u, std::memory_order_release);
        }
    }
}

void MultisamplerEditor::scheduleEngineSync()
{
    // Restarting the timer on every call is the debounce: only the last
    // edit in a burst (e.g. a drag) actually fires performEngineSync().
    startTimer (kEngineSyncDebounceMs);
}

void MultisamplerEditor::timerCallback()
{
    stopTimer();
    performEngineSync (false);   // debounced timer only ever fires after an in-place edit
}

void MultisamplerEditor::performEngineSync (bool isFreshLoad)
{
    // Plan §5.12: SfzExporter::exportToFile() re-renders every zone to SFZ
    // text and writes it to disk, synchronously — for a large instrument
    // that's real work, and this used to all run on the message thread.
    // The render+write now happens on processor.fileLoadPool (the same
    // single-thread pool every other background file load in this plugin
    // already shares) instead. SfzExporter::render()/exportToFile() are
    // pure functions of their arguments, so a snapshot copy of `instrument`
    // taken here (still on the UI thread) is safe for the background job
    // to read — the live `instrument` member keeps changing underneath it
    // on the UI thread, but the copy doesn't.
    //
    // engineSyncGeneration (see its declaration) guards against a stale
    // background export finishing after a newer one was already
    // dispatched — e.g. two edits close enough together to both survive
    // the debounce, or a fresh setInstrument() landing while an older
    // edit's export is still in flight — and overwriting sfzPlayer2 with
    // outdated data. Only the *disk I/O* crosses threads; the counter
    // itself is written/read only on the UI thread (the background job's
    // completion touches it only after hopping back via
    // MessageManager::callAsync below).
    const int myGen = ++engineSyncGeneration;

    // Cache-directory file, not a user-visible path — same convention as
    // other generated-preview files elsewhere in the codebase. Fixed name is
    // fine: only one multisampler instrument is being edited at a time, and
    // SfzPlayer::loadFile()'s pending-load handoff makes each call replace
    // whatever the previous one queued.
    const auto cacheFile = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                .getChildFile ("XIVA")
                                .getChildFile ("multisampler_preview.sfz");
    cacheFile.getParentDirectory().createDirectory();

    SfzExporter::Options opts;   // absolute sample paths — this file's location is an implementation detail
    opts.omitLiveZoneParams = true;   // level/pan/tune/filter/EQ are applied live by the engine (pushLiveZoneParams)
    pushLiveZoneParams();

    // SafePointer, not a raw `this` — the sfzPlayer2/loadSoundFontAsync
    // calls below only happen after a genuine thread hop (fileLoadPool ->
    // MessageManager::callAsync), and this panel can be destroyed in the
    // meantime (tab switch, plugin teardown). The background lambda itself
    // never touches `this`/`processor` — exportToFile() is static and
    // takes everything it needs by value through its own arguments — so
    // only the message-thread continuation needs the guard.
    juce::Component::SafePointer<MultisamplerEditor> safeThis (this);

    processor.fileLoadPool.addJob (
        [safeThis, myGen, cacheFile, opts, isFreshLoad, snapshot = instrument]
        {
            if (! SfzExporter::exportToFile (snapshot, cacheFile, opts))
                return;   // nothing to load — same as the old synchronous early-return

            juce::MessageManager::callAsync ([safeThis, myGen, cacheFile, isFreshLoad]
            {
                if (safeThis == nullptr)
                    return;   // panel destroyed while the export was in flight
                if (myGen != safeThis->engineSyncGeneration)
                    return;   // superseded by a newer edit/load before this one finished

                // UI thread only; SfzPlayer posts the load atomically and swaps at
                // the next audio block boundary (see SfzPlayer.h threading comment) —
                // no audio-thread file access happens here or inside loadFile() itself.
                safeThis->processor.sfzPlayer2.loadFile (cacheFile, safeThis->processor.fileLoadPool);

                // The line above only updates sfzPlayer2 — the live sfizz/FluidSynth
                // engine — but sfzPlayer2.process() is never actually called; what
                // voicePool2 plays back is the pre-rendered slice data in
                // sliceManager2/sampleData2 (and, in turn, whatever the SFZ-PLAYER's
                // Slice/waveform view is showing), populated only by SoundFontLoader
                // via loadSoundFontAsync(..., SoundFontLoadTarget::SfzPlayer2). Without
                // re-running that here, every MULTISAMPLER edit reaches playback but
                // never the Slice view or the samples voicePool2 actually renders —
                // same gap SfzPlayerDropdownPanel::writeSfzZoneChange's identical
                // comment describes for the ZONES editor, fixed there the same way.
                //
                // Only mark this a "zone edit" rebuild (preserve each slice's
                // XIVA-only fields — custom ADSR, per-slice EQ/filter, chromatic
                // channel, mute group, etc. — across the rebuild) when it genuinely is
                // one, i.e. the debounced-timer path following a real in-place edit.
                // setInstrument()'s immediate isFreshLoad=true call is a wholesale
                // model swap (import/New/discard) and must behave like any other fresh
                // file load: wipe every slice clean rather than carrying over
                // per-slice customisation that belonged to whatever was loaded before.
                // See zoneBuilderReloadPending's declaration in PluginProcessor.h and
                // writeSfzZoneChange's identical distinction for the ZONES editor.
                if (! isFreshLoad)
                    safeThis->processor.zoneBuilderReloadPending.store (true, std::memory_order_release);
                safeThis->processor.loadSoundFontAsync (cacheFile, SoundFontLoadTarget::SfzPlayer2);
            });
        });
}

// ── Inspector ────────────────────────────────────────────────────────────

int MultisamplerEditor::getSelectedZoneIndex() const noexcept
{
    if (inspectedZoneId == juce::Uuid::null())
        return -1;
    for (size_t i = 0; i < instrument.zones.size(); ++i)
        if (instrument.zones[i].id == inspectedZoneId)
            return (int) i;
    return -1;
}

int MultisamplerEditor::getHoveredZoneIndex() const noexcept
{
    if (hoveredZoneId == juce::Uuid::null())
        return -1;
    for (size_t i = 0; i < instrument.zones.size(); ++i)
        if (instrument.zones[i].id == hoveredZoneId)
            return (int) i;
    return -1;
}

int MultisamplerEditor::getSelectedZoneCount() const noexcept
{
    return (int) zoneMapView.getSelectedZoneIds().size();
}

void MultisamplerEditor::refreshInspectorFromSelection()
{
    const auto& selected = zoneMapView.getSelectedZoneIds();

    // A lone selected zone is trivially its own top layer. With 2+
    // selected, auto-elect the one sitting highest in z-order (drawn on
    // top) instead of leaving inspectedZoneId null and falling back to a
    // dead-end "multiple selected" state — see
    // ZoneMapView::topmostZoneAmong()'s doc comment.
    juce::Uuid showId;
    if (selected.size() == 1)
        showId = selected.front();
    else if (selected.size() >= 2)
        showId = zoneMapView.topmostZoneAmong (selected);

    const SampleZone* zone = (showId != juce::Uuid::null()) ? instrument.findZone (showId) : nullptr;

    inspectedZoneId = (zone != nullptr) ? zone->id : juce::Uuid::null();

    refreshEditLayerCombo();

    // zoneLcd is now the sole display AND the sole edit surface for this
    // data (see MultisamplerZoneLcd.h) — it renders its own "NO ZONE
    // SELECTED" / full-field-readout states directly from
    // setZoneForDisplay()/clearZone(), so there is no separate text to
    // build here any more.
    refreshZoneLcdDisplay();

    // PluginEditor reads getSelectedZoneIndex()/getSelectedZoneCount()/
    // getInstrument() right after this fires to keep sliceLcd's and
    // multisamplerWaveformLcd's waveform displays in sync — see this
    // method's declaration comment and syncMultisamplerDisplay().
    if (onZoneSelectionOrEditChanged) onZoneSelectionOrEditChanged();
}

void MultisamplerEditor::refreshEditLayerCombo()
{
    editLayerStackIds.clear();
    editLayerCombo.clear (juce::dontSendNotification);

    int inspectedIdx = -1;
    if (inspectedZoneId != juce::Uuid::null())
        for (size_t i = 0; i < instrument.zones.size(); ++i)
            if (instrument.zones[i].id == inspectedZoneId) { inspectedIdx = (int) i; break; }

    if (inspectedIdx < 0)
    {
        editLayerCombo.setEnabled (false);
        return;
    }

    // Same pairwise key/velocity-overlap definition ZoneMapView's overlap
    // hatching and showZoneContextMenu()'s "Edit Layer" submenu are built
    // on, scoped here to just the currently inspected zone's stack (this
    // control has no click position of its own to test against).
    std::vector<size_t> stackIdx { (size_t) inspectedIdx };
    for (const auto& pair : instrument.findOverlappingPairs())
    {
        if (pair.first == (size_t) inspectedIdx)       stackIdx.push_back (pair.second);
        else if (pair.second == (size_t) inspectedIdx) stackIdx.push_back (pair.first);
    }

    if (stackIdx.size() < 2)
    {
        editLayerCombo.setEnabled (false);
        return;
    }

    std::sort (stackIdx.begin(), stackIdx.end());
    stackIdx.erase (std::unique (stackIdx.begin(), stackIdx.end()), stackIdx.end());

    editLayerCombo.setEnabled (true);
    int itemId = 1;
    int selectId = 1;
    for (auto idx : stackIdx)
    {
        const auto& z = instrument.zones[idx];
        // Numbered by list position so it matches the "ZONE n" in the zone panel header.
        const juce::String label = "Zone " + juce::String ((int) idx + 1) + "  "
            + z.displayName()
            + "  [" + UIHelpers::midiNoteToName (z.lowKey) + "-" + UIHelpers::midiNoteToName (z.highKey)
            + ", v" + juce::String (z.lowVelocity) + "-" + juce::String (z.highVelocity) + "]";
        editLayerCombo.addItem (label, itemId);
        editLayerStackIds.push_back (z.id);
        if (z.id == inspectedZoneId) selectId = itemId;
        ++itemId;
    }
    editLayerCombo.setSelectedId (selectId, juce::dontSendNotification);
}

void MultisamplerEditor::ensureTotalFrames (SampleZone& z)
{
    if (z.totalFramesHint != 0) return;
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> rd (z.sampleFile.existsAsFile() ? fm.createReaderFor (z.sampleFile) : nullptr);
    z.totalFramesHint = rd != nullptr ? (int64_t) rd->lengthInSamples : -1;
}

void MultisamplerEditor::refreshZoneLcdDisplay()
{
    const auto& selectedIds = zoneMapView.getSelectedZoneIds();

    // Hover takes priority over selection — same convention this used to
    // follow indirectly via PluginEditor::syncMultisamplerDisplay's
    // getHoveredZoneIndex()-before-getSelectedZoneIndex() fallback chain,
    // now resolved directly here since this panel already owns both
    // hoveredZoneId and the selection (zoneMapView.getSelectedZoneIds()).
    const bool isPreview = hoveredZoneId != juce::Uuid::null();
    juce::Uuid showId = hoveredZoneId;

    if (! isPreview)
    {
        if (selectedIds.size() == 1)
        {
            showId = selectedIds.front();
        }
        else if (selectedIds.size() >= 2)
        {
            // Auto-elect the top-most (highest z-order, i.e. drawn-on-top)
            // zone among the selection for editing, rather than the old
            // "MULTIPLE ZONES SELECTED" dead end — matches ZoneMapView's
            // own topmost-wins hit-testing convention (topmostZoneAt()/
            // zonesAt()), so the zone shown here is the same one a click
            // at the stack's location would have hit.
            showId = zoneMapView.topmostZoneAmong (selectedIds);
        }
        // else: selectedIds.empty() — showId stays juce::Uuid::null(),
        // falls through to the clearZone() branch below.
    }

    const SampleZone* zone = nullptr;
    int displayIndex = -1;
    if (showId != juce::Uuid::null())
    {
        for (size_t i = 0; i < instrument.zones.size(); ++i)
            if (instrument.zones[i].id == showId) { zone = &instrument.zones[i]; displayIndex = (int) i; break; }
    }

    if (zone == nullptr)
    {
        zoneLcd.clearZone();
        zoneLcd.setEditable (false);
        zoneTagLabel.setText ({}, juce::dontSendNotification);
        zoneBadgeLabel.setText ({}, juce::dontSendNotification);
        return;
    }

    ensureTotalFrames (instrument.zones[(size_t) displayIndex]);
    zoneLcd.setZoneForDisplay (zone, displayIndex, isPreview, /*isAuditioning*/ false);
    // Editable whenever the zone being shown is a genuine selection target
    // — the true single selection, or the auto-elected top layer of a
    // multi-selection — but never a hover preview (matches
    // MultisamplerZoneLcd::setEditable's doc comment contract).
    zoneLcd.setEditable (! isPreview && ! selectedIds.empty());

    // zoneTagLabel/zoneBadgeLabel mirror exactly what zoneLcd's own title
    // row used to draw internally — sourced from zoneLcd itself (rather
    // than re-deriving displayIndex/isPreview here) so there's a single
    // place (setZoneForDisplay's snapshot) that owns that formatting.
    zoneTagLabel.setText (zoneLcd.getZoneTitleText(), juce::dontSendNotification);

    const auto& theme = getTheme();
    if (zoneLcd.isShowingPreview())
    {
        zoneBadgeLabel.setText ("PREVIEW", juce::dontSendNotification);
        zoneBadgeLabel.setColour (juce::Label::textColourId, theme.accent.withAlpha (0.8f));
    }
    else if (zoneLcd.isShowingAuditioning())
    {
        zoneBadgeLabel.setText ("AUDITIONING", juce::dontSendNotification);
        zoneBadgeLabel.setColour (juce::Label::textColourId, theme.accent);
    }
    else
    {
        zoneBadgeLabel.setText ({}, juce::dontSendNotification);
    }
}

void MultisamplerEditor::applySliceControlBarFieldEdit (int zoneIndex, int field, float value)
{
    if (zoneIndex < 0 || zoneIndex >= (int) instrument.zones.size())
        return;
    auto& z = instrument.zones[(size_t) zoneIndex];

    switch (field)
    {
        case SliceControlBar::ZoneLoKey:   z.lowKey       = juce::jmin (z.highKey, juce::roundToInt (value)); break;
        case SliceControlBar::ZoneHiKey:   z.highKey      = juce::jmax (z.lowKey,  juce::roundToInt (value)); break;
        case SliceControlBar::ZoneRoot:    z.rootKey      = juce::roundToInt (value); break;
        case SliceControlBar::ZonePitch:   z.tuneCents    = value; break;
        case SliceControlBar::ZonePan:     z.pan          = value; break;
        case SliceControlBar::ZoneVolume:  z.gainDb       = juce::jlimit (-60.0f, 12.0f, value); break;
        // Attack/Decay/Sustain node drags on MultisamplerWaveformLcd's
        // envelope graph route here (see PluginEditor's onZoneParamEdited
        // wiring) but were previously missing from this switch, so they
        // fell through to `default: return;` and were silently discarded —
        // dragging those three nodes did nothing to the zone even though
        // dragging the Release node (below) worked, and the separate
        // MultisamplerZoneLcd numeric fields (applyZoneFieldEdit) already
        // handled all four correctly. This is the "ADSR nodes and knobs
        // don't sync" bug: only Release ever reached the model.
        case SliceControlBar::ZoneAttack:  z.attackSeconds  = juce::jmax (0.0f, value); break;
        case SliceControlBar::ZoneDecay:   z.decaySeconds   = juce::jmax (0.0f, value); break;
        case SliceControlBar::ZoneSustain: z.sustainLevel   = juce::jlimit (0.0f, 1.0f, value); break;
        case SliceControlBar::ZoneRelease: z.releaseSeconds = juce::jmax (0.0f, value); break;
        case SliceControlBar::ZoneLoop:
            z.loopMode = (value > 0.5f) ? LoopMode::loopContinuous : LoopMode::noLoop;

            // Root cause 2 fix (MULTISAMPLER): SfzExporter only writes
            // loop_start/loop_end when z.loopStart/z.loopEnd are already
            // set (see SfzExporter.cpp's appendRegion), so toggling LOOP on
            // with none set exported loop_mode=loop_continuous with no
            // points — unactionable by SoundFontLoader on reload. There's
            // no loop-point editor here for the user to set explicit
            // points, so auto-fill the whole sample the first time LOOP is
            // turned on. Never overwrites an already-set range.
            if ((z.loopMode == LoopMode::loopContinuous || z.loopMode == LoopMode::loopSustain)
                && (z.loopStart < 0 || z.loopEnd < 0))
            {
                juce::AudioFormatManager fm;
                fm.registerBasicFormats();
                std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (z.sampleFile));
                if (reader != nullptr && reader->lengthInSamples > 1)
                {
                    // Native loopEnd is exclusive (one-past-the-last frame,
                    // matching sampleEnd's [start, end) convention — see
                    // SampleZone.h) — the whole-file loop point is therefore
                    // lengthInSamples, not lengthInSamples - 1.
                    z.loopStart = 0;
                    z.loopEnd   = reader->lengthInSamples;
                }
            }
            break;
        case SliceControlBar::ZoneOneShot:
            // LoopMode is a single enum value, so this and ZoneLoop above
            // are mutually exclusive by construction — turning one on
            // silently supersedes the other already being on, with no
            // separate "clear the other flag" step needed (contrast
            // SliceLcdDisplay::mouseDown's Slicer-engine LOOP/1SH branches,
            // which really do need that extra step since Slice keeps LOOP
            // and one-shot as two independent bools).
            z.loopMode = (value > 0.5f) ? LoopMode::oneShot : LoopMode::noLoop;
            break;
        case SliceControlBar::ZoneReverse:
            z.reverse = value > 0.5f;
            break;
        case SliceControlBar::ZoneLoopStart:
        case SliceControlBar::ZoneLoopEnd:
        {
            // Frame positions in the file's own sample space (dragged on the waveform).
            const int64_t lo = juce::jmax ((int64_t) 0, z.sampleStart);
            int64_t hi = z.sampleEnd > 0 ? z.sampleEnd : 0;
            if (hi <= 0)
            {
                juce::AudioFormatManager fm;
                fm.registerBasicFormats();
                std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (z.sampleFile));
                hi = rd != nullptr ? (int64_t) rd->lengthInSamples : juce::jmax ((int64_t) z.loopEnd, (int64_t) value + 64);
            }
            const int64_t v  = (int64_t) std::llround (value);
            if (z.loopStart < 0) z.loopStart = lo;
            if (z.loopEnd   < 0) z.loopEnd   = hi;
            if (field == SliceControlBar::ZoneLoopStart)
                z.loopStart = juce::jlimit (lo, z.loopEnd - 64, v);
            else
                z.loopEnd = juce::jlimit (z.loopStart + 64, hi, v);
            break;
        }
        default: return;
    }

    dirty = true;
    zoneMapView.refresh();
    drumPads.rebuild();
    scheduleEngineSync();
    if (onInstrumentChanged) onInstrumentChanged();
    refreshInspectorFromSelection();   // pushes the just-applied value back into SCB's own readout
}

void MultisamplerEditor::startAutoLoop()
{
    if (inspectedZoneId == juce::Uuid::null()) return;
    const SampleZone* zp = nullptr;
    for (auto& z : instrument.zones)
        if (z.id == inspectedZoneId) { zp = &z; break; }
    if (zp == nullptr || ! zp->sampleFile.existsAsFile()) return;

    const juce::Uuid zoneId = zp->id;
    const juce::File file   = zp->sampleFile;
    SampleZone tmp = *zp;                 // window bounds are read from a copy (loopWindowStart/End)
    ensureTotalFrames (tmp);
    const int64_t lo = tmp.loopWindowStart(), hi = tmp.loopWindowEnd();
    juce::Component::SafePointer<MultisamplerEditor> safe (this);

    juce::Thread::launch ([safe, zoneId, file, lo, hi]
    {
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (file));

        LoopFinder::Result res;
        double sr = 44100.0;
        juce::String problem;
        if (rd == nullptr)                               problem = "Could not read the sample file.";
        else if (hi - lo > 16000000)                     problem = "Sample is too long for automatic loop detection.";
        else
        {
            sr = rd->sampleRate;
            const int n = (int) juce::jmax<int64_t> (0, juce::jmin<int64_t> (hi, rd->lengthInSamples) - lo);
            juce::AudioBuffer<float> buf ((int) juce::jmin<unsigned int> (2u, rd->numChannels), n);
            if (n > 0) rd->read (&buf, 0, n, lo, true, true);
            res = LoopFinder::find (buf);
            if (! res.found) problem = "No clean loop found in this sample (it changes too much over time).";
        }

        juce::MessageManager::callAsync ([safe, zoneId, res, lo, sr, problem]
        {
            if (safe == nullptr) return;
            if (problem.isNotEmpty())
            {
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "Auto loop", problem);
                return;
            }
            for (auto& z : safe->instrument.zones)
            {
                if (z.id != zoneId) continue;
                z.loopStart = lo + res.start;
                z.loopEnd   = lo + res.end;
                if (z.loopMode != LoopMode::loopContinuous && z.loopMode != LoopMode::loopSustain)
                    z.loopMode = LoopMode::loopContinuous;
                if (z.loopCrossfade < 0.005f)
                    z.loopCrossfade = 0.010f;     // 10 ms equal-power crossfade hides any remaining mismatch
                break;
            }
            juce::ignoreUnused (sr);
            safe->dirty = true;
            safe->zoneMapView.refresh();
            safe->scheduleEngineSync();
            if (safe->onInstrumentChanged) safe->onInstrumentChanged();
            safe->refreshZoneLcdDisplay();
        });
    });
}

void MultisamplerEditor::applyZoneFieldEdit (MultisamplerZoneField field, float value, bool isCommit)
{
    if (field == MultisamplerZoneField::loopAuto)
    {
        if (value > 0.5f && isCommit) startAutoLoop();
        return;
    }

    // Resolved by id, not index — see this method's declaration comment.
    // The only zone this can ever be editing is whatever refreshZoneLcdDisplay()
    // most recently called zoneLcd.setEditable(true) for — the true single
    // selection, or the auto-elected top layer when 2+ zones are selected
    // (see topmostZoneAmong()) — and inspectedZoneId tracks exactly that zone.
    if (inspectedZoneId == juce::Uuid::null())
        return;

    SampleZone* zonePtr = nullptr;
    for (auto& z : instrument.zones)
        if (z.id == inspectedZoneId) { zonePtr = &z; break; }
    if (zonePtr == nullptr)
        return;

    // With 2+ zones selected, edit them all (the panel shows the top layer, but silently
    // changing only that one was confusing). Key-range fields stay per-zone: giving several
    // zones the same low/high/root key would collapse their mapping.
    std::vector<SampleZone*> targets { zonePtr };
    const bool perZoneOnly = field == MultisamplerZoneField::lowKey
                          || field == MultisamplerZoneField::highKey
                          || field == MultisamplerZoneField::rootKey;
    const auto& sel = zoneMapView.getSelectedZoneIds();
    if (! perZoneOnly && sel.size() >= 2
        && std::find (sel.begin(), sel.end(), inspectedZoneId) != sel.end())
    {
        targets.clear();
        for (auto& zz : instrument.zones)
            if (std::find (sel.begin(), sel.end(), zz.id) != sel.end())
                targets.push_back (&zz);
    }

    for (SampleZone* targetZone : targets)
    {
    auto& z = *targetZone;

    switch (field)
    {
        case MultisamplerZoneField::lowKey:
            z.lowKey  = juce::jmin (z.highKey, juce::jlimit (0, 127, juce::roundToInt (value)));
            break;
        case MultisamplerZoneField::highKey:
            z.highKey = juce::jmax (z.lowKey,  juce::jlimit (0, 127, juce::roundToInt (value)));
            break;
        case MultisamplerZoneField::rootKey:
            z.rootKey = juce::jlimit (0, 127, juce::roundToInt (value));
            break;
        case MultisamplerZoneField::group:
            // GROUP/OFF BY controls removed from the UI entirely — see
            // MultisamplerZoneLcd.cpp's layoutRow comment. group/offBy were
            // never wired to real choke behaviour in VoicePool (confirmed:
            // SoundFontLoader never reads them when building playback
            // slices), so this was a knob that could drift to arbitrary
            // values (no upper clamp existed) and audibly do nothing.
            // The enum slot is deliberately left in place, not deleted --
            // removing it would renumber every later field's MIDI Learn
            // slot index (kMidiLearnNumSlots is derived from this enum's
            // integer values) and silently remap any user's existing
            // learned CCs to the wrong control. Left as a no-op instead:
            // MIDI Learn can still "arm" this slot, but nothing happens on
            // incoming CC, matching there being no visible control to
            // reflect a change anyway. z.group itself is untouched here so
            // any value read from an externally-authored SFZ file (via
            // SfzImporter) still round-trips correctly on export.
            break;
        case MultisamplerZoneField::tune:
            // Matches SampleZone::tuneCents' own documented range.
            z.tuneCents = juce::jlimit (-1200.0f, 1200.0f, value);
            break;
        case MultisamplerZoneField::pan:
            // Matches SampleZone::pan's own documented range.
            z.pan = juce::jlimit (-1.0f, 1.0f, value);
            break;
        case MultisamplerZoneField::gain:
            z.gainDb = juce::jlimit (-60.0f, 12.0f, value);
            break;
        case MultisamplerZoneField::attack:
            z.attackSeconds = juce::jmax (0.0f, value);
            break;
        case MultisamplerZoneField::decay:
            z.decaySeconds = juce::jmax (0.0f, value);
            break;
        case MultisamplerZoneField::sustain:
            // Matches SampleZone::sustainLevel's own documented 0..1 range.
            z.sustainLevel = juce::jlimit (0.0f, 1.0f, value);
            break;
        case MultisamplerZoneField::release:
            z.releaseSeconds = juce::jmax (0.0f, value);
            break;
        case MultisamplerZoneField::cutoff:
            z.filterCutoffHz = juce::jlimit (20.0f, 20000.0f, value);
            break;
        case MultisamplerZoneField::resonance:
            // Matches SampleZone::filterResonance's own documented 0..1 range.
            z.filterResonance = juce::jlimit (0.0f, 1.0f, value);
            break;
        case MultisamplerZoneField::eq1Freq:
            // Matches SampleZone::eq1Freq's own documented range.
            z.eq1Freq = juce::jlimit (20.0f, 1000.0f, value);
            break;
        case MultisamplerZoneField::eq1Gain:
            z.eq1Gain = juce::jlimit (-12.0f, 12.0f, value);
            break;
        case MultisamplerZoneField::eq1Bw:
            z.eq1Bw = juce::jlimit (0.1f, 4.0f, value);
            break;
        case MultisamplerZoneField::eq2Freq:
            // Matches SampleZone::eq2Freq's own documented range.
            z.eq2Freq = juce::jlimit (100.0f, 10000.0f, value);
            break;
        case MultisamplerZoneField::eq2Gain:
            z.eq2Gain = juce::jlimit (-12.0f, 12.0f, value);
            break;
        case MultisamplerZoneField::eq2Bw:
            z.eq2Bw = juce::jlimit (0.1f, 4.0f, value);
            break;
        case MultisamplerZoneField::eq3Freq:
            // Matches SampleZone::eq3Freq's own documented range.
            z.eq3Freq = juce::jlimit (1000.0f, 20000.0f, value);
            break;
        case MultisamplerZoneField::eq3Gain:
            z.eq3Gain = juce::jlimit (-12.0f, 12.0f, value);
            break;
        case MultisamplerZoneField::eq3Bw:
            z.eq3Bw = juce::jlimit (0.1f, 4.0f, value);
            break;
        case MultisamplerZoneField::outputBus:
            // 0 = Main, 1-15 = Aux — matches SampleZone::outputBus's own
            // documented range and SfzDrumKitBusApplier/
            // autoAssignOutputBuses()'s clamping below.
            z.outputBus = juce::jlimit (0, 15, juce::roundToInt (value));
            break;
        case MultisamplerZoneField::showInMixer:
            // Manual mixer-pin override — see SampleZone::showInMixer's doc
            // comment. Independent of outputBus: turning this off never
            // hides a zone that's routed off Main (performEngineSync()'s
            // export/reimport ORs it back in via PluginProcessor's
            // PendingZonePin handling).
            z.showInMixer = value > 0.5f;
            break;
        case MultisamplerZoneField::envelopeOn:
            z.envelopeOn = value > 0.5f;
            break;
        case MultisamplerZoneField::loopOnly:
            z.loopOnly = value > 0.5f;
            break;
        case MultisamplerZoneField::reverse:
            z.reverse = value > 0.5f;
            break;
        case MultisamplerZoneField::loopPingPong:
            z.loopPingPong = value > 0.5f;
            break;
        case MultisamplerZoneField::loopStartPos:
        case MultisamplerZoneField::loopEndPos:
        {
            ensureTotalFrames (z);
            const int64_t lo = z.loopWindowStart(), hi = z.loopWindowEnd();
            const int64_t frame = lo + (int64_t) std::llround ((double) juce::jlimit (0.0f, 100.0f, value) * 0.01 * (double) (hi - lo));
            if (z.loopStart < 0) z.loopStart = lo;
            if (z.loopEnd   < 0) z.loopEnd   = hi;
            if (field == MultisamplerZoneField::loopStartPos)
                z.loopStart = juce::jlimit (lo, juce::jmax (lo, z.loopEnd - 64), frame);
            else
                z.loopEnd = juce::jlimit (juce::jmin (hi, z.loopStart + 64), hi, frame);
            break;
        }
        case MultisamplerZoneField::loopXfade:
            z.loopCrossfade = juce::jlimit (0.0f, 0.5f, value);
            break;
        case MultisamplerZoneField::loopEnabled:
            // 0 off, 1 one-shot, 2 loop, 3 sustain loop (matches the LoopMode enum order).
            z.loopMode = (LoopMode) juce::jlimit (0, 3, juce::roundToInt (value));

            // Root cause 2 fix (MULTISAMPLER), same as
            // applySliceControlBarFieldEdit's identical branch above — see
            // that comment for the full explanation. Kept in both places
            // rather than factored out since the two callers resolve the
            // target zone through different keys (id here, index there).
            if ((z.loopMode == LoopMode::loopContinuous || z.loopMode == LoopMode::loopSustain)
                && (z.loopStart < 0 || z.loopEnd < 0))
            {
                juce::AudioFormatManager fm;
                fm.registerBasicFormats();
                std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (z.sampleFile));
                if (reader != nullptr && reader->lengthInSamples > 1)
                {
                    z.loopStart = 0;
                    z.loopEnd   = reader->lengthInSamples;
                }
            }
            break;
        case MultisamplerZoneField::lowVelocity:
            z.lowVelocity  = juce::jmin (z.highVelocity, juce::jlimit (1, 127, juce::roundToInt (value)));
            break;
        case MultisamplerZoneField::highVelocity:
            z.highVelocity = juce::jmax (z.lowVelocity,  juce::jlimit (1, 127, juce::roundToInt (value)));
            break;
        case MultisamplerZoneField::loopAuto:
            break;   // handled at the top of this function
        case MultisamplerZoneField::kCount:
            break;   // sentinel, never a real field — see its doc comment
    }
    }   // end for (targets)

    // Live-drag frames (isCommit == false) update the model so the zone map
    // and LCD repaint with the live value, matching MultisamplerZoneLcd::
    // applyDrag's own doc comment ("the next setZoneForDisplay() call...
    // overwrites [the live snapshot] with the true value, so there's no
    // lasting drift") — but must NOT mark a dirty engine-sync cycle for
    // every intermediate frame. Same live-vs-commit split ZoneMapView's own
    // onZoneEditing/onZoneEditCommitted pair already uses.
    dirty = true;
    zoneMapView.refresh();
    drumPads.rebuild();
    if (isLiveZoneField (field))
    {
        // Real-time path: no re-render. Every frame (drag or commit) goes straight to the playing voices.
        pushLiveZoneParams();
        if (isCommit && onInstrumentChanged) onInstrumentChanged();
    }
    else if (isCommit)
    {
        scheduleEngineSync();
        if (onInstrumentChanged) onInstrumentChanged();
    }

    refreshZoneLcdDisplay();
    if (onZoneSelectionOrEditChanged) onZoneSelectionOrEditChanged();
}

// ── Drum-kit mode / DRUM PADS view ──────────────────────────────────────

void MultisamplerEditor::updateViewToggle()
{
    viewToggle.setVisible (true);
    viewToggle.setButtonText (! instrument.drumKit ? "AS KIT" : (padsShown ? "ZONES" : "PADS"));
    viewToggle.setTooltip (! instrument.drumKit ? "Treat this instrument as a drum kit (128-pad view)"
                                                 : "Switch between the pad view and the zone map");
}

void MultisamplerEditor::setKitMode (bool enabled, bool userInitiated)
{
    if (instrument.drumKit != enabled)
    {
        instrument.drumKit = enabled;
        if (userInitiated)
        {
            dirty = true;                       // the flag is saved with the instrument
            if (onInstrumentChanged) onInstrumentChanged();
        }
    }
    applyKitView (true);
}

void MultisamplerEditor::applyKitView (bool selectBank)
{
    if (instrument.drumKit)
    {
        if (selectBank) drumPads.rebuildAndSelectBank();
        else            drumPads.rebuild();
        showPads (true);
    }
    else
    {
        drumPads.rebuild();
        showPads (false);
    }
}

void MultisamplerEditor::showPads (bool show)
{
    padsShown = show && instrument.drumKit;
    if (! padsShown)
        drumPads.releaseHeldNote();
    zoneMapView.setVisible (! padsShown);
    drumPads.setVisible (padsShown);

    if (padsShown)
    {
        drumPads.rebuild();
        // Coming back from ZONES with one zone selected: show it on the pads.
        const auto& ids = zoneMapView.getSelectedZoneIds();
        if (ids.size() == 1)
            if (auto* z = instrument.findZone (ids.front()))
                if (! z->keyInRange (drumPads.getSelectedNote()))
                    drumPads.setSelectedNote (z->rootKey);
    }
    updateViewToggle();
    resized();
}

void MultisamplerEditor::commitPadEdit()
{
    dirty = true;
    zoneMapView.refresh();
    drumPads.rebuild();
    refreshInspectorFromSelection();
    scheduleEngineSync();
    if (onInstrumentChanged) onInstrumentChanged();
    refreshZoneLcdDisplay();
    repaint();
}

void MultisamplerEditor::showDrumPadContextMenu (int note, juce::Point<int> screenPosition)
{
    if (note < 0 || note > 127) return;

    // Every zone covering the note, enabled or not (a muted zone's pad is
    // empty, so it has to stay reachable here to be un-muted).
    std::vector<juce::Uuid> covering;
    juce::Uuid primaryId;
    const auto& pad = drumPads.getPad (note);
    if (pad.zoneIndex >= 0 && pad.zoneIndex < (int) instrument.zones.size())
        primaryId = instrument.zones[(size_t) pad.zoneIndex].id;
    for (const auto& z : instrument.zones)
        if (z.enabled && z.keyInRange (note))
            covering.push_back (z.id);
    if (primaryId == juce::Uuid::null())
        for (const auto& z : instrument.zones)
            if (! z.enabled && z.keyInRange (note)) { primaryId = z.id; break; }

    const auto* primary = instrument.findZone (primaryId);

    static const struct { const char* name; juce::uint32 argb; } kPal[] = {
        { "Cyan", 0xFF00C8FF }, { "Green", 0xFF00FF87 }, { "Yellow", 0xFFFFE800 }, { "Orange", 0xFFFF6B00 },
        { "Red", 0xFFFF2D55 }, { "Pink", 0xFFFF2D9A }, { "Violet", 0xFFB44FFF }, { "Blue", 0xFF4A80FF },
        { "Sky", 0xFF00BFFF }, { "Mint", 0xFF00FFD0 }, { "Lime", 0xFFA8FF3E }, { "Gold", 0xFFFFD700 },
        { "Coral", 0xFFFF7F50 }, { "Magenta", 0xFFFF00FF }, { "White", 0xFFE8E8E8 }, { "Silver", 0xFF888888 } };

    juce::PopupMenu menu;
    static const char* nn[] = { "C","C#","D","D#","E","F","F#","G","G#","A","A#","B" };
    const juce::String noteLabel = juce::String (nn[note % 12]) + juce::String (note / 12 - 2);
    const juce::String zoneName = primary != nullptr
        ? primary->displayName()
        : juce::String();
    menu.addSectionHeader ("PAD " + noteLabel + " (" + juce::String (note) + ")" + (zoneName.isNotEmpty() ? "  -  " + zoneName : juce::String()));

    if (primary != nullptr)
    {
        // Same gate as the zone panel's OUT cell: standalone has no Aux outputs to honour this.
        if (processor.wrapperType != juce::AudioProcessor::wrapperType_Standalone)
        {
            juce::PopupMenu busMenu;
            for (int bus = 0; bus <= 15; ++bus)
                busMenu.addItem (100 + bus, bus == 0 ? "Main" : "Aux " + juce::String (bus), true, primary->outputBus == bus);
            menu.addSubMenu ("Output bus", busMenu);
        }

        juce::PopupMenu colMenu;
        colMenu.addItem (299, "Auto colour", true, ! primary->hasCustomColour);
        for (int ci = 0; ci < 16; ++ci)
            colMenu.addColouredItem (200 + ci, kPal[ci].name, juce::Colour (kPal[ci].argb), true,
                                     primary->hasCustomColour && primary->customColourArgb == kPal[ci].argb);
        menu.addSubMenu ("Colour", colMenu);

        menu.addItem (2, primary->enabled ? "Mute zone" : "Unmute zone");
        menu.addSeparator();
        menu.addItem (6, "Rename zone...");
        menu.addItem (3, "Delete zone \"" + zoneName + "\"");
        if (covering.size() > 1)
            menu.addItem (4, "Delete all " + juce::String ((int) covering.size()) + " layers on this pad");
        menu.addSeparator();
    }
    menu.addItem (1, "Open in ZONES");
    menu.addItem (5, "Treat as normal instrument (leave kit mode)");

    auto* topLvl = getTopLevelComponent();
    const float ms = XivaLookAndFeel::getMenuScale();
    menu.showMenuAsync (juce::PopupMenu::Options()
                            .withTargetScreenArea ({ screenPosition.x, screenPosition.y, 1, 1 })
                            .withParentComponent (topLvl)
                            .withStandardItemHeight ((int) (24 * ms)),
        [this, primaryId, covering, note] (int result)
        {
            if (result == 0) return;
            if (result == 1)
            {
                if (auto* z = instrument.findZone (primaryId))
                    zoneMapView.setSelectedZoneIds ({ z->id });
                showPads (false);
                refreshInspectorFromSelection();
                return;
            }
            if (result == 5) { setKitMode (false, true); return; }
            if (result == 6) { promptRenameZone (primaryId); return; }

            auto* z = instrument.findZone (primaryId);
            if (z == nullptr) return;

            if (result >= 100 && result <= 115)       z->outputBus = result - 100;
            else if (result == 299)                    z->hasCustomColour = false;
            else if (result >= 200 && result < 216)
            {
                static const juce::uint32 argb[] = {
                    0xFF00C8FF,0xFF00FF87,0xFFFFE800,0xFFFF6B00,0xFFFF2D55,0xFFFF2D9A,0xFFB44FFF,0xFF4A80FF,
                    0xFF00BFFF,0xFF00FFD0,0xFFA8FF3E,0xFFFFD700,0xFFFF7F50,0xFFFF00FF,0xFFE8E8E8,0xFF888888 };
                z->hasCustomColour = true;
                z->customColourArgb = argb[result - 200];
            }
            else if (result == 2)                      z->enabled = ! z->enabled;
            else if (result == 3 || result == 4)
            {
                const auto ids = (result == 4) ? covering : std::vector<juce::Uuid> { primaryId };
                for (const auto& id : ids) instrument.removeZone (id);
                zoneMapView.setSelectedZoneIds ({});
                drumPads.setSelectedNote (note);
            }
            else return;

            if (result < 3 || result >= 100)  // keep selection on the edited zone when it still exists
                if (instrument.findZone (primaryId))
                    zoneMapView.setSelectedZoneIds ({ primaryId });
            commitPadEdit();
        });
}

// =============================================================================
// MIDI Learn (Multisampler) — showMidiLearnMenu / pollMidiLearnCc /
// applyMidiLearnCc / getLiveFieldValue
// =============================================================================

void MultisamplerEditor::showMidiLearnMenu (MultisamplerZoneField field, juce::Point<int> screenPos)
{
    const int slot   = midiLearnSlotFor (field);
    const bool mapped = processor.midiLearn.isMapped (slot);
    const bool armed  = processor.midiLearn.getArmedSlot() == slot;

    juce::PopupMenu menu;
    // "Learn MIDI CC" is hidden while this exact field is already armed —
    // reopening the menu and picking it again was previously the only
    // same-menu affordance offered, which just re-armed the same slot to no
    // effect and didn't read as a way out. "Cancel Learn" in its place is
    // the discoverable, explicit way to back out, instead of relying on the
    // Esc shortcut (see XivaEditor::keyPressed) that nothing in either
    // menu ever mentioned.
    if (armed)
        menu.addItem (3, "Cancel Learn");
    else
        menu.addItem (1, "Learn MIDI CC");
    if (mapped)
        menu.addItem (2, "Clear (" + processor.midiLearn.getLabelText (slot) + ")");

    // "Open MIDI Learn Dialog..." — same entry SliceControlBar's version of
    // this menu offers. The dialog already lists every mapped field
    // plugin-wide, including Multisampler zone fields (see gSlotParamNames
    // in MidiLearnDialog.cpp, which has an entry for every
    // MultisamplerZoneField slot), so this isn't adding a Multisampler-
    // specific view — it's just parity with the Slicer's menu, on the same
    // "M" keyboard-shortcut path (see XivaEditor::keyPressed).
    menu.addSeparator();
    menu.addItem (1000, "Open MIDI Learn Dialog...");

    auto* topLvl = getTopLevelComponent();
    const float ms = XivaLookAndFeel::getMenuScale();
    menu.showMenuAsync (
        juce::PopupMenu::Options()
            .withTargetScreenArea (juce::Rectangle<int> (screenPos.x, screenPos.y, 1, 1))
            .withParentComponent (topLvl)
            .withStandardItemHeight ((int) (24 * ms)),
        [this, slot] (int result)
        {
            if (result == 1)      { processor.midiLearn.armLearn (slot);      zoneLcd.repaint(); }
            else if (result == 2) { processor.midiLearn.clearMapping (slot);  zoneLcd.repaint(); }
            else if (result == 3) { processor.midiLearn.cancelLearn();        zoneLcd.repaint(); }
            else if (result == 1000)
            {
                if (auto* editor = findParentComponentOfClass<XivaEditor>())
                    editor->keyPressed (juce::KeyPress ('M', juce::ModifierKeys(), 0));
            }
        });
}

void MultisamplerEditor::pollMidiLearnCc()
{
    // Cheap and unconditional so an armed->mapped transition or a manual
    // Clear (from showMidiLearnMenu above) shows up promptly even on a
    // tick where nothing else here changed — same reasoning SliceControlBar's
    // own always-on 30 Hz timer uses for its CC-label repaints.
    zoneLcd.repaint();

    for (int i = 0; i < (int) MultisamplerZoneField::kCount; ++i)
    {
        const auto field = static_cast<MultisamplerZoneField> (i);

        // Absolute: test-and-clear the dirty flag so a value that hasn't
        // changed since the last poll isn't reapplied every tick.
        const bool absDirty = processor.msMidiLearnAbsDirty[(size_t) i]
                                   .exchange (false, std::memory_order_relaxed);
        if (absDirty)
        {
            const float norm = processor.msMidiLearnAbsValue[(size_t) i]
                                    .load (std::memory_order_relaxed);
            applyMidiLearnCc (field, norm, /*isRelative=*/false);
        }

        // Relative: drain (exchange-to-zero) whatever delta accumulated
        // across every CC message since the last poll, so rapid encoder
        // turns between two 30 Hz ticks sum correctly instead of only the
        // last one landing.
        const float relDelta = processor.msMidiLearnRelDelta[(size_t) i]
                                    .exchange (0.0f, std::memory_order_relaxed);
        if (relDelta != 0.0f)
            applyMidiLearnCc (field, relDelta, /*isRelative=*/true);
    }
}

void MultisamplerEditor::pollTrimAuditionPlayhead()
{
    // See trimAuditionPlayheadPoller's doc comment in the header for why
    // this exists as its own out-of-line method rather than inline in
    // TrimAuditionPlayheadPoller::timerCallback() — that would need
    // XivaProcessor's complete type right there in the header, where it's
    // only forward-declared.
    if (zoneTrimOverlay)
    {
        zoneTrimOverlay->setPlayheadFrame (
            processor.trimAuditionPlayheadFrame.load (std::memory_order_relaxed));

        // MIDI-learned Start / End controls drive the trim markers while this window is open
        for (int m = 0; m < 2; ++m)
        {
            const int serial = processor.trimOverlayCcAbsSerial[m].load (std::memory_order_acquire);
            if (serial != lastTrimCcSerial[m])
            {
                lastTrimCcSerial[m] = serial;
                zoneTrimOverlay->setMarkerFromNorm (m == 1, processor.trimOverlayCcAbs[m].load (std::memory_order_relaxed));
            }
            const int steps = processor.trimOverlayCcRelSteps[m].exchange (0, std::memory_order_relaxed);
            if (steps != 0)
                zoneTrimOverlay->nudgeMarkerNorm (m == 1, (float) steps / 1000.0f / 512.0f);
        }
    }
}

void MultisamplerEditor::applyMidiLearnCc (MultisamplerZoneField field, float ccValue, bool isRelative)
{
    if (inspectedZoneId == juce::Uuid::null())
        return;   // nothing selected/editable — mirrors applyZoneFieldEdit's own guard

    if (field == MultisamplerZoneField::loopEnabled || field == MultisamplerZoneField::showInMixer
        || field == MultisamplerZoneField::envelopeOn || field == MultisamplerZoneField::loopOnly
        || field == MultisamplerZoneField::reverse
        || field == MultisamplerZoneField::loopPingPong)
    {
        // Toggle fields: absolute CC >= 0.5 sets on, < 0.5 sets off; a
        // relative encoder click of either polarity just flips the current
        // state — same "click = toggle" semantics zoneLcd::mouseDown uses
        // for a direct click on these two cells.
        const bool newState = isRelative ? ! (getLiveFieldValue (field) > 0.5f)
                                          : (ccValue > 0.5f);
        // LOOP is a 4-way mode now: a CC toggle switches between OFF and plain LOOP (index 2).
        const float on = (field == MultisamplerZoneField::loopEnabled) ? 2.0f : 1.0f;
        applyZoneFieldEdit (field, newState ? on : 0.0f, /*isCommit=*/true);
        return;
    }

    float nativeVal;
    if (isRelative)
    {
        // ccValue is a raw signed step count here (same convention
        // PluginProcessor::processMidi()'s other relative-encoder branches
        // decode via MidiLearnManager::processCc). Scale it by the same
        // per-field increment zoneLcd's own mouse-drag path uses per pixel,
        // off the single shared table (MultisamplerZoneLcd::
        // relCcSensitivityFor), so a knob feels the same size turning a
        // physical encoder as dragging it one pixel with the mouse.
        const float sens = MultisamplerZoneLcd::relCcSensitivityFor (field);
        nativeVal = getLiveFieldValue (field) + ccValue * sens;
    }
    else
    {
        nativeVal = MultisamplerZoneLcd::nativeFromNorm (field, ccValue);
    }

    // isCommit = true on every applied CC tick, not just gesture-end: a
    // continuous mouse drag has a clear mouseUp to distinguish live frames
    // from the final commit, but successive ticks from a physical encoder
    // have no equivalent "gesture end" signal. scheduleEngineSync()'s own
    // debounce (kEngineSyncDebounceMs) already collapses a rapid run of
    // these into a single actual engine sync once the encoder goes quiet —
    // same pattern PluginProcessor's relative-encoder path already relies
    // on for the Slicer/SFZ-Player side (see FieldSliceStart's relative
    // branch, which commits via handleCommand every buffer rather than
    // batching to a single deferred commit).
    applyZoneFieldEdit (field, nativeVal, /*isCommit=*/true);
}

float MultisamplerEditor::getLiveFieldValue (MultisamplerZoneField field) const
{
    if (inspectedZoneId == juce::Uuid::null())
        return 0.0f;

    const SampleZone* zonePtr = nullptr;
    for (auto& z : instrument.zones)
        if (z.id == inspectedZoneId) { zonePtr = &z; break; }
    if (zonePtr == nullptr)
        return 0.0f;

    const auto& z = *zonePtr;
    switch (field)
    {
        case MultisamplerZoneField::lowKey:      return (float) z.lowKey;
        case MultisamplerZoneField::highKey:     return (float) z.highKey;
        case MultisamplerZoneField::rootKey:     return (float) z.rootKey;
        case MultisamplerZoneField::tune:        return z.tuneCents;
        case MultisamplerZoneField::pan:         return z.pan;
        case MultisamplerZoneField::gain:        return z.gainDb;
        case MultisamplerZoneField::attack:      return z.attackSeconds;
        case MultisamplerZoneField::decay:       return z.decaySeconds;
        case MultisamplerZoneField::sustain:     return z.sustainLevel;
        case MultisamplerZoneField::release:     return z.releaseSeconds;
        case MultisamplerZoneField::loopEnabled: return (float) (int) z.loopMode;
        case MultisamplerZoneField::cutoff:      return z.filterCutoffHz;
        case MultisamplerZoneField::resonance:   return z.filterResonance;
        case MultisamplerZoneField::group:       return (float) z.group;
        case MultisamplerZoneField::outputBus:   return (float) z.outputBus;
        case MultisamplerZoneField::showInMixer: return z.showInMixer ? 1.0f : 0.0f;
        case MultisamplerZoneField::envelopeOn:  return z.envelopeOn ? 1.0f : 0.0f;
        case MultisamplerZoneField::loopOnly:    return z.loopOnly ? 1.0f : 0.0f;
        case MultisamplerZoneField::reverse:     return z.reverse ? 1.0f : 0.0f;
        case MultisamplerZoneField::loopPingPong: return z.loopPingPong ? 1.0f : 0.0f;
        case MultisamplerZoneField::loopXfade:   return z.loopCrossfade;
        case MultisamplerZoneField::loopStartPos:
        case MultisamplerZoneField::loopEndPos:
        {
            const double lo = (double) z.loopWindowStart(), span = juce::jmax (1.0, (double) z.loopWindowEnd() - lo);
            const double p = (field == MultisamplerZoneField::loopStartPos ? (double) z.loopStart : (double) z.loopEnd);
            return (float) juce::jlimit (0.0, 100.0, 100.0 * (p - lo) / span);
        }
        case MultisamplerZoneField::eq1Freq:     return z.eq1Freq;
        case MultisamplerZoneField::eq1Gain:     return z.eq1Gain;
        case MultisamplerZoneField::eq1Bw:       return z.eq1Bw;
        case MultisamplerZoneField::eq2Freq:     return z.eq2Freq;
        case MultisamplerZoneField::eq2Gain:     return z.eq2Gain;
        case MultisamplerZoneField::eq2Bw:       return z.eq2Bw;
        case MultisamplerZoneField::eq3Freq:     return z.eq3Freq;
        case MultisamplerZoneField::eq3Gain:     return z.eq3Gain;
        case MultisamplerZoneField::eq3Bw:       return z.eq3Bw;
        case MultisamplerZoneField::lowVelocity:  return (float) z.lowVelocity;
        case MultisamplerZoneField::highVelocity: return (float) z.highVelocity;
        case MultisamplerZoneField::loopAuto:     return 0.0f;
        case MultisamplerZoneField::kCount:      break;   // sentinel, never a real field
    }
    return 0.0f;
}

// Drum-kit auto-routing (PluginEditor::offerDrumKitAutoRouting). Assigns
// buses 1..15 round-robin, in top-to-bottom zones[] order, to the first
// `numZones` zones — writing straight to SampleZone::outputBus so the
// assignment round-trips through save/reload and performEngineSync() the
// same way a manual OUT-cell edit does.
//
// This used to be SfzDrumKitBusApplier, a self-deleting juce::Timer that
// polled processor.getUiSliceSnapshot2() and pushed CmdSetSliceParam
// commands once the async loadSoundFontAsync() load caught up — necessary
// back when the drum-kit prompt targeted sliceManager2 directly, since that
// engine only populates asynchronously. It's no longer needed: the prompt
// now fires from loadSfzIntoMultisampler()'s doImport lambda, strictly
// after multisamplerEditor.importFromFile() has already run SfzImporter
// synchronously and populated `instrument.zones` — so there's nothing left
// to wait on, and the old polling/command-queue indirection was itself the
// bug (it wrote the derived sliceManager2 copy, not SampleZone, so
// performEngineSync()'s next export/reimport silently wiped it — see this
// method's call site for the fuller history).
//
// `numZones` comes from SfzLayoutClassifier's independent parse of the same
// file (see offerDrumKitAutoRouting) rather than instrument.zones.size()
// directly, so this clamps defensively in case the two ever disagree.
void MultisamplerEditor::autoAssignOutputBuses (int numZones)
{
    const int n = juce::jmin (numZones, (int) instrument.zones.size());
    if (n <= 0)
        return;

    for (int i = 0; i < n; ++i)
    {
        // Bus 0 = Main is left alone; 1-15 round-robin. Wraps if there are
        // more than 15 zones — no UI currently exists to pick specific
        // buses per zone, so simple round-robin distribution is the
        // reasonable default (matches the old SfzDrumKitBusApplier's
        // identical choice).
        instrument.zones[(size_t) i].outputBus = 1 + (i % 15);
    }

    dirty = true;
    zoneMapView.refresh();
    drumPads.rebuild();
    scheduleEngineSync();
    if (onInstrumentChanged) onInstrumentChanged();
    refreshZoneLcdDisplay();
}
