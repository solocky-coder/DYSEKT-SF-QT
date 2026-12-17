#pragma once
#include "../util/SharedAudio.h"
#include <set>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_gui_extra/juce_gui_extra.h>
#include "../PluginProcessor.h"
#include "../PluginEditor.h"
#include "../sequencer/MidiClip.h"
#include "MidiRouter.h"
#include "MackieControlSurface.h"
#include "MidiHub.h"
#include "../ui/ClickMenus.h"
#include "../ui/TransportBar.h"
#include "../ui/GranularPanel.h"
#include "NetworkAudioProcessor.h"
#include "NetworkAudioAutoTrack.h"
#include "NetworkAudioLabels.h"
#include "NetworkAudioSettingsShim.h"
#include "AudioDeviceSettingsStore.h"
#include "RtpMidiInputForwarder.h"
#include "../network/NetworkMidiManager.h"
#include "NetworkMidiSettings.h"
#include "NetworkMidiPanel.h"

class MainWindow : public juce::DocumentWindow,
                   public juce::MenuBarModel,
                   private juce::ChangeListener,
                   private juce::Timer
{
public:
    static constexpr int kMenuH = 24;

    explicit MainWindow (const juce::String& appName)
        : DocumentWindow (appName, juce::Colour (0xFF000000), DocumentWindow::allButtons)
    {
        setUsingNativeTitleBar (true);
        setResizable (true, false);

        // Restores the configuration saved from Audio Settings (if any); falls back to the
        // default device when nothing is saved or the saved state is missing/corrupt.
        AudioDeviceSettingsStore::initialiseDeviceManager (deviceManager, 2, 2);
        deviceManager.addChangeListener (this);
        XivaSharedAudio::manager() = &deviceManager;   // file-browser preview plays through this device

        juce::AudioProcessor::setTypeOfNextNewPlugin (juce::AudioProcessor::wrapperType_Standalone);
        processor = std::make_unique<NetworkAudioProcessor>();
        juce::AudioProcessor::setTypeOfNextNewPlugin (juce::AudioProcessor::wrapperType_Undefined);

        auto* device = deviceManager.getCurrentAudioDevice();
        const double deviceSampleRate = device != nullptr ? device->getCurrentSampleRate() : 44100.0;
        const int deviceBlockSize = device != nullptr ? juce::jmax (1, device->getCurrentBufferSizeSamples()) : 512;
        processor->prepareToPlay (deviceSampleRate > 0.0 ? deviceSampleRate : 44100.0, deviceBlockSize);
        editor = std::make_unique<XivaEditor> (*processor);
        editor->setWindowMenuBar (this, kMenuH);

        RecordOffsetStore::load (processor->sequencer);
        updateDeviceLatency();
        TransportBar::audioSetupRequest() = [this] { showAudioSettings(); };
        player.setProcessor (processor.get());
        // Input tap for Slicer recording: registered BEFORE the player so each block's input
        // is captured before the processor handles that block's MIDI (marker timing).
        sliceInputTap = std::make_unique<SliceInputTap> (processor->sliceRecorder);
        deviceManager.addAudioCallback (sliceInputTap.get());
        deviceManager.addAudioCallback (&player);
        midiRouter = std::make_unique<MidiRouter>();
        networkMidiManager = std::make_unique<NetworkMidiManager>();
        // Network MIDI is two-way: what a connected phone/tablet plays reaches the instrument
        // exactly like a local MIDI keyboard.
        networkMidiManager->setIncomingHandler ([this] (int deviceId, const juce::MidiMessage& m)
        {
            player.handleIncomingMidiMessage (nullptr, m);
            if (midiRouter != nullptr)
            {
                // Live forward to the selected network track + MIDI thru, but never back to the
                // device the notes came from (it already plays them itself).
                const bool fromSelected = deviceId == processor->sequencer.getSelectedNetworkMidiDevice();
                midiRouter->route (m, ! fromSelected);
            }
        });
        processor->sequencer.setNetworkMidiSink (&NetworkMidiManager::engineSink, networkMidiManager.get());
        processor->sequencer.setMidiPortSink (&MidiRouter::enginePortSink, midiRouter.get());
        midiRouter->setLiveEngine (&processor->sequencer);          // live input -> selected network track, off the audio thread
        processor->sequencer.setLiveDirectForward (true);
        // Network MIDI live input is routed by PluginProcessor::processBlock()
        // after the selected arranger track is resolved. Do not also install
        // the legacy standalone MidiInput callback forwarder here: JUCE feeds
        // the same input into processBlock(), so doing both sends every live
        // message twice to the selected RTP-MIDI device.
        RtpMidiInputForwarder::instance().setManager (nullptr);
        RtpMidiInputForwarder::instance().setEngine (nullptr);

        controlSurface = std::make_unique<MackieControlSurface>(*processor);
        controlSurface->releaseInputFromHost = [this] (const juce::String& id) { releaseMidiInputFromHost (id); };
        controlSurface->returnInputToHost    = [this] (const juce::String& id) { returnMidiInputToHost (id); };

        rescanMidiInputs();

        // USB MIDI (live MIDI -> iPad over the direct USB link): restore filters and, if it
        // was left on, start the session. It waits quietly until the USB link exists.
        NetworkMidiSettings::startFromSavedSettings (*networkMidiManager);

        // Restore Ableton Link enabled & transport-sync preferences from disk.
        AbletonLinkSettings::applySavedSettings (processor->abletonLink, processor->sequencer);

        networkAudio = std::make_unique<MetroNetworkAudio>();
        networkAudio->setSourceLabels (NetworkAudioLabels::load());
        networkAudio->start();
        processor->setNetworkAudio (networkAudio.get());
        // MIDI children of a network audio track start at that audio device's own IP.
        processor->sequencer.setNetworkAudioPeerResolver (
            [] (void* ctx, int64_t sourceKey, int32_t sourceId) -> juce::String
            {
                if (auto* na = static_cast<MetroNetworkAudio*> (ctx))
                {
                    const auto sources = na->getSources();
                    for (const auto& src : sources)           // exact device first
                        if (src.sourceKey == sourceKey && src.peerAddress.isNotEmpty())
                            return src.peerAddress;
                    for (const auto& src : sources)           // then the (non-unique) source number
                        if (src.sourceId == sourceId && src.peerAddress.isNotEmpty())
                            return src.peerAddress;
                }
                return {};
            },
            networkAudio.get());
        autoTrack = std::make_unique<NetworkAudioAutoTrack> (networkAudio.get());

        setContentNonOwned (editor.get(), true);
        menuBar = std::make_unique<juce::MenuBarComponent> (this);
        setMenuBar (this, kMenuH);
        setSize (editor->getWidth(), editor->getHeight() + kMenuH);
        setVisible (true);
        centreWithSize (getWidth(), getHeight());
        setFullScreen (true);
        startTimerHz (5);
    }

    void resized() override
    {
        DocumentWindow::resized();
        if (editor != nullptr)
        {
            const auto contentArea = getLocalBounds().withTrimmedTop (
                (menuBar != nullptr) ? kMenuH : 0);
            editor->setBounds (contentArea);
        }
    }

    ~MainWindow() override
    {
        stopTimer();

        // 1) Hide the window before touching anything. The window is maximised with
        //    a native title bar, so any size change during teardown makes Windows
        //    un-maximise it, shrink it and re-grow it, which shows up as the window
        //    repeatedly flashing/resizing before it finally disappears.
        setVisible (false);
        XivaSharedAudio::shutdown();

        // 2) Detach the editor BEFORE removing the menu bar. The editor is set as
        //    non-owned content with resizeToFit = true, so while it is attached,
        //    changing its menu bar changes its size, which resizes the window.
        //    The editor is owned by the unique_ptr below, so it must be detached
        //    from DocumentWindow before the member is destroyed. Otherwise
        //    DocumentWindow can retain a dangling contentComponent pointer until
        //    its base destructor runs.
        clearContentComponent();

        if (editor != nullptr)
            editor->setWindowMenuBar (nullptr, 0);
        setMenuBar (nullptr);
        deviceManager.removeAudioCallback (&player);
        if (sliceInputTap != nullptr)
            deviceManager.removeAudioCallback (sliceInputTap.get());

        controlSurface.reset();
        if (midiRouter != nullptr) midiRouter->setLiveEngine (nullptr);
        processor->sequencer.setLiveDirectForward (false);
        for (const auto& id : registeredMidiInputIds)
        {
            deviceManager.removeMidiInputDeviceCallback (id, &player);
            deviceManager.removeMidiInputDeviceCallback (id, &RtpMidiInputForwarder::instance());
            if (midiRouter != nullptr)
                deviceManager.removeMidiInputDeviceCallback (id, midiRouter.get());
        }

        processor->sequencer.setMidiPortSink (nullptr, nullptr);
        processor->sequencer.setNetworkMidiSink (nullptr, nullptr);
        processor->sequencer.setNetworkAudioPeerResolver (nullptr, nullptr);
        RtpMidiInputForwarder::instance().setEngine (nullptr);
        RtpMidiInputForwarder::instance().setManager (nullptr);
        networkMidiManager.reset();

        autoTrack.reset();

        if (networkAudio != nullptr)
            networkAudio->stop();

        deviceManager.removeChangeListener (this);
        TransportBar::audioSetupRequest() = nullptr;
        player.setProcessor (nullptr);
    }

    juce::StringArray getMenuBarNames() override
    {
        return { "File", "Audio / MIDI", "Instruments", "Help" };
    }

    juce::PopupMenu getMenuForIndex (int menuIndex, const juce::String&) override
    {
        juce::PopupMenu menu;
        if (menuIndex == 0)
        {
            menu.addItem (1, "New Project");
            menu.addItem (2, "Open Project...");
            menu.addItem (3, "Save Project");
            menu.addItem (4, "Save Project As...");
            menu.addSeparator();
            menu.addItem (5, "Export MIDI Clip...");
            menu.addSeparator();
            menu.addItem (6, "Quit");
        }
        else if (menuIndex == 1)
        {
            menu.addItem (10, "Audio Settings...");
            menu.addItem (13, "Network Audio...");
            menu.addItem (11, "MIDI...");
        }
        else if (menuIndex == 2)
        {
            menu.addItem (14, "Granular Player");
        }
        else
        {
            menu.addItem (20, "About XIVA");
        }
        return menu;
    }

    void menuItemSelected (int itemId, int) override
    {
        switch (itemId)
        {
            case 1:  newProject(); break;
            case 2:  openProject(); break;
            case 3:  saveProject(); break;
            case 4:  saveProjectAs(); break;
            case 5:  exportMidiClip(); break;
            case 6:  juce::JUCEApplication::getInstance()->systemRequestedQuit(); break;
            case 10: showAudioSettings(); break;
            case 13: showNetworkAudioSettings(); break;
            case 11: showMidiHub(); break;
            case 14: showGranularPlayer(); break;
            case 20: showAbout(); break;
            default: break;
        }
    }

    void closeButtonPressed() override
    {
        juce::JUCEApplication::getInstance()->systemRequestedQuit();
    }

private:
    void newProject()
    {
        juce::AlertWindow::showOkCancelBox (
            juce::AlertWindow::QuestionIcon, "New Project",
            "Discard current project and start fresh?", "New", "Cancel", nullptr,
            juce::ModalCallbackFunction::create ([this] (int result)
            {
                if (result == 1)
                {
                    juce::MemoryBlock blank;
                    processor->setStateInformation (blank.getData(), (int) blank.getSize());
                    currentProjectFile = juce::File();
                    setName ("XIVA");
                }
            }));
    }

    void openProject()
    {
        fileChooser = std::make_unique<juce::FileChooser> (
            "Open XIVA Project",
            juce::File::getSpecialLocation (juce::File::userDocumentsDirectory), "*.xiva;*.dysekt");   // .dysekt = projects from older builds
        fileChooser->launchAsync (
            juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
            [this] (const juce::FileChooser& fc)
            {
                auto result = fc.getResult();
                if (result == juce::File()) return;
                juce::FileInputStream fis (result);
                if (! fis.openedOk()) return;
                const int64_t size = fis.getTotalLength();
                juce::MemoryBlock block ((size_t) size);
                fis.read (block.getData(), (int) size);
                processor->setStateInformation (block.getData(), (int) block.getSize());
                currentProjectFile = result;
                setName (juce::String::fromUTF8 ("XIVA  —  ") + result.getFileNameWithoutExtension());
            });
    }

    void saveProject()
    {
        if (currentProjectFile == juce::File()) { saveProjectAs(); return; }
        juce::MemoryBlock state;
        processor->getStateInformation (state);
        juce::FileOutputStream fos (currentProjectFile);
        if (fos.openedOk())
        {
            fos.setPosition (0);
            fos.truncate();
            fos.write (state.getData(), state.getSize());
        }
    }

    void saveProjectAs()
    {
        fileChooser = std::make_unique<juce::FileChooser> (
            "Save XIVA Project",
            juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                .getChildFile ("Untitled.xiva"), "*.xiva");
        fileChooser->launchAsync (
            juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
            [this] (const juce::FileChooser& fc)
            {
                auto result = fc.getResult();
                if (result == juce::File()) return;
                currentProjectFile = result.withFileExtension ("xiva");
                saveProject();
                setName (juce::String::fromUTF8 ("XIVA  —  ") + currentProjectFile.getFileNameWithoutExtension());
            });
    }

    void exportMidiClip()
    {
        fileChooser = std::make_unique<juce::FileChooser> (
            "Export MIDI Clip",
            juce::File::getSpecialLocation (juce::File::userDesktopDirectory)
                .getChildFile ("XIVA_clip.mid"), "*.mid");
        fileChooser->launchAsync (
            juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
            [this] (const juce::FileChooser& fc)
            {
                auto result = fc.getResult();
                if (result == juce::File()) return;
                juce::MidiFile midiFile;
                midiFile.setTicksPerQuarterNote ((int) MidiClip::kPPQ);
                juce::MidiMessageSequence track;
                const MidiClip& clip = processor->sequencer.getClip();
                const juce::ScopedReadLock sl (clip.getLock());
                for (const auto& n : clip.getNotes())
                {
                    track.addEvent (juce::MidiMessage::noteOn (1, n.note, (juce::uint8) n.velocity), (double) n.startTick);
                    track.addEvent (juce::MidiMessage::noteOff (1, n.note), (double) n.endTick());
                }
                track.sort();
                midiFile.addTrack (track);
                auto dest = result.withFileExtension ("mid");
                juce::FileOutputStream fos (dest);
                if (fos.openedOk()) midiFile.writeTo (fos);
            });
    }

    // Plain output/input device picker: just JUCE's built-in AudioDeviceSelectorComponent,
    // Metro-styled. Network Audio used to be folded into this same dialog; it's now its own
    // menu item/dialog (see showNetworkAudioSettings()) so this one only handles the device
    // itself.
    class AudioOnlySettingsComponent : public juce::Component
    {
    public:
        explicit AudioOnlySettingsComponent (juce::AudioDeviceManager& dm)
            : deviceManager (dm),
              audioSelector (dm, 0, 2, 1, 2, false, false, false, false)
        {
            // Same reasoning as NetworkAudioSettingsComponent: this is launched as its own
            // top-level DialogWindow, so it never inherits METRO's app-wide LookAndFeel.
            setLookAndFeel (&settingsLookAndFeel);
            addAndMakeVisible (audioSelector);

            // Device changes apply live as soon as they are made, but are only written to
            // disk when Save is pressed, so unsaved changes never replace the last saved
            // configuration (they simply don't survive a restart).
            saveButton.setButtonText ("SAVE");
            saveButton.setTooltip ("Save these audio settings and restore them the next time the app starts");
            saveButton.setColour (juce::TextButton::textColourOffId, juce::Colours::white);
            saveButton.onClick = [this] { saveSettings(); };
            addAndMakeVisible (saveButton);

            statusLabel.setJustificationType (juce::Justification::centredLeft);
            statusLabel.setFont (juce::Font (13.0f));
            statusLabel.setColour (juce::Label::textColourId, juce::Colour (0xFFB0B0BC));
            statusLabel.setText ("Changes apply immediately. Press Save to keep them for the next launch.",
                                 juce::dontSendNotification);
            addAndMakeVisible (statusLabel);

            setSize (700, 460 + kFooterH);   // room for the input device / channel rows
        }

        ~AudioOnlySettingsComponent() override { setLookAndFeel (nullptr); }

        void paint (juce::Graphics& g) override { g.fillAll (juce::Colour (0xFF0D0D14)); }

        void resized() override
        {
            auto area = getLocalBounds().reduced (16);
            auto footer = area.removeFromBottom (kFooterH - 16);
            area.removeFromBottom (8);

            audioSelector.setBounds (area);

            saveButton.setBounds (footer.removeFromRight (110).withSizeKeepingCentre (110, 32));
            footer.removeFromRight (12);
            statusLabel.setBounds (footer);
        }

    private:
        static constexpr int kFooterH = 56;

        void saveSettings()
        {
            const auto result = AudioDeviceSettingsStore::save (deviceManager);
            const bool ok = result.wasOk();

            statusLabel.setColour (juce::Label::textColourId,
                                   ok ? juce::Colour (0xFF7FE0A0) : juce::Colour (0xFFE0A07F));
            statusLabel.setText (ok ? "Saved. These settings will be restored on the next launch."
                                    : result.getErrorMessage(),
                                 juce::dontSendNotification);
        }

        juce::AudioDeviceManager& deviceManager;
        BenchLookAndFeel settingsLookAndFeel;
        juce::AudioDeviceSelectorComponent audioSelector;
        juce::TextButton saveButton;
        juce::Label statusLabel;
        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioOnlySettingsComponent)
    };

    // Shared by showAudioSettings() and showNetworkAudioSettings(): comp sizes itself to a
    // fixed ideal size in its own constructor, which can be taller than some laptop screens,
    // and these dialogs are otherwise non-resizable — so rather than risk the window being
    // silently clipped with no scrollbar or resize handle to reach the rest of it, put comp
    // inside a Viewport and clamp the *window's* size to the actual screen. If the full size
    // fits, this is invisible (no visible scrollbars); if it doesn't, the dialog scrolls
    // instead of clipping. Takes ownership of comp via the viewport.
    void launchScrollableSettingsDialog (juce::Component* comp, const juce::String& title, bool allowResize = true)
    {
        auto* viewport = new juce::Viewport();
        viewport->setViewedComponent (comp, true); // viewport now owns and deletes comp

        const auto idealSize = comp->getBounds();
        const auto displayArea = juce::Desktop::getInstance()
                                      .getDisplays()
                                      .getDisplayForRect (getScreenBounds())
                                      ->userArea;
        constexpr int kScreenMargin = 80; // room for the OS title bar, taskbar/dock, etc.
        const int maxW = displayArea.getWidth()  - kScreenMargin;
        const int maxH = displayArea.getHeight() - kScreenMargin;

        // Only show a scrollbar on an axis that genuinely doesn't fit on screen. When a vertical
        // bar is needed, widen the viewport by its thickness so it doesn't squeeze the content
        // and spuriously trigger a horizontal bar (and vice versa).
        const int sb = viewport->getScrollBarThickness();
        const bool needsV = idealSize.getHeight() > maxH;
        const bool needsH = idealSize.getWidth() + (needsV ? sb : 0) > maxW;
        const int viewportWidth  = juce::jmin (idealSize.getWidth()  + (needsV ? sb : 0), maxW);
        const int viewportHeight = juce::jmin (idealSize.getHeight() + (needsH ? sb : 0), maxH);
        viewport->setScrollBarsShown (needsV, needsH);
        viewport->setSize (viewportWidth, viewportHeight);

        juce::DialogWindow::LaunchOptions opts;
        opts.content.setOwned (viewport);
        opts.dialogTitle = title;
        opts.dialogBackgroundColour = juce::Colour (0xFF0D0D14);
        opts.escapeKeyTriggersCloseButton = true;
        opts.useNativeTitleBar = true;
        opts.resizable = allowResize; // Network Audio passes false: fixed-size window
        opts.launchAsync();
    }

    void showGranularPlayer()
    {
        if (editor != nullptr) editor->showGrainTab();
    }

    void showAudioSettings()
    {
        launchScrollableSettingsDialog (new AudioOnlySettingsComponent (deviceManager), "Audio Settings");
    }

    void showNetworkAudioSettings()
    {
        auto* comp = new juce::MetroNetworkAudioSettingsSelector (deviceManager, networkAudio.get(), false);
        launchScrollableSettingsDialog (comp, "Network Audio", false);
    }

    void showNetworkMidiSettings()
    {
        if (networkMidiManager == nullptr)
            return;

        auto* panel = new NetworkMidiPanel (*networkMidiManager, 1);
        panel->setSize (860, 820);   // tall enough for the whole "How to connect" text
        launchScrollableSettingsDialog (panel, "Network MIDI", true);
    }

    /** Takes a MIDI input away from the instrument/thru/RTP callbacks (control surface). */
    void releaseMidiInputFromHost (const juce::String& id)
    {
        deviceManager.removeMidiInputDeviceCallback (id, &player);
        deviceManager.removeMidiInputDeviceCallback (id, &RtpMidiInputForwarder::instance());
        if (midiRouter != nullptr)
            deviceManager.removeMidiInputDeviceCallback (id, midiRouter.get());
        registeredMidiInputIds.removeString (id);
        deviceManager.setMidiInputDeviceEnabled (id, false);
    }

    void returnMidiInputToHost (const juce::String& id)
    {
        if (registeredMidiInputIds.contains (id)) return;
        deviceManager.setMidiInputDeviceEnabled (id, true);
        deviceManager.addMidiInputDeviceCallback (id, &player);
        if (midiRouter != nullptr)
            deviceManager.addMidiInputDeviceCallback (id, midiRouter.get());
        deviceManager.addMidiInputDeviceCallback (id, &RtpMidiInputForwarder::instance());
        registeredMidiInputIds.add (id);
    }

    void showMidiHub()
    {
        if (controlSurface == nullptr || midiRouter == nullptr || networkMidiManager == nullptr || processor == nullptr)
            return;

        MidiHubHost h { deviceManager, *controlSurface, *midiRouter, *networkMidiManager,
                        processor->abletonLink, processor->sequencer,
                        [this] (const juce::String& id) { return registeredMidiInputIds.contains (id); },
                        [this] (const juce::String& id) { returnMidiInputToHost (id); },
                        [this] (const juce::String& id) { releaseMidiInputFromHost (id); },
                        [this] { showNetworkMidiSettings(); } };
        launchScrollableSettingsDialog (new MidiHubComponent (std::move (h)), "MIDI", true);
    }

    void showAbout()
    {
        juce::AlertWindow::showMessageBoxAsync (
            juce::AlertWindow::InfoIcon, "XIVA Standalone",
            "XIVA Sampler + Sequencer\nVersion 1.0\n\nPowered by JUCE.\n\nCharacter effect modes (Global EQ) are independent\nimplementations inspired by the open-source Airwindows\nplug-ins by Chris Johnson (MIT licence).");
    }

    /** Registers every available, eligible MIDI input that is not registered yet, and forgets
        registered inputs that have disappeared (unplugged, USB reset, sleep/wake) so that they are
        opened again when they come back. Without this a keyboard that reconnected after start-up
        stayed dead until the app was restarted ("MIDI stops responding at random times"). */
    void rescanMidiInputs()
    {
        if (controlSurface == nullptr || midiRouter == nullptr)
            return;

        const auto available = juce::MidiInput::getAvailableDevices();

        for (const auto& id : registeredMidiInputIds.strings)   // copy-safe: we only remove after the loop
        {
            bool still = false;
            for (const auto& d : available)
                if (d.identifier == id) { still = true; break; }
            if (! still)
                staleMidiInputIds.add (id);
        }
        for (const auto& id : staleMidiInputIds)
        {
            deviceManager.removeMidiInputDeviceCallback (id, &player);
            deviceManager.removeMidiInputDeviceCallback (id, &RtpMidiInputForwarder::instance());
            deviceManager.removeMidiInputDeviceCallback (id, midiRouter.get());
            deviceManager.setMidiInputDeviceEnabled (id, false);
            registeredMidiInputIds.removeString (id);
        }
        staleMidiInputIds.clear();

        for (const auto& input : available)
        {
            if (registeredMidiInputIds.contains (input.identifier))
                continue;
            if (controlSurface->claimsInput (input))
                continue;   // reserved for the control surface: never reaches the instrument
            if (MidiInputRoles::isOff (input.name))
                continue;   // switched Off in the MIDI window
            deviceManager.setMidiInputDeviceEnabled (input.identifier, true);
            deviceManager.addMidiInputDeviceCallback (input.identifier, &player);
            deviceManager.addMidiInputDeviceCallback (input.identifier, midiRouter.get());
            deviceManager.addMidiInputDeviceCallback (input.identifier, &RtpMidiInputForwarder::instance());
            registeredMidiInputIds.add (input.identifier);
        }
    }

    juce::StringArray staleMidiInputIds;
    int midiRescanTick = 0;

    void timerCallback() override
    {
        if (++midiRescanTick >= 5)   // timer runs at 5 Hz -> rescan once a second
        {
            midiRescanTick = 0;
            rescanMidiInputs();
        }

        if (processor == nullptr || networkMidiManager == nullptr)
            return;

        const auto& seq = processor->sequencer;
        networkMidiManager->setSelectedDevice (seq.getSelectedNetworkMidiDevice());

        // Children of a network audio track carry their own device id and peer
        // (there is no separate device track), so configure each device id once
        // from whichever of its tracks comes first.
        std::set<int> configuredDevices;
        for (int i = 0; i < seq.getNumTracks(); ++i)
        {
            const auto info = seq.getTrackInfo (i);
            if (info.type != TrackType::NetworkMidi || info.networkMidiPeer.isEmpty()
                || info.midiOutPort.isNotEmpty()   // sends to a physical port: no RTP session needed
                || ! configuredDevices.insert (info.networkMidiDeviceId).second)
                continue;

            networkMidiManager->configureDevice (info.networkMidiDeviceId, info.networkMidiPeer, info.name);
            if (networkMidiManager->getDeviceInfo (info.networkMidiDeviceId).state == RtpMidiSession::State::Off)
                networkMidiManager->startDevice (info.networkMidiDeviceId, 5004);
        }

        for (int id = 1; id <= NetworkMidiManager::kMaxDevices; ++id)
        {
            const auto state = networkMidiManager->getDeviceInfo (id).state;
            seq.setNetworkMidiLinkState (id, (int) state);
        }
    }

    void updateDeviceLatency()
    {
        if (processor == nullptr) return;
        float ms = 0.f;
        if (auto* d = deviceManager.getCurrentAudioDevice())
            if (d->getCurrentSampleRate() > 0.0)
                ms = (float) (1000.0 * (d->getOutputLatencyInSamples() + d->getCurrentBufferSizeSamples()) / d->getCurrentSampleRate());
        processor->sequencer.setDeviceLatencyMs (ms);
    }

    void changeListenerCallback (juce::ChangeBroadcaster*) override
    {
        updateDeviceLatency();
        if (midiRouter != nullptr) midiRouter->refresh();
    }

    juce::AudioDeviceManager deviceManager;
    juce::AudioProcessorPlayer player;
    juce::StringArray registeredMidiInputIds;
    std::unique_ptr<MidiRouter> midiRouter;
    std::unique_ptr<MackieControlSurface> controlSurface;
    std::unique_ptr<SliceInputTap> sliceInputTap;
    std::unique_ptr<MetroNetworkAudio> networkAudio;
    std::unique_ptr<NetworkMidiManager> networkMidiManager;
    std::unique_ptr<NetworkAudioAutoTrack> autoTrack;
    std::unique_ptr<NetworkAudioProcessor> processor;
    std::unique_ptr<XivaEditor> editor;
    std::unique_ptr<juce::MenuBarComponent> menuBar;
    std::unique_ptr<juce::FileChooser> fileChooser;
    juce::File currentProjectFile;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainWindow)
};
