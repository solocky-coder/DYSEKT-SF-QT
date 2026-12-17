#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "SharpCorners.h"
#include "FloatingTransportBar.h"
#include "TrackHeaderStrip.h"
#include "TrackInspector.h"
#include "XivaLookAndFeel.h"
#include "../bench/BenchColours.h"
#include "../sequencer/SequencerEngine.h"
#include "../sequencer/MidiClip.h"
#include "ToolIcons.h"
#include "ZoomableScrollBar.h"
#if XIVA_STANDALONE
 #include "../standalone/NetworkAudioProcessor.h"
#endif
#include <limits>
#include <algorithm>
#include <vector>
#include <utility>
#include <unordered_map>
#include <cmath>
#include <juce_audio_formats/juce_audio_formats.h>

//==============================================================================
//  ArrangeView  —  Cubase-style arrange window
//
//  Ruler:
//   Left-click / drag         → seek + scrub playhead
//   Alt + drag                → set loop in/out (L/R markers)
//   Right-click               → clear loop markers
//
//  Clip body:
//   Left-click                → select track
//   Drag                      → move clip (ghost preview, committed on mouseUp)
//   Drag right edge (8 px)    → resize clip length
//   Double-click              → open piano roll
//   Right-click               → context menu
//
//  Empty space:
//   Left-click                → deselect
//   Right-click               → track context menu
//
//  Keyboard:
//   Space                     → play / stop toggle
//   Home / Numpad 0           → rewind to bar 1
//   +/-                       → increase / decrease track height
//   Delete                    → clear selected clip contents
//
//  Scroll / zoom:
//   Ctrl + scroll             → horizontal zoom (centred on mouse)
//   Shift + scroll            → fast horizontal scroll
//   Scroll                    → horizontal scroll
//   Vertical scrollbar        → track rows scroll (when > screen height)
//
//  Auto-scroll:
//   Playhead auto-follows during playback (Cubase-style page scroll)
//==============================================================================
class ArrangeView : public juce::Component,
                    private juce::Timer,
                    private juce::ScrollBar::Listener
{
public:
    /** Clip-grid tool, selected via the clip right-click "Tool" submenu or the
     *  S/D/E/K/G shortcuts — same names/keys as PianoRollComponent::Tool, but
     *  operating on whole clips rather than notes:
     *   Select — default: click to select/move a clip, drag right edge to resize,
     *            click empty space to create a clip (unchanged pre-existing behaviour)
     *   Draw   — click empty space creates a clip; click an existing clip just selects it
     *   Erase  — click a clip deletes it
     *   Split  — click a clip cuts it into two clips at the click point
     *   Glue   — click a clip merges it with the next clip on the same track
     */
    enum class Tool { Select, Draw, Erase, Split, Glue };

    static constexpr int kTransportH   = 56;   // docked: no title strip any more, so just
                                                // top gutter (8) + content row (40) +
                                                // bottom gutter (8) - the row sits dead
                                                // centre, and the gutters keep child
                                                // controls and their expanded frames
                                                // inside the transport surface instead
                                                // of on the arranger boundary.
    static constexpr int kInspectorW   = 216;
    static constexpr int kStripW       = 196;
    static constexpr int kLeftW        = kInspectorW + kStripW;
    static constexpr int kRulerH       = 36;
    static constexpr int kMiniArrangerH = 72;
    static constexpr int kMiniArrangerCollapsedH = 24;
    static constexpr int kScrollH      = 10;
    static constexpr int kScrollW      = 10;
        static constexpr int kMinClipPx    = 6;
    static constexpr int kResizeZone   = 10;
    static constexpr int kDefaultTrackH = 72;
    static constexpr int kMinTrackH    = 28;
    static constexpr int kMaxTrackH    = 140;

    /** Owner wires this to open the piano roll for the given track + clip. */
    std::function<void(int trackIndex, int clipIndex)> onClipDoubleClicked;

#if XIVA_STANDALONE
    /** Owner (XivaEditor, standalone build only) wires this to the single
     *  NetworkAudioProcessor instance MainWindow already owns, so completed
     *  network recordings can be committed to the timeline. Never construct
     *  a second NetworkAudioProcessor to satisfy this — pass nullptr if none
     *  is available and the polling below just no-ops. */
    void setNetworkAudioProcessor (NetworkAudioProcessor* proc) noexcept { networkAudioProcessor = proc; }
#endif

    /** Fired whenever the selected track changes.
     *  @param type          Track type of the newly selected track.
     *  @param hasSelection  false when nothing is selected (deselect / empty view).
     *  @param isSfzInstrument  Only meaningful when type == SfPlayer && hasSelection;
     *                          true if the track is a real .sfz-file instrument track
     *                          rather than an SF2 preset track — see
     *                          SequencerTrack::isSfzInstrument. Lets listeners tell
     *                          the SFZ-PLAYER and SF2-PLAYER tabs apart.
     *  @param midiChannel1Based  Only meaningful when type == SfPlayer && hasSelection
     *                          && !isSfzInstrument (a genuine SF2 preset track): the
     *                          track's assigned MIDI channel, 1-based. -1 otherwise.
     *  @param presetBank / @param presetProgram  Same guard as midiChannel1Based.
     *                          The track's own SequencerTrackInfo::preset (bank/
     *                          program) — the actual authoritative preset<->track
     *                          link, set wherever the track's preset was originally
     *                          assigned (e.g. TrackInspector's PART dropdown via
     *                          addOrUpdateSfTrackOnChannel()). NOT the same as
     *                          Sf2ProgramGrid::getPresetChannels(), which only tracks
     *                          assignments made through the SF2-PLAYER panel's own
     *                          right-click menu and is a completely separate map —
     *                          a track assigned via the Arranger never appears there.
     *                          -1/-1 when not applicable. */
    std::function<void(TrackType type, bool hasSelection, bool isSfzInstrument,
                        int midiChannel1Based, int presetBank, int presetProgram)> onTrackTypeSelected;

    /** Fired whenever a track's mute (enabled) state changes via the
     *  track-header strip's M button, so the owner can mirror it onto
     *  whatever else tracks mute state for that track — e.g. the SF2
     *  internal mixer's per-channel mute badge. muted == true means the
     *  track was just disabled (i.e. the new enabled state is false). */
    std::function<void(int trackIndex, bool muted)> onTrackMutedForSync;

    /** Fired when the user requests renaming a track (owner decides how to edit it). */
    std::function<void(int trackIndex)> onTrackRenameRequested;

    /** Fired when an SFZ layer track is selected, to synchronize its key range with other panels. */
    std::function<void(int loKey, int hiKey)> onSfzLayerSelected;

    /** Selects the arranger track whose SfPlayer MIDI channel (0-based)
     *  matches, and scrolls/highlights it exactly as a direct click on the
     *  track header would. No-op if no such track exists. Called by the SF2
     *  internal mixer so clicking a channel strip there focuses the
     *  matching arranger track. */
    void selectTrackForSfChannel (int midiChannel0Based)
    {
        const int idx = engine.findSfTrackForChannel (midiChannel0Based);
        if (idx < 0) return;
        selectTrack (idx);
        trackStrip.setSelectedTrack (idx);
        repaint();
    }

    /** Select the SFZ layer track whose key range matches the requested zone. */
    void selectTrackForSfzZone (int loKey, int hiKey)
    {
        for (int i = 0; i < engine.getNumTracks(); ++i)
        {
            const auto info = engine.getTrackInfo (i);
            if (info.isSfzLayer && info.layerLoKey == loKey && info.layerHiKey == hiKey)
            {
                selectTrack (i);
                trackStrip.setSelectedTrack (i);
                repaint();
                return;
            }
        }
    }

    /** Re-fires onTrackTypeSelected for the currently selected track.
     *  Call this when opening the sequencer panel so the editor can
     *  apply the correct MIDI route mode for whatever track is already selected. */
    void notifyCurrentTrack()
    {
        if (juce::isPositiveAndBelow (selectedTrack, engine.getNumTracks()))
        {
            const auto selectedInfo = engine.getTrackInfo (selectedTrack);
            if (selectedInfo.isSfzLayer && onSfzLayerSelected)
                onSfzLayerSelected (selectedInfo.layerLoKey, selectedInfo.layerHiKey);
        }

        if (onTrackTypeSelected)
        {
            if (juce::isPositiveAndBelow (selectedTrack, engine.getNumTracks()))
            {
                const auto info = engine.getTrackInfo (selectedTrack);
                const bool isSf2Track = info.type == TrackType::SfPlayer && ! info.isSfzInstrument;
                const int ch1Based = (info.type == TrackType::SfPlayer
                                       && info.midiChannel >= 0 && info.midiChannel < 16)
                                    ? info.midiChannel + 1 : -1;
                onTrackTypeSelected (info.type, true, info.isSfzInstrument, ch1Based,
                                      isSf2Track ? info.preset.bank   : -1,
                                      isSf2Track ? info.preset.preset : -1);
            }
            else
                onTrackTypeSelected (TrackType::MainSlice, false, false, -1, -1, -1);
        }
    }

    //==========================================================================
    ArrangeView (SequencerEngine& seq, AbletonLink* link = nullptr)
        : engine (seq),
          transport (seq, link),
          trackStrip (seq),
          inspector (seq)
    {
        transport.setDocked (true);
        addAndMakeVisible (transport);
        addAndMakeVisible (inspector);
        inspector.setVisible (false);
        inspector.onNetworkTrackStructureChanged = [this] (int idx)
        {
            if (idx >= 0 && idx < engine.getNumTracks())
                selectTrack (idx);
            else
                selectTrack (-1);
            trackStrip.setSelectedTrack (idx);
            updateScrollRanges();
            repaint();
            trackStrip.repaint();
        };
        addAndMakeVisible (trackStrip);

        transport.onFloatRequested = [this] { showFloatingTransport(); };
        transport.onDockRequested  = [this] { dockTransport(); };
        transport.onMixerRequested    = [this] { if (onMixerRequested)   onMixerRequested(); };
        transport.onArrangerRequested = [this] { if (onArrangerRequested) onArrangerRequested(); };
        transport.onGlobalEqRequested = [this] { if (onGlobalEqRequested) onGlobalEqRequested(); };

        // ── Quantize buttons — same six resolutions/ids as the transport's
        // GRID combo, same radio-group approach as FloatingTransportBar's
        // own gridButtons (radioGroupId + clickingTogglesState(true), so
        // JUCE itself enforces exactly one active at a time — the earlier
        // "flip the matching one on by hand" version never turned the old
        // selection off, which is why multiple buttons could stay lit at
        // once). Each click still just forwards to transport.setSnapItemId(),
        // which stays the single source of truth for the actual snap value.
        {
            static constexpr int kQuantizeButtonRadioGroup = 9101;
            static const char* const kQuantizeLabels[kNumQuantizeOptions] =
                { "1/1", "1/2", "1/4", "1/8", "1/16", "1/32" };
            for (int i = 0; i < kNumQuantizeOptions; ++i)
            {
                auto& b = quantizeButtons[i];
                const int itemId = i + 1;
                b.setButtonText (kQuantizeLabels[i]);
                b.setTooltip ("Grid snap: " + juce::String (kQuantizeLabels[i]));
                b.setRadioGroupId (kQuantizeButtonRadioGroup, juce::dontSendNotification);
                b.setClickingTogglesState (true);
                // Same palette as the MIXER / ARRANGER / GLOBAL EQ and FLOAT / LINK
                // buttons (FloatingTransportBar::configureChrome).
                b.setColour (juce::TextButton::buttonColourId,   xiva::bench::Base::Elevated);
                b.setColour (juce::TextButton::buttonOnColourId, getTheme().accent);
                b.setColour (juce::TextButton::textColourOffId,  xiva::bench::Text::Secondary);
                b.setColour (juce::TextButton::textColourOnId,   xiva::bench::Base::White);
                b.getProperties().set ("flatFill", true);
                b.getProperties().set ("chip", true);
                b.onClick = [this, itemId] { transport.setSnapItemId (itemId); };
                addAndMakeVisible (b);
            }
            quantizeButtons[4].setToggleState (true, juce::dontSendNotification); // 1/16, matches transport's initial GRID selection
        }

        // ── Arranger command toolbar ───────────────────────────────────────
        // These buttons call the already-existing engine/tool operations.
        {
            static const char* const labels[kNumArrangeTools] =
                { "+ CLIP", "SELECT", "DRAW", "ERASE", "SPLIT", "GLUE", "LOCK", "INSPECTOR" };

            // Hover tooltips: what the button does, plus its key where it has one.
            static const char* const tips[kNumArrangeTools] =
            {
                "Add clip - new 4-beat clip at the playhead on the selected track",
                "Select tool (S) - click or drag to select clips",
                "Draw tool (D) - click empty space to create a clip",
                "Erase tool (E) - click a clip to delete it",
                "Split tool (K) - click a clip to cut it in two",
                "Glue tool (G) - click a clip to merge it with the next clip on the track",
                "Lock editing - blocks drawing, erasing, splitting and gluing; selecting still works",
                "Show or hide the track inspector (volume, pan, colour)"
            };

            for (int i = 0; i < kNumArrangeTools; ++i)
            {
                auto& b = arrangerButtons[i];
                b.setButtonText (labels[i]);
                b.setTooltip (tips[i]);
                b.setColour (juce::TextButton::buttonColourId, xiva::bench::Base::Elevated);
                b.setColour (juce::TextButton::buttonOnColourId, getTheme().accent);
                b.setColour (juce::TextButton::textColourOffId, xiva::bench::Text::Secondary);
                b.setColour (juce::TextButton::textColourOnId, xiva::bench::Base::White);
                b.getProperties().set ("flatFill", true);
                b.getProperties().set ("chip", true);
                addAndMakeVisible (b);
            }

            arrangerButtons[0].onClick = [this]
            {
                const int t = juce::isPositiveAndBelow (selectedTrack, engine.getNumTracks())
                            ? selectedTrack : 0;
                if (juce::isPositiveAndBelow (t, engine.getNumTracks()))
                {
                    const int64_t tick = snapTick (engine.getPlayheadTick());
                    const int idx = engine.addClip (t, tick, MidiClip::kPPQ * 4);
                    if (idx >= 0)
                        selectSingleClip (t, idx);
                }
                repaint();
            };

            arrangerButtons[1].onClick = [this] { setActiveTool (Tool::Select); };
            arrangerButtons[2].onClick = [this] { setActiveTool (Tool::Draw); };
            arrangerButtons[3].onClick = [this] { setActiveTool (Tool::Erase); };
            arrangerButtons[4].onClick = [this] { setActiveTool (Tool::Split); };
            arrangerButtons[5].onClick = [this] { setActiveTool (Tool::Glue); };
            arrangerButtons[6].onClick = [this]
            {
                editingLocked = ! editingLocked;
                arrangerButtons[6].setToggleState (editingLocked, juce::dontSendNotification);
                repaint();
            };

            arrangerButtons[7].onClick = [this]
            {
                inspectorVisible = ! inspectorVisible;
                inspector.setVisible (inspectorVisible);
                arrangerButtons[7].setToggleState (inspectorVisible, juce::dontSendNotification);
                resized();
                repaint();
            };

            arrangerButtons[1].setToggleState (true, juce::dontSendNotification);
            arrangerButtons[6].setToggleState (false, juce::dontSendNotification);
            arrangerButtons[7].setToggleState (false, juce::dontSendNotification);
        }

        // ── Mini arranger expand/collapse toggle ─────────────────────────────
        miniArrangerToggleButton.setButtonText (miniToggleLabel (true));
        miniArrangerToggleButton.setTooltip ("Collapse mini arranger overview");
        miniArrangerToggleButton.setColour (juce::TextButton::buttonColourId, xiva::bench::Base::Elevated);
        miniArrangerToggleButton.setColour (juce::TextButton::buttonOnColourId, getTheme().accent);
        miniArrangerToggleButton.setColour (juce::TextButton::textColourOffId, xiva::bench::Text::Secondary);
        miniArrangerToggleButton.setColour (juce::TextButton::textColourOnId, xiva::bench::Base::White);
        miniArrangerToggleButton.getProperties().set ("flatFill", true);
        miniArrangerToggleButton.getProperties().set ("chip", true);
        miniArrangerToggleButton.onClick = [this]
        {
            miniArrangerExpanded = ! miniArrangerExpanded;
            miniArrangerToggleButton.setButtonText (miniToggleLabel (miniArrangerExpanded));
            miniArrangerToggleButton.setTooltip (miniArrangerExpanded
                ? "Collapse mini arranger overview" : "Expand mini arranger overview");
            resized();
            repaint();
        };
        addChildComponent (miniArrangerToggleButton);   // kept only so old code paths compile; never shown

        // ── Horizontal scrollbar ──────────────────────────────────────────────
        hScroll.setRangeLimits (0.0, 1.0);
        hScroll.setCurrentRange (0.0, 0.5);
        hScroll.setAutoHide (false);
        styleScrollBar (hScroll);
        hScroll.addListener (this);
        addAndMakeVisible (hScroll);

        // Drag either end of the thumb to zoom horizontally (pixelsPerTick),
        // anchored on the opposite edge of the currently-visible range —
        // replaces the old "ARRANGEMENT OVERVIEW" minimap strip.
        hScroll.minScale = 0.003;
        hScroll.maxScale = 0.4;
        hScroll.getScale = [this] { return pixelsPerTick; };
        hScroll.applyZoom = [this] (bool draggingStartEdge, double newScale)
        {
            const double viewW = (double) clipGridBounds.getWidth();
            if (draggingStartEdge)
            {
                // Left edge of the thumb dragged — keep the tick currently
                // at the RIGHT edge of the view fixed on screen.
                const double anchorTick = (scrollX + viewW) / pixelsPerTick;
                pixelsPerTick = newScale;
                scrollX = juce::jmax (0.0, anchorTick * pixelsPerTick - viewW);
            }
            else
            {
                // Right edge dragged — keep the LEFT edge fixed.
                const double anchorTick = scrollX / pixelsPerTick;
                pixelsPerTick = newScale;
                scrollX = juce::jmax (0.0, anchorTick * pixelsPerTick);
            }
            updateScrollRanges();
            repaint();
        };

        // ── Vertical scrollbar ────────────────────────────────────────────────
        vScroll.setRangeLimits (0.0, 1.0);
        vScroll.setCurrentRange (0.0, 1.0);
        vScroll.setAutoHide (false);
        styleScrollBar (vScroll);
        vScroll.addListener (this);
        addAndMakeVisible (vScroll);

        // Same idea vertically: drag either end of the thumb to zoom track
        // height (trackH), anchored on the opposite edge.
        vScroll.minScale = (double) kMinTrackH;
        vScroll.maxScale = (double) kMaxTrackH;
        vScroll.getScale = [this] { return (double) trackH; };
        vScroll.applyZoom = [this] (bool draggingStartEdge, double newScale)
        {
            const int viewH = clipGridBounds.getHeight();
            const int newTrackH = juce::jlimit (kMinTrackH, kMaxTrackH, (int) juce::roundToInt (newScale));
            if (draggingStartEdge)
            {
                // Top edge of the thumb dragged — keep the BOTTOM edge fixed.
                const double anchorTrackPos = (double) (scrollY + viewH) / (double) trackH;
                trackH = newTrackH;
                scrollY = juce::jmax (0, (int) (anchorTrackPos * trackH) - viewH);
            }
            else
            {
                // Bottom edge dragged — keep the TOP edge fixed.
                const double anchorTrackPos = (double) scrollY / (double) trackH;
                trackH = newTrackH;
                scrollY = juce::jmax (0, (int) (anchorTrackPos * trackH));
            }
            trackStrip.setTrackHeight (trackH);
            updateScrollRanges();
            trackStrip.repaint();
            repaint();
        };

        // ── Track-strip callbacks ─────────────────────────────────────────────
        trackStrip.onLayoutChanged = [this]
        {
            updateScrollRanges();
            repaint();
            trackStrip.repaint();
        };
        trackStrip.onTrackSelected = [this] (int idx)
        {
            selectTrack (idx);
            repaint();
        };
        // A keyzone was just played in the Multisampler: scroll its (or its collapsed parent's)
        // track row into view if it is off-screen, so it can be found and picked straight away.
        trackStrip.onZoneTrackLit = [this] (int idx)
        {
            const int row = trackStrip.rowOfTrack (idx);
            if (row < 0) return;
            const int rowTop = row * trackH, rowBot = rowTop + trackH;
            const int viewH  = clipGridBounds.getHeight();
            int target = scrollY;
            if (rowTop < scrollY)              target = rowTop;
            else if (rowBot > scrollY + viewH) target = rowBot - viewH;
            if (target != scrollY)
            {
                scrollY = target;
                updateScrollRanges();   // clamps, syncs strip + scroll bar
                repaint();
            }
        };
        trackStrip.onTrackMuted = [this] (int idx, bool newEnabled)
        {
            // TrackHeaderStrip::onTrackMuted's bool is the track's *new*
            // enabled state, not "is now muted" — invert it here so
            // onTrackMutedForSync's contract (muted == true means the
            // track was just disabled) is unambiguous for listeners.
            if (onTrackMutedForSync) onTrackMutedForSync (idx, ! newEnabled);
            repaint();
        };

        setWantsKeyboardFocus (true);
        startTimerHz (30);
    }

    ~ArrangeView() override
    {
        hScroll.removeListener (this);
        vScroll.removeListener (this);
        stopTimer();
        if (transport.isFloating())
            transport.hide();
    }

    //==========================================================================
    void resized() override
    {
        auto r = getLocalBounds().reduced (3);
        if (! transport.isFloating())
            transport.setBounds (r.removeFromTop (kTransportH));

        // Quantize + edit controls live in the top-left panel (above the
        // inspector / track strip, left of the mini arranger and ruler) -
        // see dockedToolbarBounds(). There is no full-width header row.
        layoutDockedToolbar();

        // In expanded mode the mini arranger handles horizontal navigation.
        // In collapsed mode, restore the horizontal scrollbar in the same
        // strip location, leaving room at the right for the persistent toggle.
        hScroll.setVisible (! miniArrangerExpanded);
        hScroll.setBounds ({});
        auto vScrollR = r.removeFromRight (kScrollW);
        vScroll.setBounds (vScrollR.withTrimmedTop (miniArrangerHeight() + kRulerH));

        if (inspectorVisible)
        {
            auto inspectorCol = r.removeFromLeft (kInspectorW);
            inspectorCol.removeFromTop (miniArrangerHeight() + kRulerH);
            inspectorCardR = inspectorCol.withTrimmedRight (3).withTrimmedBottom (3);
            inspector.setBounds (inspectorCardR);
        }
        else
        {
            inspectorCardR = {};
            inspector.setBounds ({});
        }

        auto leftCol = r.removeFromLeft (kStripW);
        leftCol.removeFromTop (miniArrangerHeight() + kRulerH);
        stripCardR = leftCol.withTrimmedRight (3).withTrimmedBottom (3);
        trackStrip.setBounds (stripCardR);
        trackStrip.setTrackHeight (trackH);

        gridArea = r;
        gridCardR = r.withTrimmedLeft (3).withTrimmedBottom (3);
        miniArrangerBounds = gridArea.removeFromTop (miniArrangerHeight());
        // In collapsed mode the horizontal scrollbar uses the full overview
        // strip; the toggle is in the toolbar, beside INSPECTOR.
        if (! miniArrangerExpanded)
            hScroll.setBounds (miniArrangerBounds.reduced (2, 3));
        rulerBounds = gridArea.removeFromTop (kRulerH);
        clipGridBounds = gridArea;

        updateScrollRanges();
    }

    void paint (juce::Graphics& g) override
    {
        const auto& theme = getTheme();
        auto b = getLocalBounds();

        // ── Bench cards: toolbar, inspector, track strip and clip grid each sit on
        // their own rounded surface over the app background. ──────────────────
        const float cr = theme.cornerRadius;
        auto card = [&] (juce::Rectangle<int> r, juce::Colour fill)
        {
            if (r.isEmpty()) return;
            g.setColour (fill);
            xivaSharp::fill (g, r.toFloat(), cr);
            g.setColour (theme.separator);
            xivaSharp::draw (g, r.toFloat().reduced (0.5f), cr, 1.0f);
        };
        card (inspectorCardR, theme.waveformBg);
        card (stripCardR,     theme.waveformBg);

        // Clip all track content to the inner screen rect, and the grid to its rounded card
        g.saveState();
        g.reduceClipRegion (b.reduced (3));

        paintArrangeHeader (g);
        {
            g.saveState();
            juce::Path gridPath;
            xivaSharp::addRect (gridPath, gridCardR.toFloat(), cr);
            g.reduceClipRegion (gridPath);
            paintMiniArranger (g);
            paintRuler (g);
            paintTrackRows (g);
            paintLoopOverlay (g);
            paintPlayhead (g);
            paintRubberBand (g);
            paintDrawClipPreview (g);
            g.restoreState();
        }
        g.setColour (theme.separator);
        xivaSharp::draw (g, gridCardR.toFloat().reduced (0.5f), cr, 1.0f);

        g.restoreState();
    }

    //==========================================================================
    //  Mouse
    //==========================================================================
    void mouseMove (const juce::MouseEvent& e) override
    {
        updateCursor (e);
        updateHoverHandle (e.getPosition());
        if (miniArrangerExpanded && miniArrangerBounds.contains (e.getPosition()))
        {
            const auto vp = miniViewportBounds();
            const int edgeGrab = 7;
            if (std::abs (e.x - (int) vp.getX()) <= edgeGrab
                || std::abs (e.x - (int) vp.getRight()) <= edgeGrab)
                setMouseCursor (juce::MouseCursor::LeftRightResizeCursor);
            else if (vp.contains ((float) e.x, (float) e.y))
                setMouseCursor (juce::MouseCursor::DraggingHandCursor);
            else
                setMouseCursor (juce::MouseCursor::PointingHandCursor);
        }
    }

    void mouseExit (const juce::MouseEvent&) override
    {
        setHoverHandle (-1, -1);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        grabKeyboardFocus();

        // ── Mini arranger: centre pans, either edge zooms ────────────────────
        if (miniArrangerExpanded && miniArrangerBounds.contains (e.getPosition()))
        {
            const auto vp = miniViewportBounds();
            const int x = e.x;
            miniDragStartX = x;
            miniDragStartScroll = scrollX;
            miniDragStartZoom = pixelsPerTick;
            miniDragStartViewport = vp;
            const int edgeGrab = 7;
            if (std::abs (x - (int) vp.getX()) <= edgeGrab)
                miniDragMode = MiniDragMode::leftEdge;
            else if (std::abs (x - (int) vp.getRight()) <= edgeGrab)
                miniDragMode = MiniDragMode::rightEdge;
            else if (vp.contains ((float) x, (float) e.y))
                miniDragMode = MiniDragMode::Move;
            else
            {
                miniDragMode = MiniDragMode::Move;
                const double totalW = juce::jmax (1.0, (double) totalVisibleTicks() * pixelsPerTick);
                const double frac = juce::jlimit (0.0, 1.0,
                    (double) (x - miniTimelineBounds().getX()) / juce::jmax (1, miniTimelineBounds().getWidth()));
                scrollX = juce::jmax (0.0, frac * totalW - clipGridBounds.getWidth() * 0.5);
                miniDragStartScroll = scrollX;
            }
            updateScrollRanges();
            repaint();
            return;
        }

        // ── Ruler ─────────────────────────────────────────────────────────────
        if (rulerBounds.contains (e.getPosition()))
        {
            if (e.mods.isRightButtonDown())
            {
                // Reset to the engine's implicit default (whole-arrangement)
                // range rather than just clearing the local overlay — with
                // timerCallback() now syncing loopStart/loopEnd from the
                // engine every tick, a purely local reset would get
                // immediately overwritten by the still-configured engine
                // range on the very next repaint.
                engine.resetLoopRangeToDefault();
                loopStart = engine.getLoopStartTick();
                loopEnd   = engine.getLoopEndTick();
                repaint(); return;
            }

            // Grab an existing loop marker directly, so it can be dragged to
            // a new position instead of only being replaceable by drawing a
            // whole new region with Alt-drag.
            if (loopStart >= 0 && loopEnd > loopStart)
            {
                const bool nearL = isNearLoopMarker (e.x, loopStart);
                const bool nearR = isNearLoopMarker (e.x, loopEnd);
                if (nearL || nearR)
                {
                    // Both in reach (short loop / zoomed out): take the closer one.
                    const float dl = std::abs ((float) e.x - tickToX (loopStart));
                    const float dr = std::abs ((float) e.x - tickToX (loopEnd));
                    rulerDrag = (nearL && (! nearR || dl <= dr)) ? RulerDrag::DragLoopStart
                                                                 : RulerDrag::DragLoopEnd;
                    return;
                }
            }

            // Lower half of the ruler between the two flags is the loop band: drag it to
            // slide the whole loop (length kept).
            if (loopStart >= 0 && loopEnd > loopStart
                && e.y >= rulerBounds.getY() + rulerBounds.getHeight() / 2
                && e.x > tickToX (loopStart) && e.x < tickToX (loopEnd))
            {
                loopMoveGrabOffset = xToTick (e.x) - loopStart;
                rulerDrag = RulerDrag::DragLoopMove;
                setMouseCursor (juce::MouseCursor::DraggingHandCursor);
                return;
            }

            const int64_t tick = xToTick (e.x);
            if (e.mods.isAltDown())
            {
                loopStart = tick; loopEnd = tick;
                rulerDrag = RulerDrag::LoopSet;
                loopDragAnchor = tick;
            }
            else
            {
                engine.seekToTick (juce::jmax ((int64_t)0, tick));
                rulerDrag = RulerDrag::Scrub;
            }
            repaint(); return;
        }

        // ── Clip grid ─────────────────────────────────────────────────────────
        if (! clipGridBounds.contains (e.getPosition())) return;

        const int trackIdx = trackFromY (e.y);
        const bool validTrack = juce::isPositiveAndBelow (trackIdx, engine.getNumTracks());

        // Audio tracks hit-test against AudioClipList (recorded takes)
        // rather than the track's default MIDI ClipList — see
        // handleAudioTrackMouseDown for what left/right-click do there.
        if (validTrack && engine.getTrackInfo (trackIdx).type == TrackType::Audio)
        {
            handleAudioTrackMouseDown (trackIdx, e);
            return;
        }

        // Hit test all clips on this track (none if the click is below the
        // last track row — that's still valid space to start a rubber-band
        // drag from, it just can't hit a clip or fall back to creating one).
        int hitClip = -1;
        juce::Rectangle<int> hitRect;
        if (validTrack)
        {
            const int numClips = engine.getNumClips (trackIdx);
            for (int ci = 0; ci < numClips; ++ci)
            {
                const auto r = clipRectForClip (trackIdx, ci);
                if (r.contains (e.getPosition())) { hitClip = ci; hitRect = r; break; }
            }
        }
        const bool onClip = (hitClip >= 0);

        if (e.mods.isRightButtonDown())
        {
            showContextMenu (trackIdx, hitClip, e);
            return;
        }

        // LOCK leaves selection/navigation available but blocks
        // destructive/drawing tool actions.
        if (editingLocked && currentTool != Tool::Select)
        {
            repaint();
            return;
        }

        // Non-Select tools act on a single left-click instead of the
        // Select tool's move/resize/rubber-band-select behaviour below.
        // They all need a real track under the cursor.
        if (currentTool != Tool::Select)
        {
            if (validTrack)
            {
                switch (currentTool)
                {
                    case Tool::Draw:
                        if (onClip) { selectSingleClip (trackIdx, hitClip); }
                        else        handleDrawClipDown (trackIdx, e);
                        break;
                    case Tool::Erase: if (onClip) handleEraseClipDown (trackIdx, hitClip); break;
                    case Tool::Split: if (onClip) handleSplitClipDown (trackIdx, hitClip, e); break;
                    case Tool::Glue:  if (onClip) handleGlueClipDown  (trackIdx, hitClip); break;
                    default: break;
                }
            }
            repaint(); trackStrip.repaint();
            return;
        }

        // Resize handle — right edge of a clip
        if (onClip && e.x >= hitRect.getRight() - kResizeZone)
        {
            if (editingLocked) { repaint(); return; }
            beginClipSelection (trackIdx, hitClip, e.mods.isShiftDown());
            dragMode       = DragMode::ResizeRight;
            dragTrack      = trackIdx;
            dragClip       = hitClip;
            dragStartX     = e.x;
            dragStartTicks = engine.getClipInfo (trackIdx, hitClip).lengthTicks;
            dragResizeLen  = dragStartTicks;
            updateCursor (e);
            repaint(); return;
        }

        // Clip body — move (whole selection moves together if this clip is
        // part of a multi-clip selection; see clipRectForClip)
        if (onClip)
        {
            if (editingLocked) { beginClipSelection (trackIdx, hitClip, e.mods.isShiftDown()); repaint(); return; }
            beginClipSelection (trackIdx, hitClip, e.mods.isShiftDown());
            dragMode       = DragMode::MoveClip;
            dragTrack      = trackIdx;
            dragClip       = hitClip;
            dragStartX     = e.x;
            dragStartTicks = engine.getClipInfo (trackIdx, hitClip).startTick;
            dragLiveOffset = dragStartTicks;
            updateCursor (e);
            repaint(); return;
        }

        // Empty space — starts a rubber-band selection drag. Clip creation
        // is opt-in only (double-click for a 1-bar clip, or the Draw tool
        // for a drawn length — see mouseDoubleClick / handleDrawClipDown),
        // so a plain click here just clears/starts the selection rect.
        // This also fires below the last track row (validTrack false,
        // dragTrack -1) so a rubber-band can be started anywhere in the
        // arranger.
        {
            rubberBandStart = e.getPosition();
            rubberBandRect  = juce::Rectangle<int> (rubberBandStart, rubberBandStart);
            rubberBandBaseSelection = e.mods.isShiftDown() ? selectedClips
                                                            : std::vector<std::pair<int,int>>{};
            dragMode  = DragMode::RubberBand;
            dragTrack = trackIdx;
            repaint(); return;
        }
    }   // end mouseDown

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (miniDragMode != MiniDragMode::None)
        {
            const auto timeline = miniTimelineBounds();
            const double totalTicks = juce::jmax (1.0, (double) totalVisibleTicks());
            const double timelineW = juce::jmax (1, timeline.getWidth());
            const double dx = (double) e.x - miniDragStartX;
            if (miniDragMode == MiniDragMode::Move)
            {
                const double totalW = totalTicks * pixelsPerTick;
                const double pxPerMiniPixel = totalW / timelineW;
                scrollX = juce::jmax (0.0, miniDragStartScroll + dx * pxPerMiniPixel);
            }
            else
            {
                const double initialViewportW = juce::jmax (12.0, (double) miniDragStartViewport.getWidth());
                const double sign = miniDragMode == MiniDragMode::leftEdge ? -1.0 : 1.0;
                const double newViewportW = juce::jlimit (12.0, timelineW,
                    initialViewportW + sign * dx);
                const double newScale = miniDragStartZoom * initialViewportW / newViewportW;
                pixelsPerTick = juce::jlimit (0.003, 0.4, newScale);
                const double viewW = (double) clipGridBounds.getWidth();
                if (miniDragMode == MiniDragMode::leftEdge)
                {
                    const double rightAnchorTick = (miniDragStartScroll + viewW) / miniDragStartZoom;
                    scrollX = juce::jmax (0.0, rightAnchorTick * pixelsPerTick - viewW);
                }
                else
                {
                    const double leftAnchorTick = miniDragStartScroll / miniDragStartZoom;
                    scrollX = juce::jmax (0.0, leftAnchorTick * pixelsPerTick);
                }
            }
            updateScrollRanges();
            repaint();
            return;
        }

        // ── Ruler scrub / loop drag ────────────────────────────────────────────
        if (rulerDrag == RulerDrag::Scrub)
        {
            engine.seekToTick (juce::jmax ((int64_t)0, xToTick (e.x)));
            repaint(); return;
        }

        if (rulerDrag == RulerDrag::LoopSet)
        {
            const int64_t tick = xToTick (e.x);
            if (tick >= loopDragAnchor)
            {
                loopStart = loopDragAnchor;
                loopEnd   = tick;
            }
            else
            {
                loopStart = tick;
                loopEnd   = loopDragAnchor;
            }
            repaint(); return;
        }

        if (rulerDrag == RulerDrag::DragLoopStart)
        {
            const int64_t tick = snapTick (xToTick (e.x));
            const int64_t maxStart = juce::jmax<int64_t> (0, loopEnd - MidiClip::kPPQ);
            loopStart = juce::jlimit<int64_t> (0, maxStart, tick);
            repaint(); return;
        }

        if (rulerDrag == RulerDrag::DragLoopMove)
        {
            const int64_t len = loopEnd - loopStart;
            const int64_t ns  = juce::jmax<int64_t> (0, snapTick (xToTick (e.x) - loopMoveGrabOffset));
            loopStart = ns;
            loopEnd   = ns + len;
            repaint(); return;
        }

        if (rulerDrag == RulerDrag::DragLoopEnd)
        {
            const int64_t tick = snapTick (xToTick (e.x));
            loopEnd = juce::jmax (loopStart + MidiClip::kPPQ, tick);
            repaint(); return;
        }

        if (dragMode == DragMode::None) return;

        if (dragMode == DragMode::RubberBand)
        {
            rubberBandRect = juce::Rectangle<int>::leftTopRightBottom (
                juce::jmin (rubberBandStart.x, e.x), juce::jmin (rubberBandStart.y, e.y),
                juce::jmax (rubberBandStart.x, e.x), juce::jmax (rubberBandStart.y, e.y));
            updateRubberBandSelection();
            repaint(); return;
        }

        if (dragMode == DragMode::DrawClip)
        {
            const int64_t tick   = snapTick (xToTick (e.x));
            const int64_t minLen = MidiClip::kPPQ * 4;   // 1-bar floor
            drawLenTicks = juce::jmax (minLen, tick - drawStartTick);
            repaint(); return;
        }

        const int dx = e.x - dragStartX;

        if (dragMode == DragMode::ResizeRight)
        {
            const int64_t newLen = juce::jmax (
                MidiClip::kPPQ,
                dragStartTicks + (int64_t)(dx * ticksPerPixel()));
            dragResizeLen = snapTick (newLen);
            repaint(); return;
        }

        if (dragMode == DragMode::MoveClip)
        {
            const int64_t newOff = juce::jmax ((int64_t)0,
                dragStartTicks + (int64_t)(dx * ticksPerPixel()));
            dragLiveOffset = snapTick (newOff);

            // Auto-scroll: nudge scrollX if near edges
            const int margin = 40;
            if (e.x < clipGridBounds.getX() + margin)
                scrollX = juce::jmax (0.0, scrollX - 8.0);
            else if (e.x > clipGridBounds.getRight() - margin)
                scrollX = scrollX + 8.0;

            updateScrollRanges();
            repaint(); return;
        }

        if (dragMode == DragMode::MoveAudioClip)
        {
            const int64_t newOff = juce::jmax ((int64_t)0,
                dragStartTicks + (int64_t)(dx * ticksPerPixel()));
            dragLiveOffset = snapTick (newOff);

            const int margin = 40;
            if (e.x < clipGridBounds.getX() + margin)
                scrollX = juce::jmax (0.0, scrollX - 8.0);
            else if (e.x > clipGridBounds.getRight() - margin)
                scrollX = scrollX + 8.0;

            updateScrollRanges();
            repaint(); return;
        }
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        if (miniDragMode != MiniDragMode::None)
        {
            miniDragMode = MiniDragMode::None;
            return;
        }

        // Commit a drawn clip — length is whatever drawLenTicks grew to
        // while dragging (floored to 1 bar in handleDrawClipDown/mouseDrag
        // above), so a plain click-with-no-drag still yields a usable
        // 1-bar clip rather than nothing.
        if (dragMode == DragMode::DrawClip && dragTrack >= 0)
        {
            const int newIdx = engine.addClip (dragTrack, drawStartTick, drawLenTicks);
            selectSingleClip (dragTrack, newIdx);
            drawLenTicks = 0;
        }

        // Commit clip resize
        if (dragMode == DragMode::ResizeRight && dragTrack >= 0)
        {
            engine.setClipLengthTicks (dragTrack, dragClip, dragResizeLen);
            dragResizeLen = 0;
        }

        // Commit clip move — every clip in selectedClips moves together by
        // the same delta the anchor (dragTrack/dragClip) moved by. Falls
        // back to just the anchor if nothing is in the multi-selection
        // (e.g. a plain, non-multi drag).
        if (dragMode == DragMode::MoveClip && dragTrack >= 0)
        {
            const int64_t delta = dragLiveOffset - dragStartTicks;
            if (delta != 0)
            {
                // Snapshot (track, oldStart, newStart) triples before touching
                // the engine — moving one clip can re-sort its track's clip
                // list and invalidate every other clip's index on that same
                // track mid-loop, so indices must be re-resolved by tick
                // rather than reused across calls.
                struct PendingMove { int track; int64_t oldStart; int64_t newStart; };
                std::vector<PendingMove> moves;

                if (selectedClips.empty())
                {
                    moves.push_back ({ dragTrack, dragStartTicks, dragLiveOffset });
                }
                else
                {
                    for (auto& sel : selectedClips)
                    {
                        const auto info = engine.getClipInfo (sel.first, sel.second);
                        const int64_t newStart = juce::jmax ((int64_t) 0, info.startTick + delta);
                        moves.push_back ({ sel.first, info.startTick, newStart });
                    }
                }

                auto findClipIndexAtStart = [this] (int track, int64_t startTick) -> int
                {
                    for (int ci = 0; ci < engine.getNumClips (track); ++ci)
                        if (engine.getClipInfo (track, ci).startTick == startTick)
                            return ci;
                    return -1;
                };

                for (auto& mv : moves)
                {
                    const int ci = findClipIndexAtStart (mv.track, mv.oldStart);
                    if (ci >= 0)
                        engine.setClipStartTick (mv.track, ci, mv.newStart);
                }

                // Re-sync selectedClips (and the primary selectedTrack/
                // selectedClip) to the clips' post-move, post-sort indices.
                std::vector<std::pair<int,int>> updated;
                for (auto& mv : moves)
                {
                    const int ci = findClipIndexAtStart (mv.track, mv.newStart);
                    if (ci >= 0) updated.emplace_back (mv.track, ci);
                }
                if (! selectedClips.empty())
                    selectedClips = updated;
                if (! updated.empty())
                {
                    selectTrack (updated.back().first);
                    selectedClip = updated.back().second;
                }
            }
            dragLiveOffset = 0;
        }

        // Commit an AudioClip move (Audio-type tracks — see
        // handleAudioTrackMouseDown). Single-clip only: AudioClipList has no
        // multi-select equivalent to selectedClips, unlike MIDI MoveClip above.
        if (dragMode == DragMode::MoveAudioClip && dragTrack >= 0 && dragClip >= 0)
        {
            if (dragLiveOffset != dragStartTicks)
            {
                engine.setAudioClipStartTick (dragTrack, dragClip, dragLiveOffset);
                // The move re-sorts the track's AudioClipList, so re-resolve
                // the selection by its new start tick rather than assuming
                // the old index still points at the same clip.
                selectedAudioClipIdx = -1;
                for (int ci = 0; ci < engine.getNumAudioClips (dragTrack); ++ci)
                    if (engine.getAudioClip (dragTrack, ci).startTick == dragLiveOffset)
                        { selectedAudioClipIdx = ci; break; }
                selectedAudioTrack = dragTrack;
            }
            dragLiveOffset = 0;
        }

        // Finalize the rubber-band drag: a real drag (rect grew past a
        // couple of pixels) just leaves the live-updated selectedClips in
        // place. A plain click on empty space no longer creates a clip —
        // clip creation is opt-in only, via double-click (see
        // mouseDoubleClick, 1-bar clip) or the Draw tool (see
        // handleDrawClipDown/DragMode::DrawClip, drawn-length clip) — so a
        // non-drag click here just clears the selection.
        if (dragMode == DragMode::RubberBand)
        {
            rubberBandRect = {};
            rubberBandBaseSelection.clear();
        }

        // Commit a ruler-drawn loop region (Alt-drag), or a dragged existing
        // marker, to the engine — so it actually takes effect as the play
        // loop and so the transport's L/R locator fields (which read
        // straight from the engine) pick it up too, instead of only ever
        // existing as a local paint value.
        if ((rulerDrag == RulerDrag::LoopSet
             || rulerDrag == RulerDrag::DragLoopStart
             || rulerDrag == RulerDrag::DragLoopEnd
             || rulerDrag == RulerDrag::DragLoopMove)
            && loopEnd > loopStart)
            engine.setLoopRange (loopStart, loopEnd);

        rulerDrag  = RulerDrag::None;
        dragMode   = DragMode::None;
        dragTrack  = -1;
        setMouseCursor (juce::MouseCursor::NormalCursor);
        repaint();
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (! clipGridBounds.contains (e.getPosition())) return;
        const int trackIdx = trackFromY (e.y);
        if (! juce::isPositiveAndBelow (trackIdx, engine.getNumTracks())) return;

        // Audio tracks: double-click never opens the piano roll (there are
        // no notes to edit) and never click-to-creates a clip on empty
        // space (Audio track clips only ever come from recording). A hit on
        // an existing recording reveals its file instead — the most useful
        // "I double-clicked this" action available for a plain audio take.
        if (engine.getTrackInfo (trackIdx).type == TrackType::Audio)
        {
            const int hitClip = findAudioClipAt (trackIdx, e.getPosition());
            selectTrack (trackIdx);
            trackStrip.setSelectedTrack (trackIdx);
            if (hitClip >= 0)
            {
                selectedAudioTrack   = trackIdx;
                selectedAudioClipIdx = hitClip;
                const juce::File f (engine.getAudioClip (trackIdx, hitClip).filePath);
                if (f.existsAsFile()) f.revealToUser();
            }
            repaint();
            return;
        }

        for (int ci = 0; ci < engine.getNumClips (trackIdx); ++ci)
        {
            if (clipRectForClip (trackIdx, ci).contains (e.getPosition()))
            {
                selectTrack (trackIdx);
                selectedClip  = ci;
                trackStrip.setSelectedTrack (trackIdx);
                repaint();
                if (onClipDoubleClicked) onClipDoubleClicked (trackIdx, ci);
                return;
            }
        }

        // Double-click on empty space — the only click-based way to create
        // a clip (see mouseUp's RubberBand handling: a plain single click
        // no longer creates one). Always exactly 1 bar; a longer clip is
        // made explicitly with the Draw tool (handleDrawClipDown), which
        // sizes to whatever length the user drags out.
        const int64_t clickTick = snapTick (xToTick (e.x));
        const int64_t oneBarLen = MidiClip::kPPQ * 4;
        const int newIdx = engine.addClip (trackIdx, clickTick, oneBarLen);
        selectSingleClip (trackIdx, newIdx);
        trackStrip.setSelectedTrack (trackIdx);
        repaint();
    }

    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
    {
        if (e.mods.isCtrlDown())
        {
            // Zoom around mouse position
            const double tickAtMouse = xToTick (e.x);
            const double factor      = w.deltaY > 0 ? 1.18 : (1.0 / 1.18);
            pixelsPerTick = juce::jlimit (0.003, 0.4, pixelsPerTick * factor);
            scrollX = juce::jmax (0.0,
                tickAtMouse * pixelsPerTick - (e.x - clipGridBounds.getX()));
        }
        else if (e.mods.isShiftDown())
        {
            scrollX = juce::jmax (0.0, scrollX - w.deltaY * 200.0);
        }
        else if (e.mods.isAltDown())
        {
            // Vertical scroll with Alt
            const int totalH = trackStrip.getVisibleTrackCount() * trackH;
            const int viewH  = clipGridBounds.getHeight();
            scrollY = juce::jlimit (0, juce::jmax (0, totalH - viewH),
                                    scrollY - (int)(w.deltaY * 40.0));
        }
        else
        {
            // Plain wheel scrolls the track list up/down when there are more rows than fit
            // (e.g. an SFZ with many layer tracks); otherwise it keeps scrolling the timeline.
            const int totalH = trackStrip.getVisibleTrackCount() * trackH;
            const int viewH  = clipGridBounds.getHeight();
            if (totalH > viewH && w.deltaY != 0.0f)
                scrollY = juce::jlimit (0, juce::jmax (0, totalH - viewH),
                                        scrollY - (int) (w.deltaY * 160.0));
            else
                scrollX = juce::jmax (0.0, scrollX - w.deltaY * 80.0);

            // Trackpad / tilt-wheel sideways motion always moves the timeline.
            if (w.deltaX != 0.0f)
                scrollX = juce::jmax (0.0, scrollX - w.deltaX * 200.0);
        }
        updateScrollRanges();
        repaint();
    }

    bool keyPressed (const juce::KeyPress& k) override
    {
        if (k == juce::KeyPress::spaceKey)
        {
            engine.togglePlayPause();   // space: play / pause in place
            return true;
        }

        if (k == juce::KeyPress::homeKey ||
            k.getKeyCode() == juce::KeyPress::numberPad0)
        {
            engine.rewind();
            scrollX = 0.0;
            updateScrollRanges();
            repaint();
            return true;
        }

        if (k.getKeyCode() == '+' || k.getKeyCode() == '=')
        {
            trackH = juce::jlimit (kMinTrackH, kMaxTrackH, trackH + 6);
            trackStrip.setTrackHeight (trackH);
            updateScrollRanges(); trackStrip.repaint(); repaint();
            return true;
        }
        if (k.getKeyCode() == '-')
        {
            trackH = juce::jlimit (kMinTrackH, kMaxTrackH, trackH - 6);
            trackStrip.setTrackHeight (trackH);
            updateScrollRanges(); trackStrip.repaint(); repaint();
            return true;
        }

        if ((k == juce::KeyPress::deleteKey || k == juce::KeyPress::backspaceKey)
            && selectedTrack >= 0)
        {
            if (MidiClip* c = engine.getClip (selectedTrack, selectedClip))
                c->clear();
            repaint();
            return true;
        }

        // R — toggle the selected clip's note-order reverse (non-destructive; the notes
        // are untouched and play mirrored). Ctrl/Alt+R stay free for other shortcuts.
        if (k.getKeyCode() == 'R' && ! k.getModifiers().isCommandDown()
            && ! k.getModifiers().isAltDown() && ! k.getModifiers().isShiftDown()
            && selectedTrack >= 0)
        {
            toggleClipReverse (selectedTrack, selectedClip);
            return true;
        }

        // Tool shortcuts — same letters/keys as PianoRollComponent's Tool.
        if (k.getKeyCode() == 'S') { setActiveTool (Tool::Select); return true; }
        if (k.getKeyCode() == 'D') { setActiveTool (Tool::Draw);   return true; }
        if (k.getKeyCode() == 'E') { setActiveTool (Tool::Erase);  return true; }
        if (k.getKeyCode() == 'K') { setActiveTool (Tool::Split);  return true; }
        if (k.getKeyCode() == 'G') { setActiveTool (Tool::Glue);   return true; }

        return false;
    }

    //==========================================================================
    //  Floating transport
    //==========================================================================
    /** Undocks the transport from this view (it was a normal child component,
     *  reserving kTransportH at the top — see resized()) and puts it on the
     *  desktop as its own floating window instead. It's the same
     *  FloatingTransportBar instance throughout, just reparented; see that
     *  class's header comment. Wired to transport.onFloatRequested. */
    void showFloatingTransport()
    {
        removeChildComponent (&transport);
        transport.setDocked (false);
        transport.show();
        resized();   // reclaim the space the docked bar was occupying
        if (onTransportFloatingChanged)
            onTransportFloatingChanged (true);
    }

    /** Removes the transport from the desktop and re-docks it as a normal
     *  child component at the top of this view. Wired to
     *  FloatingTransportBar::onDockRequested. */
    void dockTransport()
    {
        transport.hide();
        transport.setDocked (true);
        addAndMakeVisible (transport);
        resized();
        if (onTransportFloatingChanged)
            onTransportFloatingChanged (false);
    }

    /** Lets an owner (e.g. SlotWindowContent) dock extra controls — such as the
     *  Mixer / Arranger view switcher — into the far left of the transport row. */
    FloatingTransportBar& getTransportBar() noexcept { return transport; }

    /** Fired when the floating transport's MIXER / ARRANGER / GLOBAL EQ
     *  buttons are clicked — set by the owner (e.g. SlotWindowContent) to
     *  switch views, mirroring how it wires up its own switcher buttons. */
    std::function<void()> onMixerRequested;
    std::function<void()> onArrangerRequested;
    std::function<void()> onGlobalEqRequested;

    /** Fired after the transport changes between docked and floating modes. */
    std::function<void (bool)> onTransportFloatingChanged;

private:
    //==========================================================================
    //  State
    //==========================================================================
    SequencerEngine&      engine;
#if XIVA_STANDALONE
    NetworkAudioProcessor* networkAudioProcessor = nullptr;
#endif
    FloatingTransportBar  transport;
    TrackInspector        inspector;
    TrackHeaderStrip      trackStrip;
    ZoomableScrollBar     hScroll { false };
    ZoomableScrollBar     vScroll { true  };

    // Quick-access quantize/grid-snap buttons, drawn in the ARRANGE header
    // (between the "ARRANGE" and "TRACKS" labels — see paintArrangeHeader())
    // rather than only living in the transport's GRID combo/gridButtons.
    // Same six resolutions, same item ids, as FloatingTransportBar's
    // gridCombo, so a click here just forwards to transport.setSnapItemId()
    // and transport.getSnapTicks()/currentSnapTicks() stays the single
    // source of truth for what clip create/move/resize/split actually snap
    // to — these buttons are a second control surface for that one value,
    // not a second value. Mirrored back from transport in timerCallback(),
    // same "poll and mirror" approach FloatingTransportBar uses for its own
    // gridButtons vs gridCombo.
    static constexpr int kNumQuantizeOptions = 6;
    juce::TextButton      quantizeButtons[kNumQuantizeOptions];
    juce::Rectangle<int>  quantizeButtonsBounds;

    // Quick-access arranger commands. These are deliberately wired to the
    // same engine/tool handlers used by the existing right-click Tool menu,
    // so the toolbar is a second control surface, not a second editor.
    static constexpr int kNumArrangeTools = 8;
    juce::TextButton arrangerButtons[kNumArrangeTools];
    juce::TextButton miniArrangerToggleButton;
    // The old minimap box is gone: the horizontal scroll / zoom bar always fills that strip.
    bool miniArrangerExpanded = false;
    bool editingLocked = false;
    bool inspectorVisible = false;

    juce::Rectangle<int>  gridArea, miniArrangerBounds, rulerBounds, clipGridBounds;
    juce::Rectangle<int>  inspectorCardR, stripCardR, gridCardR;   // Bench card surfaces
    enum class MiniDragMode { None, Move, leftEdge, rightEdge };
    MiniDragMode miniDragMode = MiniDragMode::None;
    double miniDragStartX = 0.0, miniDragStartScroll = 0.0, miniDragStartZoom = 1.0;
    juce::Rectangle<float> miniDragStartViewport;
    
    int      selectedTrack  = -1;
    int      trackH         = kDefaultTrackH;

    // Horizontal scroll / zoom
    double   pixelsPerTick  = 0.08;
    double   scrollX        = 0.0;

    // Vertical scroll (pixels from top of track list)
    int      scrollY        = 0;
    int      lastVisibleTrackRows = -1;   // timerCallback: detects track rows added/removed

    // Per-track clip start offsets (arrange-view only, not serialised)
    // clip offsets are now stored per ClipSlot inside the engine

    // Loop markers (-1 = unset)
    int64_t  loopStart      = -1;
    int64_t  loopEnd        = -1;
    int64_t  loopDragAnchor = 0;

    // Playhead auto-scroll
    int64_t  lastAutoScrollTick = -1;

    // Drag state
    enum class DragMode  { None, MoveClip, ResizeRight, RubberBand, DrawClip, MoveAudioClip };
    enum class RulerDrag { None, Scrub, LoopSet, DragLoopStart, DragLoopEnd, DragLoopMove };
    int64_t loopMoveGrabOffset = 0;   // tick distance from loop start to the grab point
    DragMode  dragMode       = DragMode::None;
    RulerDrag rulerDrag      = RulerDrag::None;

    // Resize-handle hover preview — set from mouseMove when the cursor is
    // within kResizeZone of an unselected clip's right edge, so paintClip
    // can fade the handle in at low opacity ahead of an actual click.
    // -1/-1 when nothing is hovered.
    int       hoverTrack     = -1;
    int       hoverClip      = -1;

    // Rubber-band drag-select (empty-space drag with the Select tool)
    juce::Point<int>      rubberBandStart;
    juce::Rectangle<int>  rubberBandRect;
    // Selection the rubber-band drag started from — non-empty only when the
    // drag began with Shift held, so the drag adds to it rather than
    // replacing it.
    std::vector<std::pair<int,int>> rubberBandBaseSelection;

    // Clip-grid tool — mirrors PianoRollComponent::Tool so the two right-click
    // "Tool" submenus (and their S/D/E/K/G shortcuts) match; the actions mean
    // clip-level things here rather than note-level things.
    Tool      currentTool    = Tool::Select;
    int       dragTrack      = -1;
    int       dragClip       = -1;   // which clip slot is being dragged/resized
    int       dragStartX     = 0;
    int64_t   dragStartTicks = 0;
    int64_t   dragLiveOffset = 0;
    int64_t   dragResizeLen  = 0;   // live preview length during ResizeRight
    int64_t   drawStartTick  = 0;   // Draw-tool clip start, set on mouseDown
    int64_t   drawLenTicks   = 0;   // Draw-tool live preview length while dragging

    int       selectedClip   = 0;   // which clip is selected on selectedTrack

    // Selected AudioClip (Audio-type tracks only — see paintAudioClip/
    // findAudioClipAt/handleAudioTrackMouseDown). Kept separate from
    // selectedClip/selectedClips above rather than reusing them, since those
    // index into a track's MIDI ClipList and an Audio track's AudioClipList
    // is a completely different collection with its own indices.
    int       selectedAudioTrack    = -1;
    int       selectedAudioClipIdx  = -1;

    // Per-clip waveform peak cache for paintAudioClipWaveform(), keyed by
    // the clip's file path. Built lazily (once per file, on first paint) by
    // getAudioClipWaveform() below — mutable because paint() and friends
    // are const. A fixed bucket count (kWaveformBuckets) is computed once
    // regardless of zoom level and resampled to whatever pixel width the
    // clip is currently drawn at, so this never needs rebuilding on zoom or
    // scroll, only when a genuinely new file shows up.
    mutable std::unordered_map<juce::String, std::vector<std::pair<float, float>>> audioWaveformCache;

    // Live "recording in progress" state — polled once per frame in
    // timerCallback() from NetworkAudioProcessor::getLiveRecordingSnapshots()
    // and painted by paintLiveRecordingClip(). -1 track means nothing is
    // currently recording (the common case), so most frames this is just
    // one cheap check, not a real snapshot copy.
    struct LiveRecording
    {
        int track = -1;
        int64_t startTick = 0;
        int64_t samplesDone = 0;
        double sampleRate = 0.0;
        std::vector<std::pair<float, float>> peaks;
    };
    std::vector<LiveRecording> liveRecordings;   // one per track recording right now

    // Multi-clip selection — (trackIdx, clipIdx) pairs. selectedTrack/
    // selectedClip above still track the "primary" clip (whichever was
    // most recently clicked/toggled) so all pre-existing single-clip code
    // (paint's row highlight, the context menu, piano-roll open, Delete)
    // keeps working unchanged; selectedClips is only consulted by the new
    // group-move / rubber-band code.
    std::vector<std::pair<int,int>> selectedClips;

    //==========================================================================
    //  Timer — repaints + auto-scroll
    //==========================================================================
    void timerCallback() override
    {
        // Rows can appear/disappear without any layout event (e.g. SFZ layer tracks being
        // created after a load, a collapse toggle): keep the vertical scroll range in step.
        {
            const int visibleRows = trackStrip.getVisibleTrackCount();
            if (visibleRows != lastVisibleTrackRows)
            {
                lastVisibleTrackRows = visibleRows;
                updateScrollRanges();
                trackStrip.repaint();
                repaint();
            }
        }

        if (engine.isPlaying())
            autoScrollToPlayhead();

        // Applies any notes the audio thread queued while recording. Cheap
        // no-op when not recording; must run on the message thread, which
        // this Timer already is. Draining unconditionally (rather than only
        // while isRecording() is true) means a note-off that arrives right
        // as recording stops still gets its real duration instead of being
        // silently dropped.
        engine.drainRecordedEvents();

#if XIVA_STANDALONE
        // Completed network recordings become timeline AudioClips only on
        // the message thread. This keeps vector/COW/file metadata work out
        // of the real-time audio callback. Cheap no-op when nothing has
        // finished recording since the last poll.
        if (networkAudioProcessor != nullptr)
        {
            networkAudioProcessor->commitLastRecordedClipToTimeline();
            // Keeps the audio-thread clip-playback reader cache in step with
            // the arrangement — newly committed, moved, or deleted
            // AudioClips (the drag/delete paths in this view below all go
            // straight through SequencerEngine) all funnel through here.
            networkAudioProcessor->syncAudioClipPlayback();

            // Live "recording in progress" clip + waveform — see
            // paintLiveRecordingClip(). Cheap when nothing is recording:
            // getLiveRecordingSnapshots() only copies the peaks vector once
            // isRecording is confirmed true.
            auto live = networkAudioProcessor->getLiveRecordingSnapshots();
            liveRecordings.clear();
            for (auto& entry : live)
            {
                LiveRecording rec;
                rec.track       = entry.trackIndex;
                rec.startTick   = entry.snapshot.startTick;
                rec.samplesDone = entry.snapshot.recordedSamples;
                rec.sampleRate  = entry.snapshot.sampleRate;
                rec.peaks       = std::move (entry.snapshot.peaks);
                liveRecordings.push_back (std::move (rec));
            }
            if (! liveRecordings.empty())
                repaint(); // keeps the growing clips + pulsing borders animating every frame while recording
        }
#endif

        // Keep the ruler/grid loop markers in sync with the engine's actual
        // loop range — e.g. locators set from the docked or floating
        // transport's SET LEFT/SET RIGHT buttons or editable L/R fields,
        // which previously never reached this view at all. Skipped while
        // the user is actively dragging out a new region on the ruler
        // (mouseUp below commits that drag to the engine instead), so the
        // live drag preview isn't fought over every timer tick.
        if (rulerDrag != RulerDrag::LoopSet
            && rulerDrag != RulerDrag::DragLoopStart
            && rulerDrag != RulerDrag::DragLoopEnd
            && rulerDrag != RulerDrag::DragLoopMove)
        {
            loopStart = engine.getLoopStartTick();
            loopEnd   = engine.getLoopEndTick();
        }

        // Mirror the shared grid-snap selection onto the quantize buttons —
        // keeps them in sync however the resolution last changed, whether
        // that was one of these buttons, the transport's own GRID combo/
        // gridButtons, or external code calling transport.setSnapItemId()
        // directly. Same "poll and mirror" approach FloatingTransportBar's
        // own timerCallback uses to keep its gridButtons in sync with
        // gridCombo — see that class's comment above gridButtons.
        {
            const int selectedId = transport.getSnapItemId();
            if (selectedId >= 1 && selectedId <= kNumQuantizeOptions)
            {
                auto& selectedButton = quantizeButtons[selectedId - 1];
                if (! selectedButton.getToggleState())
                    selectedButton.setToggleState (true, juce::dontSendNotification);
            }
        }

        repaint();
    }

    void autoScrollToPlayhead()
    {
        const int64_t tick = engine.getPlayheadTick();
        if (tick == lastAutoScrollTick) return;
        lastAutoScrollTick = tick;

        const float px = tickToX (tick);
        const int   right = clipGridBounds.getRight();
        const int   left  = clipGridBounds.getX();

        // Page-scroll: if playhead goes past the right edge, jump one page
        if (px > right - 20)
        {
            scrollX += clipGridBounds.getWidth() * 0.85;
            updateScrollRanges();
        }
        // Snap back if rewound past left edge
        else if (px < left && scrollX > 0)
        {
            scrollX = juce::jmax (0.0, tick * pixelsPerTick - 40.0);
            updateScrollRanges();
        }
    }

    //==========================================================================
    //  Coordinate helpers
    //==========================================================================
    double ticksPerPixel() const noexcept
    {
        return pixelsPerTick > 0.0 ? 1.0 / pixelsPerTick : 1.0;
    }

    int64_t xToTick (int x) const noexcept
    {
        return (int64_t) juce::jmax (0.0,
            (x - clipGridBounds.getX() + scrollX) / pixelsPerTick);
    }

    float tickToX (int64_t t) const noexcept
    {
        return (float)(t * pixelsPerTick - scrollX + clipGridBounds.getX());
    }

    /** Grab tolerance (screen pixels) for clicking directly on an existing
     *  loop-marker line to drag it, both here and in updateCursor(). */
    static constexpr int kLoopMarkerGrabPx = 8;

    bool isNearLoopMarker (int x, int64_t markerTick) const noexcept
    {
        const int mx = (int) tickToX (markerTick);
        return (x > mx ? x - mx : mx - x) <= kLoopMarkerGrabPx;
    }

    // Rows are the *visible* tracks: MIDI children collapsed under their audio track
    // take no space, so track index and row index are mapped through trackStrip.
    int trackFromY (int y) const
    {
        const int rel = y - clipGridBounds.getY() + scrollY;
        if (rel < 0) return -1;
        return trackStrip.trackAtRow (rel / trackH);
    }

    int trackTopY (int i) const
    {
        int row;
        if (i >= engine.getNumTracks())
            row = trackStrip.getVisibleTrackCount();     // just below the last visible row
        else
        {
            row = trackStrip.rowOfTrack (i);
            if (row < 0) return -(1 << 28);              // hidden: far off-screen so it never hits or paints
        }
        return clipGridBounds.getY() + row * trackH - scrollY;
    }

    juce::Rectangle<int> clipRectForClip (int trackIdx, int clipIdx) const
    {
        if (clipGridBounds.isEmpty()) return {};
        const auto info = engine.getClipInfo (trackIdx, clipIdx);

        int64_t startTick  = info.startTick;
        int64_t lengthTicks = info.lengthTicks;

        // Live overrides during drag — a multi-clip move previews every
        // selected clip sliding together by the same delta as the clip
        // actually under the mouse (dragTrack/dragClip), not just that anchor.
        if (dragMode == DragMode::MoveClip)
        {
            if (dragTrack == trackIdx && dragClip == clipIdx)
                startTick = dragLiveOffset;
            else if (isClipSelected (dragTrack, dragClip) && isClipSelected (trackIdx, clipIdx))
                startTick = info.startTick + (dragLiveOffset - dragStartTicks);
        }
        if (dragMode == DragMode::ResizeRight && dragTrack == trackIdx && dragClip == clipIdx)
            lengthTicks = dragResizeLen;

        const int w = juce::jmax (kMinClipPx, (int)(lengthTicks * pixelsPerTick));
        const int x = clipGridBounds.getX() + (int)(startTick * pixelsPerTick - scrollX);
        const int y = trackTopY (trackIdx);
        return { x, y, w, trackH - 1 };
    }

    /** Screen rect for one AudioClip on an Audio-type track — mirrors
     *  clipRectForClip() above but reads AudioClipList (SequencerEngine::
     *  getAudioClip) rather than the MIDI ClipList, and previews
     *  DragMode::MoveAudioClip instead of DragMode::MoveClip. */
    juce::Rectangle<int> audioClipRectForClip (int trackIdx, int clipIdx) const
    {
        if (clipGridBounds.isEmpty()) return {};
        const auto clip = engine.getAudioClip (trackIdx, clipIdx);
        if (! clip.isValid()) return {};

        int64_t startTick = clip.startTick;
        if (dragMode == DragMode::MoveAudioClip && dragTrack == trackIdx && dragClip == clipIdx)
            startTick = dragLiveOffset;

        const int64_t lengthTicks = juce::jmax<int64_t> (1, clip.lengthTicks (engine.getBpm()));
        const int w = juce::jmax (kMinClipPx, (int) (lengthTicks * pixelsPerTick));
        const int x = clipGridBounds.getX() + (int) (startTick * pixelsPerTick - scrollX);
        const int y = trackTopY (trackIdx);
        return { x, y, w, trackH - 1 };
    }

    /** Hit-tests an Audio track's AudioClipList at a point; -1 if none. */
    int findAudioClipAt (int trackIdx, juce::Point<int> pos) const
    {
        const int numAudioClips = engine.getNumAudioClips (trackIdx);
        for (int ci = 0; ci < numAudioClips; ++ci)
            if (audioClipRectForClip (trackIdx, ci).contains (pos))
                return ci;
        return -1;
    }

    /** Screen rect for one in-progress recording (see liveRecordings,
     *  populated each frame in timerCallback()) — mirrors
     *  audioClipRectForClip() above but computes its length live from
     *  samples-recorded-so-far rather than reading a finished AudioClip. */
    juce::Rectangle<int> liveRecordingRect (const LiveRecording& rec) const
    {
        if (rec.track < 0 || clipGridBounds.isEmpty() || rec.sampleRate <= 0.0)
            return {};

        const double bpm = engine.getBpm();
        if (bpm <= 0.0) return {};

        const int64_t lengthTicks = juce::jmax<int64_t> (1, (int64_t) std::llround (
            (double) rec.samplesDone * bpm * (double) MidiClip::kPPQ / (rec.sampleRate * 60.0)));

        const int w = juce::jmax (kMinClipPx, (int) (lengthTicks * pixelsPerTick));
        const int x = clipGridBounds.getX() + (int) (rec.startTick * pixelsPerTick - scrollX);
        const int y = trackTopY (rec.track);
        return { x, y, w, trackH - 1 };
    }

    /** Grid-quantize resolution currently selected in the GRID combo, read
     *  live from the transport bar's GRID combo, docked or floating — same
     *  instance either way now (see FloatingTransportBar's header comment),
     *  so there's only ever one snap value to read. Shared by snapTick()
     *  (rounds a tick to this resolution), paintRuler(), and
     *  paintGridLines() (draws sub-beat lines at this resolution) so the
     *  visible ruler and grid always match
     *  what clip create/move/resize/split actually snaps to. 0 means no
     *  snapping. */
    int64_t currentSnapTicks() const noexcept
    {
        return transport.getSnapTicks();
    }

    int64_t snapTick (int64_t t) const noexcept
    {
        const int64_t snap = currentSnapTicks();
        if (snap <= 0) return t;
        return ((t + snap / 2) / snap) * snap;
    }

    //==========================================================================
    //  Multi-selection helpers
    //==========================================================================
    /** True if (trackIdx, clipIdx) is part of the current multi-clip selection. */
    bool isClipSelected (int trackIdx, int clipIdx) const noexcept
    {
        for (auto& p : selectedClips)
            if (p.first == trackIdx && p.second == clipIdx)
                return true;
        return false;
    }

    /** Replaces the whole selection with a single clip, and updates the
     *  legacy selectedTrack/selectedClip "primary" pointer to match, so
     *  every pre-existing single-clip code path keeps working unchanged. */
    void selectSingleClip (int trackIdx, int clipIdx)
    {
        selectedClips.clear();
        selectedClips.emplace_back (trackIdx, clipIdx);
        selectTrack (trackIdx);
        selectedClip = clipIdx;
    }

    /** Click-to-select behaviour shared by the resize-handle and clip-body
     *  mouseDown branches: Shift adds the clicked clip to whatever's
     *  already selected without disturbing the rest of the group; a plain
     *  click on a clip that's already part of a multi-clip selection
     *  leaves the whole group selected (so it can be dragged together); a
     *  plain click on a clip that ISN'T already selected replaces the
     *  selection with just that clip. */
    void beginClipSelection (int trackIdx, int clipIdx, bool shiftDown)
    {
        if (shiftDown)
        {
            if (! isClipSelected (trackIdx, clipIdx))
                selectedClips.emplace_back (trackIdx, clipIdx);
            selectTrack (trackIdx);
            selectedClip = clipIdx;
        }
        else if (! isClipSelected (trackIdx, clipIdx))
        {
            selectSingleClip (trackIdx, clipIdx);
        }
        else
        {
            selectTrack (trackIdx);
            selectedClip = clipIdx;
        }
    }

    /** mouseDown handling for Audio-type tracks — hit-tests AudioClipList
     *  (recorded takes; see AudioClip.h/SequencerTrack::AudioClipList)
     *  instead of the MIDI ClipList every other track type uses here.
     *  Right-click opens a small audio-clip menu (showAudioClipContextMenu)
     *  rather than the MIDI clip menu — "Open in piano roll" and friends
     *  don't apply to a recording. Left-click on a clip selects it and
     *  starts a move-drag (committed in mouseUp's MoveAudioClip branch);
     *  empty space just selects the track — Audio track clips only ever
     *  come from recording (NetworkAudioProcessor), never click-to-create. */
    void handleAudioTrackMouseDown (int trackIdx, const juce::MouseEvent& e)
    {
        const int hitClip = findAudioClipAt (trackIdx, e.getPosition());

        if (e.mods.isRightButtonDown())
        {
            showAudioClipContextMenu (trackIdx, hitClip, e);
            return;
        }

        selectTrack (trackIdx);
        trackStrip.setSelectedTrack (trackIdx);

        if (hitClip >= 0)
        {
            selectedAudioTrack   = trackIdx;
            selectedAudioClipIdx = hitClip;

            // LOCK (editingLocked) still allows selecting a clip, just not
            // dragging it — same trade the MIDI clip-body branch above makes.
            if (! editingLocked)
            {
                dragMode       = DragMode::MoveAudioClip;
                dragTrack      = trackIdx;
                dragClip       = hitClip;
                dragStartX     = e.x;
                dragStartTicks = engine.getAudioClip (trackIdx, hitClip).startTick;
                dragLiveOffset = dragStartTicks;
            }
        }
        else
        {
            selectedAudioTrack   = -1;
            selectedAudioClipIdx = -1;
        }

        repaint(); trackStrip.repaint();
    }

    /** Recomputes selectedClips as rubberBandBaseSelection (empty unless the
     *  drag was Shift-started) plus every clip whose on-screen rect
     *  currently intersects rubberBandRect. Called live from mouseDrag so
     *  the selection updates as the rectangle grows. */
    void updateRubberBandSelection()
    {
        selectedClips = rubberBandBaseSelection;

        const int numTracks = engine.getNumTracks();
        for (int ti = 0; ti < numTracks; ++ti)
        {
            const int numClips = engine.getNumClips (ti);
            for (int ci = 0; ci < numClips; ++ci)
            {
                if (isClipSelected (ti, ci)) continue;
                if (clipRectForClip (ti, ci).intersects (rubberBandRect))
                    selectedClips.emplace_back (ti, ci);
            }
        }

        if (! selectedClips.empty())
        {
            const auto& primary = selectedClips.back();
            selectTrack (primary.first);
            selectedClip = primary.second;
        }
    }

    int64_t totalVisibleTicks() const noexcept
    {
        int64_t maxEnd = MidiClip::kPPQ * 4 * 4;
        for (int ti = 0; ti < engine.getNumTracks(); ++ti)
            for (int ci = 0; ci < engine.getNumClips (ti); ++ci)
            {
                const auto info = engine.getClipInfo (ti, ci);
                maxEnd = juce::jmax (maxEnd, info.endTick());
            }
        return juce::jmax (maxEnd * 2, MidiClip::kPPQ * 4 * 32);
    }

    //==========================================================================
    //  Scrollbars
    //==========================================================================
    /** Set the selected track index and update the SfzPlayer's live input channel mask.
     *  If the selected track is an SF2/SFZ track, its FluidSynth channel receives
     *  live controller (ch-1) input.  Any other track type clears the mask (silence). */
    void selectTrack (int idx)
    {
        selectedTrack = idx;
        inspector.setSelectedTrack (idx);

        uint16_t mask = 0;
        TrackType type = TrackType::MainSlice;
        bool isSfzInstrument = false;
        bool hasSelection = juce::isPositiveAndBelow (idx, engine.getNumTracks());

        int liveCh = 0;  // 0 = disabled (SfPlayer handles its own mask)
        int assignedChannel1Based = -1;
        int assignedPresetBank = -1, assignedPresetProgram = -1;

        if (hasSelection)
        {
            const auto info = engine.getTrackInfo (idx);
            type = info.type;
            isSfzInstrument = info.isSfzInstrument;
            switch (info.type)
            {
                case TrackType::MainSlice:
                    liveCh = 1;  // slicer always responds on ch 1
                    break;
                case TrackType::ChromaticSlice:
                case TrackType::Granular:
                    liveCh = info.midiChannel + 1;  // stored 0-based
                    break;
                case TrackType::SfPlayer:
                    liveCh = 0;  // SfPlayer uses liveInputChannelMask instead
                    if (info.midiChannel >= 0 && info.midiChannel < 16)
                    {
                        mask = (uint16_t)(1u << info.midiChannel);
                        assignedChannel1Based = info.midiChannel + 1;
                    }
                    if (! isSfzInstrument)
                    {
                        // The track's own preset link (set wherever it was
                        // assigned — e.g. TrackInspector's PART dropdown),
                        // not Sf2ProgramGrid's separate channel map.
                        assignedPresetBank    = info.preset.bank;
                        assignedPresetProgram = info.preset.preset;
                    }
                    break;
            }
        }

        engine.setSelectedLiveChannel (liveCh);
        engine.setSelectedSfLiveChannels (mask);

        // Deliberately NOT touching engine.setRecordingTrack() here. Record-arm
        // is independent, explicit per-track state (toggled via TrackHeaderStrip's
        // R dot or TrackInspector's record button) — it used to be silently
        // re-pointed at whatever track got selected, so just clicking a track to
        // inspect it would re-arm recording onto it with no warning. Selecting a
        // track for viewing must never change what's armed to record.

        // Authoritative live-routing target for PluginProcessor::processBlock
        // (see SequencerEngine::getSelectedLiveTarget() / setMidiRouteMode()'s
        // comment on ArrangeView::selectTrack). The accessors above are
        // legacy/vestigial and do NOT feed getSelectedLiveTarget() — without
        // this call selectedLiveTarget never leaves its {none, 0} default, so
        // channel-1 live notes are never re-stamped to the selected track's
        // engine/channel no matter what's highlighted in the Arranger.
        engine.setSelectedTrack (hasSelection ? idx : -1);

        if (onTrackTypeSelected)
            onTrackTypeSelected (type, hasSelection, isSfzInstrument, assignedChannel1Based,
                                  assignedPresetBank, assignedPresetProgram);
    }

    static void styleScrollBar (juce::ScrollBar& sb)
    {
        const auto& theme = getTheme();
        sb.setColour (juce::ScrollBar::backgroundColourId, theme.waveformBg);
        sb.setColour (juce::ScrollBar::thumbColourId,      theme.foreground.withAlpha (0.28f));
        sb.setColour (juce::ScrollBar::trackColourId,      theme.button.withAlpha (0.45f));
    }

    void updateScrollRanges()
    {
        // Horizontal
        const double totalW = totalVisibleTicks() * pixelsPerTick;
        hScroll.setRangeLimits (0.0, totalW);
        hScroll.setCurrentRange (scrollX,
                                 scrollX + clipGridBounds.getWidth(),
                                 juce::dontSendNotification);

        // Vertical
        const int totalH = trackStrip.getVisibleTrackCount() * trackH;
        const int viewH  = clipGridBounds.getHeight();
        scrollY = juce::jlimit (0, juce::jmax (0, totalH - viewH), scrollY);
        trackStrip.setScrollY (scrollY);
        vScroll.setRangeLimits (0.0, (double)juce::jmax (viewH, totalH));
        vScroll.setCurrentRange ((double)scrollY, (double)(scrollY + viewH),
                                 juce::dontSendNotification);

        // Scrolling/zooming can slide a clip out from under (or into) the
        // cursor without the mouse itself moving, so re-run the hover hit
        // test against wherever the mouse actually is whenever the visible
        // range changes.
        updateHoverHandle (getMouseXYRelative());
    }

    void scrollBarMoved (juce::ScrollBar* sb, double newRangeStart) override
    {
        if (sb == &hScroll)
            scrollX = newRangeStart;
        else
        {
            scrollY = (int) newRangeStart;
            trackStrip.setScrollY (scrollY);
        }
        updateHoverHandle (getMouseXYRelative());
        repaint();
    }

    //==========================================================================
    //  Tool
    //==========================================================================
    /** Switches the active clip-grid tool — from the right-click "Tool"
     *  submenu, a keyboard shortcut (S/D/E/K/G), or eventually a toolbar.
     *  Mirrors PianoRollComponent::setActiveTool()'s immediate-feedback
     *  pattern: apply the tool's cursor right away rather than waiting for
     *  the next mouseMove. */
    void setActiveTool (Tool t)
    {
        currentTool = t;
        setMouseCursor (toolCursorFor (t));

        arrangerButtons[1].setToggleState (t == Tool::Select, juce::dontSendNotification);
        arrangerButtons[2].setToggleState (t == Tool::Draw,   juce::dontSendNotification);
        arrangerButtons[3].setToggleState (t == Tool::Erase,  juce::dontSendNotification);
        arrangerButtons[4].setToggleState (t == Tool::Split,  juce::dontSendNotification);
        arrangerButtons[5].setToggleState (t == Tool::Glue,   juce::dontSendNotification);
        repaint();
    }

    //==========================================================================
    //  Cursor
    //==========================================================================
    /** Builds an actual mouse cursor out of the same ToolIcons glyph shown on
     *  the right-click Tool submenu, so the OS cursor over the clip grid always
     *  shows which tool is active — mirrors PianoRollComponent::makeToolCursor(). */
    static juce::MouseCursor makeToolCursor (Tool tool)
    {
        constexpr int size = 32;
        juce::Image img (juce::Image::ARGB, size, size, true);
        juce::Graphics g (img);

        // Same fixed box for every stamp below (outline pass + fill pass) so
        // position-anchored glyphs (e.g. the Select arrow) don't desync
        // between passes and warp out of shape.
        const auto b = juce::Rectangle<float> (2.0f, 2.0f, (float) size - 4.0f, (float) size - 4.0f);
        const auto kind = static_cast<ToolIcons::Kind> (static_cast<int> (tool));

        static const int offs[][2] = { {-1,0}, {1,0}, {0,-1}, {0,1}, {-1,-1}, {1,-1}, {-1,1}, {1,1} };
        for (auto& o : offs)
        {
            juce::Graphics::ScopedSaveState save (g);
            g.addTransform (juce::AffineTransform::translation ((float) o[0], (float) o[1]));
            ToolIcons::draw (g, kind, b, juce::Colours::black);
        }
        ToolIcons::draw (g, kind, b, juce::Colours::white);

        // Hotspot: the "business end" of each glyph — Erase/Split/Glue have
        // no single sharp point, so their hotspot is just the icon's centre.
        int hx = size / 2, hy = size / 2;
        switch (tool)
        {
            case Tool::Select: hx = (int) (size * 0.22f); hy = (int) (size * 0.10f); break;
            case Tool::Draw:   hx = (int) (size * 0.25f); hy = (int) (size * 0.82f); break;
            case Tool::Split:  hy = (int) (size * 0.19f); break;
            default: break;
        }
        return juce::MouseCursor (img, hx, hy);
    }

    /** Cached per-tool cursors — built once, since makeToolCursor() rasterises
     *  an image and mouseMove fires far too often to redo that every call. */
    static const juce::MouseCursor& toolCursorFor (Tool t)
    {
        static const juce::MouseCursor cursors[] = {
            makeToolCursor (Tool::Select), makeToolCursor (Tool::Draw), makeToolCursor (Tool::Erase),
            makeToolCursor (Tool::Split),  makeToolCursor (Tool::Glue)
        };
        return cursors[(int) t];
    }

    void updateCursor (const juce::MouseEvent& e)
    {
        if (dragMode == DragMode::ResizeRight)
        { setMouseCursor (juce::MouseCursor::LeftRightResizeCursor); return; }
        if (dragMode == DragMode::MoveClip)
        { setMouseCursor (juce::MouseCursor::DraggingHandCursor); return; }
        if (rulerDrag == RulerDrag::DragLoopStart || rulerDrag == RulerDrag::DragLoopEnd)
        { setMouseCursor (juce::MouseCursor::LeftRightResizeCursor); return; }

        if (rulerBounds.contains (e.getPosition())
            && loopStart >= 0 && loopEnd > loopStart
            && (isNearLoopMarker (e.x, loopStart) || isNearLoopMarker (e.x, loopEnd)))
        { setMouseCursor (juce::MouseCursor::LeftRightResizeCursor); return; }

        if (clipGridBounds.contains (e.getPosition()))
        {
            const int trackIdx = trackFromY (e.y);
            if (juce::isPositiveAndBelow (trackIdx, engine.getNumTracks()))
            {
                // Non-Select tools act with a single click rather than
                // move/resize, so signal that with the tool's own cursor
                // for the whole grid instead of the Select-tool hover cues.
                if (currentTool != Tool::Select)
                {
                    setMouseCursor (toolCursorFor (currentTool));
                    return;
                }

                for (int ci = 0; ci < engine.getNumClips (trackIdx); ++ci)
                {
                    const auto clipR = clipRectForClip (trackIdx, ci);
                    if (clipR.contains (e.getPosition()))
                    {
                        if (e.x >= clipR.getRight() - kResizeZone)
                            setMouseCursor (juce::MouseCursor::LeftRightResizeCursor);
                        else
                            setMouseCursor (juce::MouseCursor::DraggingHandCursor);
                        return;
                    }
                }
                // Over empty track space — show pencil / crosshair to signal clip creation
                setMouseCursor (juce::MouseCursor::CrosshairCursor);
                return;
            }
        }
        setMouseCursor (juce::MouseCursor::NormalCursor);
    }

    /** Recomputes hoverTrack/hoverClip from the current mouse position and
     *  repaints if they changed. Only unselected clips get a hover entry —
     *  a selected clip's handle is already fully visible, so there's
     *  nothing for the hover preview to add there. */
    void updateHoverHandle (juce::Point<int> pos)
    {
        int newHoverTrack = -1, newHoverClip = -1;

        if (currentTool == Tool::Select && clipGridBounds.contains (pos))
        {
            const int trackIdx = trackFromY (pos.y);
            if (juce::isPositiveAndBelow (trackIdx, engine.getNumTracks()))
            {
                const int numClips = engine.getNumClips (trackIdx);
                for (int ci = 0; ci < numClips; ++ci)
                {
                    const auto clipR = clipRectForClip (trackIdx, ci);
                    if (clipR.contains (pos)
                        && pos.x >= clipR.getRight() - kResizeZone
                        && ! isClipSelected (trackIdx, ci))
                    {
                        newHoverTrack = trackIdx;
                        newHoverClip  = ci;
                        break;
                    }
                }
            }
        }

        setHoverHandle (newHoverTrack, newHoverClip);
    }

    void setHoverHandle (int trackIdx, int clipIdx)
    {
        if (trackIdx == hoverTrack && clipIdx == hoverClip) return;
        hoverTrack = trackIdx;
        hoverClip  = clipIdx;
        repaint();
    }

    //==========================================================================
    //  Context menus
    //==========================================================================
    void showContextMenu (int trackIdx, int clipIdx, const juce::MouseEvent& e)
    {
        const bool validTrack = juce::isPositiveAndBelow (trackIdx, engine.getNumTracks());
        const SequencerTrackInfo info = validTrack ? engine.getTrackInfo (trackIdx)
                                                    : SequencerTrackInfo{};
        const bool onClip = validTrack && (clipIdx >= 0);
        const MidiClip* menuClip = onClip ? engine.getClip (trackIdx, clipIdx) : nullptr;
        const bool clipReversed  = menuClip != nullptr && menuClip->isReversed();
        juce::PopupMenu m;

        // Tool submenu — same entry as PianoRollComponent's clip/note-grid
        // right-click menu, so switching tools works the same way in both views.
        // Icons come from the shared ToolIcons.h glyph set so the two menus
        // are visually identical, not just structurally the same.
        juce::PopupMenu toolMenu;
        const auto toolIconColour = findColour (juce::TextButton::textColourOffId);
        auto addToolItem = [&] (int itemId, const juce::String& text, Tool tool)
        {
            juce::PopupMenu::Item item;
            item.itemID   = itemId;
            item.text     = text;
            item.isTicked = (currentTool == tool);
            item.setImage (ToolIcons::makeMenuIcon (static_cast<ToolIcons::Kind> (static_cast<int> (tool)),
                                                     toolIconColour));
            toolMenu.addItem (item);
        };
        addToolItem (30, "Select (S)", Tool::Select);
        addToolItem (31, "Draw (D)",   Tool::Draw);
        addToolItem (32, "Erase (E)",  Tool::Erase);
        addToolItem (33, "Split (K)",  Tool::Split);
        addToolItem (34, "Glue (G)",   Tool::Glue);
        m.addSubMenu ("Tool", toolMenu);

        // Track/clip-specific items only make sense when the click landed
        // on an actual track row — right-clicking empty space below the
        // last track (or with no tracks at all) still opens the menu, just
        // scoped down to the Tool submenu above.
        if (validTrack)
        {
            m.addSeparator();

            if (onClip)
            {
                m.addItem (1, "Open in piano roll");
                m.addSeparator();
                m.addItem (8, "Repeat clip");
                m.addItem (4, "Duplicate to next track");
                m.addSeparator();
                m.addItem (9,  "Reverse clip (R)", true, clipReversed);
                m.addItem (10, "Bake reverse into notes", clipReversed);
                m.addSeparator();
                m.addItem (2, info.enabled ? "Mute track" : "Unmute track");
                m.addItem (3, "Clear clip");
                m.addItem (6, "Delete clip");
                m.addSeparator();
                m.addItem (5, "Set loop to clip length");
            }
            else
            {
                m.addItem (2, info.enabled ? "Mute track" : "Unmute track");
            }

            if (info.type == TrackType::NetworkMidi)
            {
                m.addSeparator();
                if (! info.networkMidiIsChild)
                    m.addItem (40, "Add Network MIDI child");
                m.addItem (41, "Delete Network MIDI track");
            }
        }

        m.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (juce::Rectangle<int> (e.getScreenX(), e.getScreenY(), 1, 1)),
            [this, trackIdx, clipIdx, info, onClip] (int result)
            {
                switch (result)
                {
                    case 1:
                        selectTrack (trackIdx);
                        selectedClip  = clipIdx;
                        trackStrip.setSelectedTrack (trackIdx);
                        if (onClipDoubleClicked) onClipDoubleClicked (trackIdx, clipIdx);
                        break;
                    case 2:
                        engine.setTrackEnabled (trackIdx, ! info.enabled);
                        break;
                    case 3:
                        if (MidiClip* c = engine.getClip (trackIdx, clipIdx))
                            c->clear();
                        break;
                    case 4:
                        duplicateClipToNextTrack (trackIdx, clipIdx);
                        break;
                    case 5:
                    {
                        const auto ci = engine.getClipInfo (trackIdx, clipIdx);
                        loopStart = ci.startTick;
                        loopEnd   = ci.endTick();
                        break;
                    }
                    case 6:
                        engine.removeClip (trackIdx, clipIdx);
                        if (selectedTrack == trackIdx && selectedClip == clipIdx)
                            selectedClip = 0;
                        break;
                    case 7:
                        if (onTrackRenameRequested)
                            onTrackRenameRequested (trackIdx);
                        break;
                    case 40:
                    {
                        const int child = engine.addNetworkMidiChild (trackIdx);
                        if (child >= 0)
                        {
                            selectTrack (child);
                            trackStrip.setSelectedTrack (child);
                        }
                        break;
                    }
                    case 41:
                        if (engine.removeNetworkMidiTrack (trackIdx))
                        {
                            selectedTrack = -1;
                            selectedClip = 0;
                            trackStrip.setSelectedTrack (-1);
                        }
                        break;
                    case 8:  // Repeat clip
                    {
                        MidiClip* src = engine.getClip (trackIdx, clipIdx);
                        if (src)
                        {
                            const auto srcInfo = engine.getClipInfo (trackIdx, clipIdx);
                            juce::Array<MidiNote> notes;
                            { const juce::ScopedReadLock sl (src->getLock()); notes = src->getNotes(); }
                            for (int rep = 1; rep <= 1; ++rep)
                            {
                                const int64_t start = srcInfo.startTick + srcInfo.lengthTicks * rep;
                                const int newIdx = engine.addClip (trackIdx, start, srcInfo.lengthTicks);
                                if (MidiClip* dst = engine.getClip (trackIdx, newIdx))
                                {
                                    dst->setNotes (notes);
                                    dst->setReversed (src->isReversed());
                                }
                            }
                        }
                        break;
                    }
                    case 9:  toggleClipReverse (trackIdx, clipIdx); break;
                    case 10: bakeClipReverse   (trackIdx, clipIdx); break;
                    case 30: setActiveTool (Tool::Select); break;
                    case 31: setActiveTool (Tool::Draw);   break;
                    case 32: setActiveTool (Tool::Erase);  break;
                    case 33: setActiveTool (Tool::Split);  break;
                    case 34: setActiveTool (Tool::Glue);   break;
                    default: break;
                }
                repaint(); trackStrip.repaint();
            });
    }

    /** Right-click menu for Audio-type tracks. Deliberately a distinct,
     *  much smaller menu than showContextMenu() above — an audio clip is a
     *  recorded file, not editable note data, so none of the MIDI menu's
     *  "Open in piano roll" / "Repeat clip" / "Clear clip" items apply. */
    void showAudioClipContextMenu (int trackIdx, int clipIdx, const juce::MouseEvent& e)
    {
        const bool validTrack = juce::isPositiveAndBelow (trackIdx, engine.getNumTracks());
        const SequencerTrackInfo info = validTrack ? engine.getTrackInfo (trackIdx)
                                                    : SequencerTrackInfo{};
        const bool onClip = validTrack && (clipIdx >= 0);
        const AudioClip clip = onClip ? engine.getAudioClip (trackIdx, clipIdx) : AudioClip{};

        juce::PopupMenu m;
        if (validTrack)
        {
            if (onClip)
            {
               #if JUCE_MAC
                m.addItem (1, "Show recording in Finder");
               #elif JUCE_WINDOWS
                m.addItem (1, "Show recording in Explorer");
               #else
                m.addItem (1, "Show recording in file manager");
               #endif
                m.addItem (2, "Delete clip");
                m.addSeparator();
            }
            m.addItem (3, info.enabled ? "Mute track" : "Unmute track");
        }

        m.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (juce::Rectangle<int> (e.getScreenX(), e.getScreenY(), 1, 1)),
            [this, trackIdx, clipIdx, info, onClip, clip] (int result)
            {
                switch (result)
                {
                    case 1:
                        if (onClip)
                        {
                            const juce::File f (clip.filePath);
                            if (f.existsAsFile()) f.revealToUser();
                        }
                        break;
                    case 2:
                        if (onClip)
                        {
                            engine.removeAudioClip (trackIdx, clipIdx);
                            if (selectedAudioTrack == trackIdx && selectedAudioClipIdx == clipIdx)
                                selectedAudioClipIdx = -1;
                        }
                        break;
                    case 3:
                        engine.setTrackEnabled (trackIdx, ! info.enabled);
                        break;
                    default: break;
                }
                repaint(); trackStrip.repaint();
            });
    }

    void duplicateClipToNextTrack (int srcTrack, int srcClipIdx)
    {
        const int dstTrack = srcTrack + 1;
        MidiClip* src = engine.getClip (srcTrack, srcClipIdx);
        if (! src || dstTrack >= engine.getNumTracks()) return;
        const auto srcInfo = engine.getClipInfo (srcTrack, srcClipIdx);
        // Add a new clip on the destination track at the same start position
        const int newIdx = engine.addClip (dstTrack, srcInfo.startTick, srcInfo.lengthTicks);
        MidiClip* dst = engine.getClip (dstTrack, newIdx);
        if (! dst) return;
        const juce::ScopedReadLock sl (src->getLock());
        dst->setNotes (src->getNotes());
        dst->setReversed (src->isReversed());
        repaint();
    }

    /** Non-destructive clip reverse (R): the clip's notes are untouched and the
        sequencer plays them mirrored across the clip. Toggle again to undo. */
    void toggleClipReverse (int trackIdx, int clipIdx)
    {
        if (const MidiClip* c = engine.getClip (trackIdx, clipIdx))
            engine.setClipReversed (trackIdx, clipIdx, ! c->isReversed());
        repaint(); trackStrip.repaint();
    }

    /** Rewrites a reversed clip's notes into their mirrored positions and clears the
        flag, so the clip sounds exactly the same but now holds the reversed notes
        (and can be edited, split or exported as such). Both changes happen under
        one write lock, so the audio thread never sees half of it. */
    void bakeClipReverse (int trackIdx, int clipIdx)
    {
        MidiClip* c = engine.getClip (trackIdx, clipIdx);
        if (c == nullptr || ! c->isReversed()) return;
        {
            const juce::ScopedWriteLock wl (c->getLock());
            c->setNotes (MidiClip::mirrored (c->getNotes(), 0, c->getLengthTicks()));
            c->setReversed (false);
        }
        engine.requestNoteFlush();
        repaint(); trackStrip.repaint();
    }

    //==========================================================================
    //  Tool handlers — clip-grid equivalents of PianoRollComponent's
    //  Draw/Erase/Split/Glue handlers, operating on whole clips.
    //==========================================================================
    /** Starts a drawn clip: the clip isn't created yet — mouseDrag grows
     *  drawLenTicks live as the user drags right, and mouseUp commits it at
     *  whatever length that ended up at (floored to 1 bar for a plain
     *  click with no real drag, matching the double-click-to-create
     *  shortcut's clip length). */
    void handleDrawClipDown (int trackIdx, const juce::MouseEvent& e)
    {
        drawStartTick = snapTick (xToTick (e.x));
        drawLenTicks  = MidiClip::kPPQ * 4;   // 1-bar floor while not yet dragged
        dragMode  = DragMode::DrawClip;
        dragTrack = trackIdx;
    }

    void handleEraseClipDown (int trackIdx, int clipIdx)
    {
        engine.removeClip (trackIdx, clipIdx);
        if (selectedTrack == trackIdx && selectedClip == clipIdx)
            selectedClip = 0;
    }

    /** Cuts the clicked clip into two clips at the click point: the original
     *  clip is shortened in place, and a new clip is created for the tail,
     *  each keeping only the notes (re-based to their own clip-local ticks)
     *  that fall on their side of the cut. No-ops if the click lands too
     *  close to either end to leave two clips with positive length. */
    void handleSplitClipDown (int trackIdx, int clipIdx, const juce::MouseEvent& e)
    {
        MidiClip* clip = engine.getClip (trackIdx, clipIdx);
        if (! clip) return;

        const auto info = engine.getClipInfo (trackIdx, clipIdx);
        const int64_t cutTick = snapTick (xToTick (e.x));
        const int64_t cutOffsetInClip = cutTick - info.startTick;
        if (cutOffsetInClip <= 0 || cutOffsetInClip >= info.lengthTicks)
            return;   // click wasn't inside this clip's body

        juce::Array<MidiNote> headNotes, tailNotes;
        {
            const juce::ScopedReadLock sl (clip->getLock());
            for (const auto& n : clip->getNotes())
            {
                if (n.startTick < cutOffsetInClip)
                    headNotes.add (n);
                else
                {
                    MidiNote moved = n;
                    moved.startTick -= cutOffsetInClip;
                    tailNotes.add (moved);
                }
            }
        }

        const int64_t tailLen = info.lengthTicks - cutOffsetInClip;
        const int tailIdx = engine.addClip (trackIdx, cutTick, tailLen);
        if (MidiClip* tail = engine.getClip (trackIdx, tailIdx))
            tail->setNotes (tailNotes);

        engine.setClipLengthTicks (trackIdx, clipIdx, cutOffsetInClip);
        clip->setNotes (headNotes);

        selectTrack (trackIdx);
        selectedClip = clipIdx;
    }

    /** Merges the clicked clip with the next clip on the same track (the
     *  clip with the lowest startTick that is >= this clip's end), extending
     *  the clicked clip to cover both and re-basing the merged-in clip's
     *  notes by its start offset relative to the clicked clip. No-ops if
     *  there's no next clip on the track. */
    void handleGlueClipDown (int trackIdx, int clipIdx)
    {
        MidiClip* clip = engine.getClip (trackIdx, clipIdx);
        if (! clip) return;
        const auto info = engine.getClipInfo (trackIdx, clipIdx);

        int nextIdx = -1;
        int64_t nextStart = std::numeric_limits<int64_t>::max();
        const int numClips = engine.getNumClips (trackIdx);
        for (int ci = 0; ci < numClips; ++ci)
        {
            if (ci == clipIdx) continue;
            const auto ci_info = engine.getClipInfo (trackIdx, ci);
            if (ci_info.startTick >= info.endTick() && ci_info.startTick < nextStart)
            {
                nextStart = ci_info.startTick;
                nextIdx   = ci;
            }
        }
        if (nextIdx < 0) return;   // nothing to glue to

        MidiClip* next = engine.getClip (trackIdx, nextIdx);
        if (! next) return;
        const auto nextInfo = engine.getClipInfo (trackIdx, nextIdx);
        const int64_t offset = nextInfo.startTick - info.startTick;

        juce::Array<MidiNote> merged;
        {
            const juce::ScopedReadLock sl (clip->getLock());
            merged = clip->getNotes();
        }
        {
            const juce::ScopedReadLock sl (next->getLock());
            for (const auto& n : next->getNotes())
            {
                MidiNote moved = n;
                moved.startTick += offset;
                merged.add (moved);
            }
        }

        engine.setClipLengthTicks (trackIdx, clipIdx, offset + nextInfo.lengthTicks);
        clip->setNotes (merged);
        engine.removeClip (trackIdx, nextIdx);

        // If the removed clip's index was below ours, the clicked clip's own
        // index has now shifted down by one to fill the gap.
        selectTrack (trackIdx);
        selectedClip = (nextIdx < clipIdx) ? clipIdx - 1 : clipIdx;
    }

    //==========================================================================
    //  Painting
    //==========================================================================
    int leftPanelW() const noexcept
    {
        return inspectorVisible ? kLeftW : kStripW;
    }

    //==========================================================================
    //  Docked toolbar (quantize + edit controls)
    //
    //  Occupies the top-left panel: the area above the inspector / track strip
    //  and left of the mini arranger + ruler, so it is as tall as the mini
    //  arranger plus the ruler (expanded or collapsed) and as wide as the left
    //  columns. Two layouts:
    //    wide   (inspector open,  412px): QUANTIZE row + EDIT row, with labels
    //    narrow (inspector closed, 196px): three compact rows, no labels
    //  Layout and painting share dockedRowBounds() so they never disagree.
    //==========================================================================
    /** Built from explicit UTF-8 bytes (U+2212 MINUS SIGN) so the label does not
     *  depend on the compiler's source charset - a bare "−" in a string literal
     *  shows up as mojibake ("â??") when MSVC reads the file as ANSI. */
    static juce::String miniToggleLabel (bool expanded)
    {
        return expanded ? juce::String (juce::CharPointer_UTF8 ("MINI \xE2\x88\x92"))
                        : juce::String ("MINI +");
    }

    /** Clip grid / empty lane colour: one step darker than the track header
     *  column (TrackHeaderStrip lifts its own background), so the two read as
     *  separate surfaces instead of running together. */
    juce::Colour gridBackground() const
    {
        return getTheme().waveformBg.darker (0.35f);
    }

    juce::Rectangle<int> dockedToolbarBounds() const noexcept
    {
        const int topY = (transport.isFloating() ? 0 : kTransportH) + 3;
        return { 3, topY, leftPanelW(), miniArrangerHeight() + kRulerH };
    }

    bool dockedToolbarNarrow() const noexcept { return ! inspectorVisible; }

    static constexpr int kDockedLabelW = 64;   // wide layout only

    /** Mini arranger expanded -> the panel is ~108px tall, which leaves a lot of
     *  spare room; the layout spends it on taller rows and more air. */
    bool dockedToolbarTall() const noexcept { return dockedToolbarBounds().getHeight() >= 90; }

    int dockedBtnGap() const noexcept
    {
        return dockedToolbarTall() ? (dockedToolbarNarrow() ? 3 : 4) : 2;
    }

    juce::Rectangle<int> dockedRowBounds (int row) const noexcept
    {
        const bool narrow = dockedToolbarNarrow();
        const bool tall   = dockedToolbarTall();
        const int numRows = narrow ? 3 : 2;
        const int gapY    = narrow ? (tall ? 6 : 2) : (tall ? 10 : 5);   // wide rows leave room for their frames
        const int padX    = (narrow ? 6 : 10) + (tall ? 2 : 0);
        const int padY    = tall ? 12 : 3;
        const int maxH    = narrow ? (tall ? 30 : 26) : (tall ? 38 : 30);
        const auto inner  = dockedToolbarBounds().reduced (padX, padY);
        const int rowH    = juce::jlimit (14, maxH,
                                          (inner.getHeight() - gapY * (numRows - 1)) / numRows);
        auto block = inner.withSizeKeepingCentre (inner.getWidth(), rowH * numRows + gapY * (numRows - 1));
        block.removeFromTop (row * (rowH + gapY));
        return block.removeFromTop (rowH);
    }

    /** Places `items` left-to-right across `row`, widths proportional to their
     *  weights; the last item absorbs rounding so the row ends flush. */
    static void layoutRow (juce::Rectangle<int> row, int gap,
                           std::initializer_list<std::pair<juce::Component*, int>> items)
    {
        int totalWeight = 0;
        for (auto& it : items) totalWeight += it.second;
        const int avail = row.getWidth() - gap * ((int) items.size() - 1);
        int x = row.getX(), n = 0;
        for (auto& it : items)
        {
            const bool last = (++n == (int) items.size());
            const int w = last ? juce::jmax (0, row.getRight() - x)
                               : avail * it.second / totalWeight;
            it.first->setBounds (x, row.getY(), w, row.getHeight());
            x += w + gap;
        }
    }

    /** One font size for every button in the docked toolbar. The LookAndFeel's
     *  default is height-based and tops out at 10pt below 22px, which is too
     *  small here (and differs from the 13pt the old header used), so size it
     *  from the row height instead. */
    void applyDockedFontSize (int rowH)
    {
        const double size = rowH >= 34 ? 14.0 : rowH >= 28 ? 13.0 : rowH >= 22 ? 12.0 : 11.0;
        for (auto& b : quantizeButtons)  b.getProperties().set ("transportFontSize", size);
        for (auto& b : arrangerButtons)  b.getProperties().set ("transportFontSize", size);
        miniArrangerToggleButton.getProperties().set ("transportFontSize", size);
    }

    void layoutDockedToolbar()
    {
        applyDockedFontSize (dockedRowBounds (0).getHeight());
        const int gap = dockedBtnGap();
        auto& a = arrangerButtons;   // + CLIP, SELECT, DRAW, ERASE, SPLIT, GLUE, LOCK, INSPECTOR
        auto& q = quantizeButtons;

        auto quantRow = dockedRowBounds (0);
        if (! dockedToolbarNarrow())
            quantRow.removeFromLeft (kDockedLabelW);
        quantizeButtonsBounds = quantRow;
        layoutRow (quantRow, gap, { { &q[0], 1 }, { &q[1], 1 }, { &q[2], 1 },
                               { &q[3], 1 }, { &q[4], 1 }, { &q[5], 1 } });

        if (! dockedToolbarNarrow())
        {
            auto editRow = dockedRowBounds (1);
            editRow.removeFromLeft (kDockedLabelW);
            layoutRow (editRow, gap, { { &a[0], 44 }, { &a[1], 46 }, { &a[2], 38 }, { &a[3], 40 },
                                  { &a[4], 38 }, { &a[5], 34 }, { &a[6], 36 }, { &a[7], 62 } });
        }
        else
        {
            layoutRow (dockedRowBounds (1), gap, { { &a[0], 36 }, { &a[1], 32 }, { &a[2], 26 },
                                              { &a[3], 28 }, { &a[4], 26 }, { &a[5], 26 } });
            layoutRow (dockedRowBounds (2), gap, { { &a[6], 40 }, { &a[7], 70 } });
        }
    }

    void paintArrangeHeader (juce::Graphics& g) const
    {
        const auto& theme = getTheme();
        const auto panel = dockedToolbarBounds().withTrimmedBottom (4);
        g.setColour (theme.waveformBg);
        if (theme.isBench())
        {
            xivaSharp::fill (g, panel.toFloat(), theme.cornerRadius);
            g.setColour (theme.separator);
            xivaSharp::draw (g, panel.toFloat().reduced (0.5f), theme.cornerRadius, 1.0f);
        }
        else
        {
            g.fillRect (panel);
            g.setColour (theme.accent.withAlpha (0.8f));
            g.fillRect (panel.getX(), panel.getY(), 3, panel.getHeight());
        }

        // Frame the button clusters with the transport bar's own group border
        // (Base::Border, 1px, 4px radius, 2px clear of the buttons) - the same
        // treatment as the MIXER / ARRANGER / GLOBAL EQ switcher.
        const int framePad = dockedToolbarTall() ? 3 : 2;
        auto frame = [&g, framePad] (juce::Rectangle<int> r)
        {
            g.setColour (xiva::bench::Base::Border);
            xivaSharp::draw (g, r.expanded (framePad).toFloat().reduced (0.5f), 4.0f, 1.0f);
        };
        auto quantizeGroup = quantizeButtons[0].getBounds().getUnion (quantizeButtons[kNumQuantizeOptions - 1].getBounds());
        auto editGroup     = arrangerButtons[0].getBounds().getUnion (arrangerButtons[kNumArrangeTools - 1].getBounds());
        if (dockedToolbarNarrow())
        {
            // Three tight rows: one frame around the whole block
            frame (quantizeGroup.getUnion (editGroup).getUnion (arrangerButtons[kNumArrangeTools - 1].getBounds()));
            return;   // no room for captions; buttons carry their own labels/tooltips
        }
        frame (quantizeGroup);
        frame (editGroup);

        // Both row captions use the app font, bold, in the full foreground
        // colour - the same face and colour as the track name ("MAIN") in the
        // inspector (TrackInspector draws it with makeFont (.., true)).
        g.setColour (theme.foreground);
        g.setFont (XivaLookAndFeel::makeFont (13.0f, true));
        g.drawText ("QUANTIZE", dockedRowBounds (0).withWidth (kDockedLabelW),
                    juce::Justification::centredLeft, false);
        g.drawText ("EDIT", dockedRowBounds (1).withWidth (kDockedLabelW),
                    juce::Justification::centredLeft, false);
    }

    /** Draws the panel's bottom/right separators after every child has painted
     *  (Component::paintOverChildren runs after child paints, unlike paint()),
     *  so they stay visible on top of trackStrip / inspector. The bottom line
     *  is 2px, straddling the seam, so it reads as a border rather than a
     *  rounding artifact. */
    void paintOverChildren (juce::Graphics&) override {}   // card borders are drawn in paint()

    int miniArrangerHeight() const noexcept
    {
        return miniArrangerExpanded ? kMiniArrangerH : kMiniArrangerCollapsedH;
    }

    juce::Rectangle<int> miniTimelineBounds() const
    {
        return miniArrangerBounds.withX (clipGridBounds.getX())
                                 .withWidth (juce::jmax (1, clipGridBounds.getWidth()));
    }

    juce::Rectangle<float> miniViewportBounds() const
    {
        const auto timeline = miniTimelineBounds();
        const double totalW = juce::jmax (1.0, (double) totalVisibleTicks() * pixelsPerTick);
        const double viewW = juce::jmax (1, clipGridBounds.getWidth());
        const float w = (float) juce::jlimit (12.0, (double) timeline.getWidth(),
                                              timeline.getWidth() * viewW / totalW);
        const double maxScroll = juce::jmax (1.0, totalW - viewW);
        // Use the timeline grid's exact left edge as the bar-1 origin.
        // Avoid fractional/proportional rounding when the arrangement is at
        // its initial position so the viewport border sits exactly over bar 1.
        const float x = scrollX <= 0.5
                      ? (float) timeline.getX()
                      : (float) timeline.getX() + (float) ((timeline.getWidth() - w)
                          * juce::jlimit (0.0, 1.0, scrollX / maxScroll));
        return { x, (float) miniArrangerBounds.getY() + 3.0f, w,
                 (float) juce::jmax (1, miniArrangerBounds.getHeight() - 6) };
    }

    void paintMiniArranger (juce::Graphics& g) const
    {
        const auto& theme = getTheme();
        g.setColour (theme.waveformBg);
        g.fillRect (miniArrangerBounds);
        g.setColour (theme.separator);
        g.fillRect (miniArrangerBounds.getX(), miniArrangerBounds.getBottom() - 1,
                    miniArrangerBounds.getWidth(), 1);
        if (! miniArrangerExpanded)
            return;

        const auto timeline = miniTimelineBounds().reduced (0, 3);
        g.setColour (theme.header);
        g.fillRect (timeline);
        // One horizontal lane per track. The strip is deliberately taller than
        // a simple scrollbar so multi-track arrangements remain distinguishable.
        // Clip drawing is clipped to the overview area when there are many tracks.
        const double totalTicks = juce::jmax (1.0, (double) totalVisibleTicks());
        const int trackCount = juce::jmax (1, engine.getNumTracks());
        const int rowH = juce::jmax (1, timeline.getHeight() / trackCount);
        g.saveState();
        g.reduceClipRegion (timeline);
        for (int ti = 0; ti < engine.getNumTracks(); ++ti)
        {
            const auto track = engine.getTrackInfo (ti);
            const int count = engine.getNumClips (ti);
            const int y = timeline.getY() + ti * rowH;
            for (int ci = 0; ci < count; ++ci)
            {
                const auto clip = engine.getClipInfo (ti, ci);
                const double startTick = (double) clip.startTick;
                const double lenTick = juce::jmax (1.0, (double) clip.lengthTicks);
                const int x = timeline.getX() + (int) std::round (startTick / totalTicks * timeline.getWidth());
                const int w = juce::jmax (2, (int) std::round (lenTick / totalTicks * timeline.getWidth()));
                g.setColour (track.colour.withAlpha (0.8f));
                g.fillRect (x, y, w, juce::jmax (1, rowH - 1));
            }
        }
        g.restoreState();
        // inset 1.5 px so the outline's left side is not lost against the neighbouring column when the view
        // is at bar 1 (the box starts exactly on the grid's left edge there)
        const auto vp = miniViewportBounds().withTrimmedLeft (1.5f).withTrimmedRight (1.0f);
        g.setColour (theme.accent.withAlpha (0.16f));
        xivaSharp::fill (g, vp, 2.0f);
        g.setColour (theme.accent);
        xivaSharp::draw (g, vp, 2.0f, 1.5f);
        g.drawVerticalLine ((int) vp.getX() + 2, vp.getY() + 2, vp.getBottom() - 2);
        g.drawVerticalLine ((int) vp.getRight() - 2, vp.getY() + 2, vp.getBottom() - 2);
    }

    void paintRuler (juce::Graphics& g) const
    {
        // Ruler content is horizontally scrolled; keep it out of the fixed
        // ARRANGE header when loop markers move beyond the visible timeline.
        g.saveState();
        g.reduceClipRegion (rulerBounds);

        const auto& theme = getTheme();

        // Background
        g.setColour (theme.header);
        g.fillRect (rulerBounds);

        // Bottom border
        g.setColour (theme.separator);
        g.fillRect (rulerBounds.getX(), rulerBounds.getBottom() - 1,
                    rulerBounds.getWidth(), 1);

        // Loop region shading inside ruler — a loop range can be set (e.g.
        // from the transport's L/R locators) without looping actually being
        // switched on, so this should only paint while the engine is
        // actually looping, not merely whenever a range happens to exist.
        if (engine.isLooping() && loopStart >= 0 && loopEnd > loopStart)
        {
            const float lx = tickToX (loopStart);
            const float rx = tickToX (loopEnd);
            g.setColour (theme.accent.withAlpha (0.85f));
            xivaSharp::fill (g, lx, (float) rulerBounds.getY() + 2.0f, rx - lx, 5.0f, 2.5f);
            g.setColour (theme.accent.withAlpha (0.55f));
            g.fillRect (lx, (float) rulerBounds.getY(), 1.0f, (float) rulerBounds.getHeight());
            g.fillRect (rx - 1.0f, (float) rulerBounds.getY(), 1.0f, (float) rulerBounds.getHeight());
        }

        const int64_t ppq    = MidiClip::kPPQ;
        const int64_t barLen = ppq * 4;
        const int     gx     = clipGridBounds.getX();
        const int     gw     = clipGridBounds.getWidth();
        const int64_t total  = totalVisibleTicks();

        // Decide beat/bar visibility based on zoom
        const double pxPerBar  = barLen * pixelsPerTick;
        const double pxPerBeat = ppq  * pixelsPerTick;
        const bool showBeats   = pxPerBeat >= 6.0;

        // Beat ticks — same opacity+width scheme as paintGridLines (bars:
        // 2px, theme.separator at 95% alpha; beats: 1px, theme.gridLine at
        // 90% alpha) rather than the old height-based bar/beat distinction.
        // The stronger beat contrast keeps the grid legible on the true-black
        // Metro canvas while preserving the brighter bar hierarchy.
        if (showBeats)
        {
            const int64_t firstBeat = (int64_t)(scrollX / (pixelsPerTick * ppq));
            const int64_t lastBeat  = firstBeat + (int64_t)(gw / (pixelsPerTick * ppq)) + 2;
            for (int64_t b = firstBeat; b <= lastBeat && b * ppq <= total; ++b)
            {
                const int x = gx + (int)((b * ppq) * pixelsPerTick - scrollX);
                if (x < gx || x > gx + gw) continue;
                const bool isBar = (b % 4 == 0);
                g.setColour (isBar ? theme.separator.withAlpha (0.95f)
                                    : theme.gridLine.withAlpha (0.90f));
                g.fillRect (x, rulerBounds.getY(), isBar ? 2 : 1, rulerBounds.getHeight());
            }
        }

        // Quantize increments — use the same live snap resolution as clip
        // editing and the track grid.  These shorter marks begin at the
        // ruler's lower edge so bars/beats remain visually dominant while
        // the ruler still communicates the selected quantize interval.
        const int64_t snap = currentSnapTicks();
        if (snap > 0 && pixelsPerTick * (double) snap > 4.0)
        {
            const int tickHeight = juce::jmax (4, rulerBounds.getHeight() / 3);
            const int tickTop    = rulerBounds.getBottom() - tickHeight;
            const int64_t firstSnap = (int64_t)(scrollX / (pixelsPerTick * (double) snap)) * snap;

            g.setColour (theme.gridLine.withAlpha (0.68f));
            for (int64_t t = firstSnap; t <= total; t += snap)
            {
                if (t % ppq == 0) continue; // beat/bar line already drawn above
                const int x = gx + (int)(t * pixelsPerTick - scrollX);
                if (x > gx + gw) break;
                if (x < gx) continue;
                g.fillRect (x, tickTop, 1, tickHeight);
            }
        }

        // Bar numbers — confined to the top half of the ruler row so the
        // loop L/R tags (bottom half, below) never draw on top of them.
        // Previously both were vertically centred across the full ruler
        // height, so an L tag at bar 1 (loopStart == 0 is the common case)
        // landed squarely on the "1" bar number, and any R tag landing near
        // a bar line did the same.
        // The loop bar occupies the top 2..7 px of the ruler, so the numbers start below it (they used to be
        // drawn on top of that orange bar); the L / R tags take the row under the numbers.
        const int loopBarBottom = 8;
        const int rulerTopH     = loopBarBottom + juce::jmax (14, (rulerBounds.getHeight() - loopBarBottom) / 2);
        const juce::Rectangle<int> barNumberBand (rulerBounds.getX(), rulerBounds.getY() + loopBarBottom,
                                                    rulerBounds.getWidth(), rulerTopH - loopBarBottom);
        g.setFont (juce::Font (14.f, juce::Font::bold));
        const int64_t firstBar = (int64_t)(scrollX / (pixelsPerTick * barLen));
        const int64_t lastBar  = firstBar + (int64_t)(gw / (pixelsPerTick * barLen)) + 2;
        for (int64_t bar = firstBar; bar <= lastBar && bar * barLen <= total; ++bar)
        {
            const int x = gx + (int)((bar * barLen) * pixelsPerTick - scrollX);
            if (x < gx || x > gx + gw) continue;
            g.setColour (theme.foreground.withAlpha (0.78f));
            g.drawText (juce::String (bar + 1),
                        x + 3, barNumberBand.getY(),
                        48, barNumberBand.getHeight(),
                        juce::Justification::centredLeft, false);
        }

        // Loop L / R labels — bottom half of the ruler row, directly under
        // where the bar numbers sit, so the two never overlap regardless of
        // how close a locator falls to a bar (or beat) line.
        if (loopStart >= 0 && loopEnd > loopStart)
        {
            const int loopLabelY = rulerBounds.getY() + rulerTopH;
            const int loopLabelH = rulerBounds.getHeight() - rulerTopH;
            const float lx = tickToX (loopStart);
            const float rx = tickToX (loopEnd);
            g.setFont (juce::Font (11.5f, juce::Font::bold));
            g.setColour (getTheme().accent.brighter (0.2f));

            // Loop band: tinted strip between the flags, draggable as a whole.
            {
                const int bx = juce::jmax ((int) lx, rulerBounds.getX());
                const int bw = juce::jmin ((int) rx, rulerBounds.getRight()) - bx;
                if (bw > 0)
                {
                    g.setColour (getTheme().accent.withAlpha (0.22f));
                    g.fillRect (bx, loopLabelY, bw, loopLabelH);
                }
            }

            // Solid flags with dark text, so they stay readable on top of the bar lines.
            // The line is kept 2 px inside the edge: at bar 1 it used to sit exactly on
            // the grid card's border and disappear.
            const auto flagColour = getTheme().accent.brighter (0.2f);
            auto drawFlag = [&] (const char* txt, int flagX)
            {
                const juce::Rectangle<int> r (flagX, loopLabelY + 1, 16, juce::jmax (8, loopLabelH - 2));
                g.setColour (flagColour);
                xivaSharp::fill (g, r.toFloat(), 2.0f);
                g.setColour (juce::Colours::black.withAlpha (0.85f));
                g.drawText (txt, r, juce::Justification::centred, false);
            };

            if (rulerBounds.contains ((int)lx, rulerBounds.getCentreY()))
            {
                const int lineX = juce::jmax ((int) lx, rulerBounds.getX() + 2);
                g.setColour (flagColour);
                g.fillRect (lineX, rulerBounds.getY(), 2, rulerBounds.getHeight());
                drawFlag ("L", lineX + 2);
            }

            if (rulerBounds.contains ((int)rx, rulerBounds.getCentreY()))
            {
                g.setColour (flagColour);
                g.fillRect ((int) rx, rulerBounds.getY(), 2, rulerBounds.getHeight());
                drawFlag ("R", (int) rx - 17);
            }
        }

        g.restoreState();
    }

    void paintTrackRows (juce::Graphics& g) const
    {
        const int n = engine.getNumTracks();
        for (const int i : trackStrip.getVisibleTracks())
        {
            const int rowTop = trackTopY (i);
            if (rowTop + trackH < clipGridBounds.getY()) continue;  // above view
            if (rowTop > clipGridBounds.getBottom()) break;          // below view
            paintOneTrack (g, i);
        }

        // Empty space below the last track never got a row painted above, but
        // the grid still needs to continue through it so it doesn't look
        // "gone" once you scroll (or zoom) past the end of the track list.
        const int contentBottom = trackTopY (n);
        if (contentBottom < clipGridBounds.getBottom())
        {
            const juce::Rectangle<int> emptyR (
                clipGridBounds.getX(),
                contentBottom,
                clipGridBounds.getWidth(),
                clipGridBounds.getBottom() - contentBottom);

            g.saveState();
            g.reduceClipRegion (clipGridBounds);

            const auto& theme = getTheme();
            g.setColour (gridBackground());
            g.fillRect (emptyR);

            paintGridLines (g, emptyR);

            g.restoreState();
        }
    }

    void paintLoopOverlay (juce::Graphics& g) const
    {
        // A loop range can be set (e.g. from the transport's L/R locators)
        // without looping actually being switched on — only paint this
        // overlay while the engine is actually looping.
        if (! engine.isLooping() || loopStart < 0 || loopEnd <= loopStart) return;
        const float lx = tickToX (loopStart);
        const float rx = tickToX (loopEnd);

        // The loop can extend beyond either side of the viewport. Clip all
        // overlay painting so it cannot bleed into the fixed track strip.
        g.saveState();
        g.reduceClipRegion (clipGridBounds);

        // XIVA-BENCH pass: no translucent wash across the track rows — a
        // solid fill there would just hide every clip underneath it, and a
        // wash is the one thing this pass is meant to remove. The loop
        // range instead reads as full-opacity boundary lines at the loop's
        // start/end, rather than a colour tint over the whole timeline.
        const auto& theme = getTheme();
        g.setColour (theme.accent);
        g.drawVerticalLine (juce::jmax ((int) lx, clipGridBounds.getX() + 2),
                            (float)clipGridBounds.getY(),
                            (float)clipGridBounds.getBottom());
        g.drawVerticalLine ((int)rx,
                            (float)clipGridBounds.getY(),
                            (float)clipGridBounds.getBottom());

        g.restoreState();
    }

    /** Draws the live rubber-band selection rectangle while the user is
     *  dragging in empty space. Clipped to the clip grid so it can't paint
     *  over the ruler or track strip. */
    void paintRubberBand (juce::Graphics& g) const
    {
        if (dragMode != DragMode::RubberBand || rubberBandRect.isEmpty()) return;

        g.saveState();
        g.reduceClipRegion (clipGridBounds);

        // XIVA-BENCH pass: solid outline only — a solid fill would hide
        // the clips being selected, so the rectangle reads via a
        // full-opacity border instead of a wash-plus-border combo.
        const auto& theme = getTheme();
        g.setColour (theme.accent);
        g.drawRect (rubberBandRect, 2);

        g.restoreState();
    }

    /** Live preview of the clip being drawn with the Draw tool — same
     *  visual language as the rubber-band rect, drawn in the target
     *  track's row so it reads as "this is where the clip will land". */
    void paintDrawClipPreview (juce::Graphics& g) const
    {
        if (dragMode != DragMode::DrawClip || ! juce::isPositiveAndBelow (dragTrack, engine.getNumTracks()))
            return;

        const int x = (int) tickToX (drawStartTick);
        const int w = juce::jmax (kMinClipPx, (int) (drawLenTicks * pixelsPerTick));
        const juce::Rectangle<int> r (x, trackTopY (dragTrack), w, trackH - 1);

        g.saveState();
        g.reduceClipRegion (clipGridBounds);

        // XIVA-BENCH pass: solid accent-colour block rather than a
        // translucent fill + border — since it's landing in previously
        // empty space there's nothing underneath to preserve, and using
        // the accent colour (instead of the target track's own colour)
        // is what marks this as "still a preview", not translucency.
        const auto& theme = getTheme();
        g.setColour (theme.accent);
        g.fillRect (r);

        g.restoreState();
    }

    void paintOneTrack (juce::Graphics& g, int i) const
    {
        const auto info  = engine.getTrackInfo (i);
        const bool muted = ! info.enabled;

        const juce::Rectangle<int> rowR (
            clipGridBounds.getX(),
            trackTopY (i),
            clipGridBounds.getWidth(),
            trackH);

        // Clip to grid area
        g.saveState();
        g.reduceClipRegion (clipGridBounds);

        // XIVA-BENCH pass: rows no longer lean on a barely-visible
        // brightness alternation — every row is one flat colour, and the
        // "seam" between tracks is a solid dark gap rather than a 1px
        // hairline, so the row boundaries read clearly even at a glance.
        // Row background stays neutral regardless of track selection — a
        // whole-row tint (even the old subtle alpha wash) reads as "this
        // whole row, including empty grid space, is highlighted", when
        // only the clip itself should carry that signal. See paintClip's
        // accent-line treatment for the actual selection indicator.
        const auto& theme = getTheme();
        g.setColour (gridBackground());
        g.fillRect (rowR.withTrimmedBottom (2));
        g.setColour (juce::Colour (0xFF000000));
        g.fillRect (rowR.withTop (rowR.getBottom() - 2));

        // Vertical grid lines
        paintGridLines (g, rowR);

        // Clips — Audio tracks show their recorded AudioClipList instead of
        // the track's (unused, for Audio tracks) default MIDI ClipList slot.
        if (info.type == TrackType::Audio)
        {
            const int numAudioClips = engine.getNumAudioClips (i);
            for (int ci = 0; ci < numAudioClips; ++ci)
            {
                const bool isSelClip = (selectedAudioTrack == i && selectedAudioClipIdx == ci);
                paintAudioClip (g, i, ci, info, isSelClip, muted);
            }
            // Recording in progress on this track — drawn after the
            // finished clips so it always renders on top, and disappears
            // the instant commitLastRecordedClipToTimeline() (called just
            // before this repaint, in timerCallback()) turns it into a real
            // one drawn by the loop above.
            for (const auto& rec : liveRecordings)
                if (rec.track == i)
                    paintLiveRecordingClip (g, info, rec);
        }
        else
        {
            const int numClips = engine.getNumClips (i);
            for (int ci = 0; ci < numClips; ++ci)
            {
                const bool isSelClip = isClipSelected (i, ci);
                paintClip (g, i, ci, info, isSelClip, muted);
            }
        }

        g.restoreState();
    }

    void paintGridLines (juce::Graphics& g, const juce::Rectangle<int>& rowR) const
    {
        const int64_t ppq    = MidiClip::kPPQ;
        const int64_t barLen = ppq * 4;
        const int64_t total  = totalVisibleTicks();
        const bool showBeats = (ppq * pixelsPerTick) >= 4.0;
        const auto& theme = getTheme();

        const int64_t firstBeat = (int64_t)(scrollX / (pixelsPerTick * ppq));
        const int64_t lastBeat  = firstBeat + (int64_t)(rowR.getWidth() / (pixelsPerTick * ppq)) + 2;

        for (int64_t b = firstBeat; b <= lastBeat && b * ppq <= total; ++b)
        {
            const int x = clipGridBounds.getX() + (int)((b * ppq) * pixelsPerTick - scrollX);
            if (x < rowR.getX() || x > rowR.getRight()) continue;
            const bool isBar = (b % 4 == 0);
            if (!showBeats && !isBar) continue;
            g.setColour (isBar ? theme.separator.withAlpha (0.95f) : theme.gridLine.withAlpha (0.90f));
            g.fillRect (x, rowR.getY(), isBar ? 2 : 1, rowR.getHeight() - 1);
        }

        // Sub-beat grid lines at the live GRID/quantize resolution — mirrors
        // PianoRollComponent's snap-grid pass so the arranger's grid visibly
        // reacts to the same GRID combo that drives snapTick(), instead of
        // always showing quarter-note/bar lines regardless of that setting.
        const int64_t snap = currentSnapTicks();
        if (snap > 0 && pixelsPerTick * (double) snap > 4.0)
        {
            g.setColour (theme.gridLine.withAlpha (0.55f));
            const int64_t startSnap = (int64_t)(scrollX / (pixelsPerTick * (double) snap)) * snap;
            for (int64_t t = startSnap; t <= total; t += snap)
            {
                if (t % ppq == 0) continue; // already drawn as a beat/bar line above
                const int x = clipGridBounds.getX() + (int)(t * pixelsPerTick - scrollX);
                if (x > rowR.getRight()) break;
                if (x < rowR.getX()) continue;
                g.fillRect (x, rowR.getY(), 1, rowR.getHeight() - 1);
            }
        }
    }

    void paintClip (juce::Graphics& g, int i, int ci,
                    const SequencerTrackInfo& info,
                    bool isSel, bool muted) const
    {
        const auto clipR = clipRectForClip (i, ci);
        if (! clipGridBounds.intersects (clipR)) return;

        // XIVA-BENCH pass: clips are solid flat tiles now — full-opacity
        // track colour, square corners (fillRect, not a 0-radius rounded
        // rect), no border and no left accent bar. Muted gets its own
        // desaturated tile colour rather than a lowered-alpha version of
        // the same colour, since a translucent tile reads as "half a tile"
        // once every other clip on the canvas is solid.
        const juce::Colour tile = muted
            ? info.colour.withSaturation (0.10f).withBrightness (0.30f)
            : info.colour;

        // Bench: soft tinted tile with a 1px outline in the track colour.
        g.setColour (tile.withAlpha (muted ? 0.35f : 0.20f));
        xivaSharp::fill (g, clipR.reduced (1, 1).toFloat(), 6.0f);
        g.setColour (tile.withAlpha (muted ? 0.45f : 0.65f));
        xivaSharp::draw (g, clipR.reduced (1, 1).toFloat().reduced (0.5f), 6.0f, 1.0f);

        // Selection reads as a single accent-colour edge line rather than a
        // brightened outline — an outline implies "this shape has a
        // border", which doesn't fit tiles that otherwise have none.
        if (isSel)
        {
            g.setColour (getTheme().accent);
            if (getTheme().isBench())
                xivaSharp::draw (g, clipR.reduced (1, 1).toFloat().reduced (1.0f), 5.0f, 2.0f);
            else
                g.fillRect (clipR.getX() + 1, clipR.getY() + 1, clipR.getWidth() - 2, 3);
        }

        // Track name
        if (trackH >= 20)
        {
            g.setFont (juce::Font (juce::jmin (14.f, (float)trackH * 0.24f), juce::Font::bold));
            g.setColour (muted ? tile.withAlpha (0.55f) : tile.brighter (0.25f));
            g.drawText (arrangerTrackName (info),
                        clipR.getX() + 6, clipR.getY() + 2,
                        juce::jmax (0, clipR.getWidth() - 26),
                        juce::jmax (0, (int)(trackH * 0.38f)),
                        juce::Justification::centredLeft, true);
        }

        // Track type badge
        if (clipR.getWidth() > 32 && trackH >= 20)
        {
            juce::String badge;
            switch (info.type)
            {
                case TrackType::MainSlice:      badge = "SL"; break;
                case TrackType::ChromaticSlice: badge = "CH"; break;
                case TrackType::SfPlayer:       badge = "SF"; break;
                case TrackType::Audio:          badge = "AU"; break;
                case TrackType::NetworkMidi:    badge = "NET"; break;
                case TrackType::Granular:       badge = "GR"; break;
            }
            g.setFont (juce::Font (10.f));
            g.setColour (juce::Colours::white.withAlpha (0.55f));
            g.drawText (badge,
                        clipR.getRight() - 22, clipR.getY() + 2,
                        20, 12,
                        juce::Justification::centredRight, false);
        }

        // Resize handle — solid, no alpha layering. Selected clips get a
        // full-strength handle; unselected clips get it only on hover, so
        // the cursor change and the visual affordance still arrive
        // together, just via a colour swap rather than a fade-in.
        const bool isHoverHandle = (! isSel && i == hoverTrack && ci == hoverClip);
        if (isSel || isHoverHandle)
        {
            const juce::Rectangle<int> handleR (
                clipR.reduced (1, 1).withLeft (clipR.getRight() - 8));
            g.setColour (isSel ? juce::Colours::black.withAlpha (0.35f)
                               : juce::Colours::black.withAlpha (0.18f));
            g.fillRect (handleR);
            g.setColour (juce::Colours::white.withAlpha (isSel ? 0.55f : 0.30f));
            const float cx = (float) handleR.getCentreX();
            for (int dot = 0; dot < 3; ++dot)
            {
                const float dy = handleR.getY() + handleR.getHeight() * (0.25f + dot * 0.25f);
                g.fillRect (juce::Rectangle<float> (2.f, 2.f).withCentre ({ cx, dy }));
            }
        }

        // Mini note preview
        paintNotePreview (g, i, ci, clipR, tile, muted);
    }

    /** Visual for one recorded AudioClip on an Audio-type track — distinct
     *  from paintClip()'s MIDI-clip tile (a diagonal stripe fill reading as
     *  "waveform-ish", the filename instead of the track name, and no
     *  resize handle — an audio recording's length isn't user-editable
     *  here, only its position, via DragMode::MoveAudioClip). */
    void paintAudioClip (juce::Graphics& g, int i, int ci,
                         const SequencerTrackInfo& info,
                         bool isSel, bool muted) const
    {
        const auto clipR = audioClipRectForClip (i, ci);
        if (clipR.isEmpty() || ! clipGridBounds.intersects (clipR)) return;

        const auto clip = engine.getAudioClip (i, ci);

        const juce::Colour tile = muted
            ? info.colour.withSaturation (0.10f).withBrightness (0.30f)
            : info.colour;

        g.setColour (tile.withAlpha (muted ? 0.35f : 0.20f));
        xivaSharp::fill (g, clipR.reduced (1, 1).toFloat(), 6.0f);
        g.setColour (tile.withAlpha (muted ? 0.45f : 0.65f));
        xivaSharp::draw (g, clipR.reduced (1, 1).toFloat().reduced (0.5f), 6.0f, 1.0f);

        // Waveform, decoded from the recording itself — see
        // getAudioClipWaveform()/paintAudioClipWaveform() below. Peaks are
        // cached per file so this is a lookup + line-draw here, not a
        // re-decode on every repaint.
        paintAudioClipWaveform (g, clipR, clip.filePath, muted, tile);

        if (isSel)
        {
            g.setColour (getTheme().accent);
            if (getTheme().isBench())
                xivaSharp::draw (g, clipR.reduced (1, 1).toFloat().reduced (1.0f), 5.0f, 2.0f);
            else
                g.fillRect (clipR.getX() + 1, clipR.getY() + 1, clipR.getWidth() - 2, 3);
        }

        // Filename rather than track name — several clips can share a track,
        // so the name that actually distinguishes them is the recording's.
        if (trackH >= 20)
        {
            g.setFont (juce::Font (juce::jmin (14.f, (float) trackH * 0.24f), juce::Font::bold));
            g.setColour (muted ? tile.withAlpha (0.55f) : tile.brighter (0.25f));
            g.drawText (juce::File (clip.filePath).getFileNameWithoutExtension(),
                        clipR.getX() + 6, clipR.getY() + 2,
                        juce::jmax (0, clipR.getWidth() - 26),
                        juce::jmax (0, (int) (trackH * 0.38f)),
                        juce::Justification::centredLeft, true);
        }

        if (clipR.getWidth() > 32 && trackH >= 20)
        {
            g.setFont (juce::Font (10.f));
            g.setColour (juce::Colours::white.withAlpha (0.55f));
            g.drawText ("AU",
                        clipR.getRight() - 22, clipR.getY() + 2,
                        20, 12,
                        juce::Justification::centredRight, false);
        }
    }

    // Fixed resolution for the cached peak data in audioWaveformCache —
    // independent of zoom/pixel width (see that member's comment).
    static constexpr int kWaveformBuckets = 400;

    /** Returns the (min, max) peak-per-bucket data for one recording,
     *  decoding and caching it on first use. Runs on the message thread
     *  (paint()), same as every other UI-side file access in this view —
     *  for the short local takes AudioClip represents this is a small,
     *  one-time read per file, not a per-frame cost. */
    const std::vector<std::pair<float, float>>& getAudioClipWaveform (const juce::String& filePath) const
    {
        auto found = audioWaveformCache.find (filePath);
        if (found != audioWaveformCache.end())
            return found->second;

        std::vector<std::pair<float, float>> peaks ((size_t) kWaveformBuckets, std::make_pair (0.0f, 0.0f));

        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (juce::File (filePath)));

        if (reader != nullptr && reader->lengthInSamples > 0 && reader->numChannels > 0)
        {
            const int64_t total = reader->lengthInSamples;
            const int numChannels = juce::jmin (2, (int) reader->numChannels);
            juce::AudioBuffer<float> block (juce::jmax (1, numChannels), 8192);

            for (int b = 0; b < kWaveformBuckets; ++b)
            {
                const int64_t bucketStart = ((int64_t) b * total) / kWaveformBuckets;
                const int64_t bucketEnd   = juce::jmax (bucketStart + 1, ((int64_t) (b + 1) * total) / kWaveformBuckets);

                float mn = 0.0f, mx = 0.0f;
                int64_t pos = bucketStart;
                while (pos < bucketEnd)
                {
                    const int toRead = (int) juce::jmin<int64_t> (block.getNumSamples(), bucketEnd - pos);
                    if (toRead <= 0) break;
                    reader->read (&block, 0, toRead, pos, true, true);
                    for (int ch = 0; ch < block.getNumChannels(); ++ch)
                    {
                        const auto range = block.findMinMax (ch, 0, toRead);
                        mn = juce::jmin (mn, range.getStart());
                        mx = juce::jmax (mx, range.getEnd());
                    }
                    pos += toRead;
                }
                peaks[(size_t) b] = { mn, mx };
            }
        }

        auto& stored = audioWaveformCache[filePath];
        stored = std::move (peaks);
        return stored;
    }

    /** Draws the cached peak data for one clip's file across `clipR`,
     *  resampling the fixed-resolution bucket data to whatever pixel width
     *  the clip currently occupies (so this needs no rebuild on zoom). */
    void paintAudioClipWaveform (juce::Graphics& g, juce::Rectangle<int> clipR,
                                 const juce::String& filePath, bool muted, juce::Colour tile) const
    {
        const auto& peaks = getAudioClipWaveform (filePath);
        paintPeaksInRect (g, clipR, peaks, tile.withAlpha (muted ? 0.45f : 0.80f));
    }

    /** Shared min/max peak renderer — used both for a finished clip's
     *  cached file decode (paintAudioClipWaveform above) and for the
     *  in-progress recording's live peaks (paintLiveRecordingClip below).
     *  Resamples whatever bucket count `peaks` has to `clipR`'s current
     *  pixel width, so callers don't need to worry about zoom or how many
     *  buckets they were given. */
    void paintPeaksInRect (juce::Graphics& g, juce::Rectangle<int> clipR,
                           const std::vector<std::pair<float, float>>& peaks,
                           juce::Colour colour) const
    {
        const auto inner = clipR.reduced (1, 1);
        if (inner.getWidth() <= 0 || inner.getHeight() <= 0 || peaks.empty()) return;

        g.saveState();
        g.reduceClipRegion (inner);
        g.setColour (colour);

        const int   numBuckets = (int) peaks.size();
        const float centreY    = (float) inner.getCentreY();
        const float halfH      = (float) inner.getHeight() * 0.5f - 1.0f;

        for (int x = 0; x < inner.getWidth(); ++x)
        {
            const int bucket = juce::jlimit (0, numBuckets - 1, (x * numBuckets) / inner.getWidth());
            const auto& pk = peaks[(size_t) bucket];
            const float top = centreY - pk.second * halfH;
            const float bot = centreY - pk.first  * halfH;
            g.drawVerticalLine (inner.getX() + x, juce::jmin (top, bot), juce::jmax (top, bot) + 1.0f);
        }

        g.restoreState();
    }

    /** The growing "recording now" clip on an Audio track — see
     *  liveRecordings/liveRecordingRect() above, populated each frame
     *  in timerCallback() from NetworkAudioProcessor::getLiveRecordingSnapshots().
     *  Visually distinct from a finished paintAudioClip() tile via the
     *  pulsing red border and "REC" label, since there's nothing to
     *  double-click/right-click/drag on yet — it's still being written. */
    void paintLiveRecordingClip (juce::Graphics& g, const SequencerTrackInfo& info, const LiveRecording& rec) const
    {
        const auto clipR = liveRecordingRect (rec);
        if (clipR.isEmpty() || ! clipGridBounds.intersects (clipR)) return;

        g.setColour (info.colour.withMultipliedBrightness (0.75f));
        xivaSharp::fill (g, clipR.reduced (1, 1).toFloat(), getTheme().isBench() ? 5.0f : 0.0f);

        paintPeaksInRect (g, clipR, rec.peaks, juce::Colours::black.withAlpha (0.55f));

        // Pulsing border — the only cue (besides "REC") that this tile is
        // still being written to, not a finished, clickable recording.
        // Recalculated from wall-clock time rather than a stored phase
        // variable since timerCallback() already forces a repaint every
        // frame while recording is active, so this always gets fresh time.
        const double phase = juce::Time::getMillisecondCounterHiRes() * 0.006;
        const float  pulse = 0.5f + 0.5f * (float) std::sin (phase);
        g.setColour (juce::Colours::red.withAlpha (0.55f + 0.35f * pulse));
        if (getTheme().isBench()) xivaSharp::draw (g, clipR.toFloat().reduced (1.0f), 5.0f, 2.0f);
        else g.drawRect (clipR, 2);

        if (trackH >= 20)
        {
            g.setFont (juce::Font (11.f, juce::Font::bold));
            g.setColour (juce::Colours::white.withAlpha (0.9f));
            g.drawText ("REC", clipR.getX() + 5, clipR.getY() + 2, 34, 14,
                        juce::Justification::centredLeft, false);
        }
    }

    void paintNotePreview (juce::Graphics& g, int trackIdx, int clipIdx,
                           juce::Rectangle<int> clipR,
                           juce::Colour base, bool muted) const
    {
        const MidiClip* clip = engine.getClip (trackIdx, clipIdx);
        if (! clip) return;
        const int64_t clipLen = clip->getLengthTicks();
        if (clipLen <= 0) return;

        const int headerH  = (int)(trackH * 0.38f);
        const int previewY = clipR.getY() + headerH;
        const int previewH = clipR.getHeight() - headerH - 3;
        if (previewH < 4) return;

        g.saveState();
        g.reduceClipRegion (clipR.withTrimmedTop (headerH).withTrimmedBottom (2));

        const bool reversedClip = clip->isReversed();
        if (reversedClip)   // small "R" badge so a reversed clip is recognisable at a glance
        {
            const auto badge = juce::Rectangle<float> ((float) clipR.getRight() - 17.f, (float) previewY + 2.f, 14.f, 12.f);
            g.setColour (juce::Colours::black.withAlpha (0.55f));
            xivaSharp::fill (g, badge, 3.f);
            g.setColour (juce::Colour (0xFFFFB347));
            g.setFont (juce::Font (9.f, juce::Font::bold));
            g.drawText ("R", badge.toNearestInt(), juce::Justification::centred, false);
        }

        // Bar-boundary grid lines behind the notes
        {
            const int64_t ppq    = MidiClip::kPPQ;
            const int64_t barLen = ppq * 4;
            g.setColour (base.brighter (0.15f).withAlpha (muted ? 0.10f : 0.18f));
            for (int64_t t = barLen; t < clipLen; t += barLen)
            {
                const float gx = clipR.getX() + (float)t / (float)clipLen * clipR.getWidth();
                g.fillRect (juce::Rectangle<float> (gx, (float)previewY, 1.f, (float)previewH));
            }
        }

        {
            const juce::ScopedReadLock sl (clip->getLock());
            const auto& notes = clip->getNotes();
            if (notes.isEmpty()) { g.restoreState(); return; }

            int loNote = 127, hiNote = 0;
            for (const auto& n : notes)
            {
                loNote = juce::jmin (loNote, n.note);
                hiNote = juce::jmax (hiNote, n.note);
            }
            const int range = juce::jmax (12, hiNote - loNote + 2);

            for (const auto& n : notes)
            {
                if (n.startTick >= clipLen) continue;
                const int64_t drawStart = reversedClip ? MidiClip::mirrorStart (n.startTick, n.durationTick, 0, clipLen) : n.startTick;
                const int64_t drawDur   = reversedClip ? MidiClip::mirrorDuration (n.startTick, n.durationTick, clipLen) : n.durationTick;
                const float nx = clipR.getX()
                    + (float)(drawStart) / (float)clipLen * clipR.getWidth();
                const float nw = juce::jmax (1.5f,
                    (float)(drawDur) / (float)clipLen * clipR.getWidth() - 0.5f);
                const float pitch = (float)(n.note - loNote) / (float)range;
                const float ny = (float)previewY + (1.f - pitch) * (float)(previewH - 3);
                const float nh = juce::jmax (1.5f, (float)previewH / (float)range);
                const float va = muted ? 0.22f : (0.4f + 0.5f * n.velocity / 127.f);
                g.setColour (base.brighter (0.2f).withAlpha (va));
                xivaSharp::fill (g, nx, ny, nw, nh, getTheme().cornerRadius);
            }
        }

        g.restoreState();
    }

    void paintPlayhead (juce::Graphics& g) const
    {
        if (clipGridBounds.isEmpty()) return;
        const int64_t tick  = engine.getPlayheadTick();
        const int64_t total = totalVisibleTicks();
        if (tick < 0 || tick > total) return;

        const int x = (int)tickToX (tick);
        if (x < clipGridBounds.getX() || x > clipGridBounds.getRight()) return;

        // The playhead belongs to the track area, not the ruler. Start it at
        // the ruler's bottom edge (clipGridBounds.getY()) and clamp it to the
        // actual visible track rows instead of the unused remainder of the
        // grid viewport.
        const int totalRowsH   = trackStrip.getVisibleTrackCount() * trackH;
        const int visibleRowsH = juce::jlimit (0, clipGridBounds.getHeight(),
                                                totalRowsH - scrollY);
        if (visibleRowsH <= 0) return;

        const auto trackWindow = clipGridBounds.withHeight (visibleRowsH);
        g.saveState();
        g.reduceClipRegion (trackWindow);

        const auto playheadColour = juce::Colours::white.withAlpha (0.96f);

        // Line through tracks only; no pixels are painted inside the ruler.
        g.setColour (playheadColour);
        g.fillRect (x - 1, trackWindow.getY(), 2, trackWindow.getHeight());

        // Small triangular cap at the top of the first visible track row.
        const float capW = 7.0f, capH = 6.0f;
        juce::Path cap;
        cap.addTriangle ((float) x - capW * 0.5f, (float) trackWindow.getY(),
                          (float) x + capW * 0.5f, (float) trackWindow.getY(),
                          (float) x,               (float) trackWindow.getY() + capH);
        g.setColour (playheadColour);
        g.fillPath (cap);

        g.restoreState();
    }

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ArrangeView)
};
