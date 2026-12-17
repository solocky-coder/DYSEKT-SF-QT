#pragma once

#include <juce_audio_utils/juce_audio_utils.h>
#include "../ui/SharpCorners.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include "../network/MetroNetworkAudio.h"
#include "NetworkAudioLabels.h"
#include "../network/NetworkAudioChannelState.h"
#include "../bench/BenchLookAndFeel.h"
#include "NetworkAudioProcessor.h"
#include "Utf8Text.h"

class NetworkAudioSettingsComponent : public juce::Component,
                                       private juce::Timer
{
public:
    static constexpr int kDirectUsbPort = 9000;

    explicit NetworkAudioSettingsComponent (juce::AudioDeviceManager& deviceManager,
                                             MetroNetworkAudio* networkAudioIn,
                                             bool showDeviceSelectorIn = false)
        : audioSelector (deviceManager, 0, 2, 1, 2, false, false, false, false),
          networkAudio (networkAudioIn),
          sourceModel (networkAudioIn),
          directUsbProgress (directUsbProgressValue)
    {
        showDeviceSelector = showDeviceSelectorIn;
        NetworkAudioProcessor::setActiveNetworkAudio (networkAudioIn);
        setLookAndFeel (&settingsLookAndFeel);

        constexpr int kDeviceCardHeight = 2 * 10 + 380;   // taller: input device/channel rows now show too
        constexpr int kSectionGapOuter = 14;
        // +38: the Connection card now has room for its progress bar and connect-info row;
        // +24: the Sources list shows two full 64 px rows instead of about 1.6.
        constexpr int kExtraH = 38 + 24;
        // 980 was laid out around a 260 px device card; the card is now 120 px taller, which only
        // matters when it is shown (the card-less variant subtracts the ORIGINAL card height).
        constexpr int kOriginalDeviceCardHeight = 2 * 10 + 260;
        setSize (980, (showDeviceSelector ? 980 + (kDeviceCardHeight - kOriginalDeviceCardHeight)
                                          : 980 - kOriginalDeviceCardHeight - kSectionGapOuter) + kExtraH);

        if (showDeviceSelector)
            addAndMakeVisible (audioSelector);
        else
            audioSelector.setVisible (false);

        networkTitle.setText ("NETWORK AUDIO", juce::dontSendNotification);
        networkTitle.setFont (juce::Font (18.0f, juce::Font::bold));
        networkTitle.setColour (juce::Label::textColourId, juce::Colours::white);
        addAndMakeVisible (networkTitle);

        transportLabel.setText (utf8 ("AOO • Direct isolated USB or SonoBus / LAN"), juce::dontSendNotification);
        transportLabel.setColour (juce::Label::textColourId, juce::Colours::lightgrey);
        addAndMakeVisible (transportLabel);
        latencyProfileLabel.setText ("Latency", juce::dontSendNotification);
        latencyProfileLabel.setColour (juce::Label::textColourId, juce::Colours::lightgrey);
        addAndMakeVisible (latencyProfileLabel);

        latencyProfileBox.addItem ("Normal", 1);
        latencyProfileBox.addItem ("Low", 2);
        latencyProfileBox.addItem ("Ultra-low", 3);
        devMgrPtr = &deviceManager;
#if XIVA_HAS_AOO
        if (networkAudio != nullptr)
        {
            const auto lp = networkAudio->getLatencyProfile();
            latencyProfileBox.setSelectedId (lp == MetroNetworkAudio::LatencyProfile::Low ? 2
                                           : lp == MetroNetworkAudio::LatencyProfile::UltraLow ? 3 : 1, juce::dontSendNotification);
        }
        else
#endif
            latencyProfileBox.setSelectedId (1, juce::dontSendNotification);
        latencyReadout.setColour (juce::Label::textColourId, juce::Colours::lightgrey);
        latencyReadout.setFont (juce::Font (13.0f));
        addAndMakeVisible (latencyReadout);
        latencyProfileBox.onChange = [this]
        {
            userPickedProfile = true;
#if XIVA_HAS_AOO
            if (networkAudio == nullptr) return;
            switch (latencyProfileBox.getSelectedId())
            {
                case 2: networkAudio->setLatencyProfile (MetroNetworkAudio::LatencyProfile::Low); break;
                case 3: networkAudio->setLatencyProfile (MetroNetworkAudio::LatencyProfile::UltraLow); break;
                case 1:
                default: networkAudio->setLatencyProfile (MetroNetworkAudio::LatencyProfile::Normal); break;
            }
#endif
        };
        addAndMakeVisible (latencyProfileBox);

        directUsbButton.setClickingTogglesState (true);
        directUsbButton.setTooltip ("Starts/stops the AOO audio stream over the USB link. "
                                    "The link itself is set up on the Apple USB Share tab.");
        // Reopen-safe: the settings view is only a UI surface. If the AOO
        // backend is already running, reflect its live transport mode instead
        // of resetting the button to OFF and making an active stream look idle.
        const bool directUsbActive = networkAudio != nullptr
                                   && networkAudio->isRunning()
                                   && networkAudio->isDirectMode();
        directUsbButton.setToggleState (directUsbActive, juce::dontSendNotification);
        updateDirectUsbButtonText();
        directUsbButton.setColour (juce::TextButton::textColourOffId, juce::Colours::white);
        directUsbButton.setColour (juce::TextButton::textColourOnId, juce::Colours::white);
        addAndMakeVisible (directUsbButton);

        // This is deliberately a TextButton rather than JUCE's ToggleButton.
        // It is the service master switch: ON starts the network backend and
        // OFF disconnects and stops it. The button text also makes the state
        // unambiguous without relying on a checkbox glyph.
        enableButton.setClickingTogglesState (true);
        // Reopen-safe: show the actual backend state. Opening this panel must
        // never turn an active network engine into a displayed OFF state.
        const bool networkAudioActive = networkAudio != nullptr
                                      && networkAudio->isRunning()
                                      && getNetworkAudioChannelState().enabled.load (std::memory_order_relaxed);
        enableButton.setToggleState (networkAudioActive, juce::dontSendNotification);
        updateEnableButtonText();
        enableButton.onClick = [this]
        {
            setNetworkAudioEnabled (enableButton.getToggleState());
        };
        addAndMakeVisible (enableButton);

        channelTitle.setText ("NETWORK AUDIO CHANNEL", juce::dontSendNotification);
        channelTitle.setFont (juce::Font (17.0f, juce::Font::bold));
        channelTitle.setColour (juce::Label::textColourId, juce::Colours::white);
        addAndMakeVisible (channelTitle);

        deviceLabel.setText ("Device", juce::dontSendNotification);
        gainLabel.setText ("Gain", juce::dontSendNotification);
        for (auto* label : { &deviceLabel, &gainLabel })
        {
            label->setColour (juce::Label::textColourId, juce::Colours::lightgrey);
            addAndMakeVisible (*label);
        }

        // Everything below the Device row acts on the selected device only: its tracks in
        // the Arranger and Mixer. Pan stays on the tracks themselves (Arranger / Mixer).
        deviceBox.setTooltip ("The controls below apply to this device's tracks only.");
        deviceBox.onChange = [this]
        {
            const int index = deviceBox.getSelectedId() - 1;
            selectedDeviceKey = juce::isPositiveAndBelow (index, (int) deviceKeys.size()) ? deviceKeys[(size_t) index] : 0;
            syncDeviceControls();
        };
        addAndMakeVisible (deviceBox);

        gainSlider.setRange (-60.0, 6.0, 0.1);
        gainSlider.setValue (0.0, juce::dontSendNotification);
        gainSlider.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
        gainSlider.setTooltip ("Sets the gain of every track from the selected device.");
        addAndMakeVisible (gainSlider);

        gainValueLabel.setColour (juce::Label::textColourId, juce::Colours::white);
        gainValueLabel.setJustificationType (juce::Justification::centredRight);
        addAndMakeVisible (gainValueLabel);

        gainSlider.onValueChange = [this]
        {
            gainValueLabel.setText (juce::String (gainSlider.getValue(), 1) + " dB", juce::dontSendNotification);
            if (! syncingDeviceControls)
                NetworkAudioProcessor::setNetworkSourceGainDb (selectedDeviceKey, (float) gainSlider.getValue());
        };
        gainValueLabel.setText ("-", juce::dontSendNotification);

        muteButton.setButtonText ("Mute");
        muteButton.onClick = [this]
        {
            if (! syncingDeviceControls)
                NetworkAudioProcessor::setNetworkSourceMuted (selectedDeviceKey, muteButton.getToggleState());
        };
        addAndMakeVisible (muteButton);

        soloButton.setButtonText ("Solo");
        soloButton.onClick = [this]
        {
            if (! syncingDeviceControls)
                NetworkAudioProcessor::setNetworkSourceSolo (selectedDeviceKey, soloButton.getToggleState());
        };
        addAndMakeVisible (soloButton);

        recordArmButton.setButtonText ("Record Arm");
        recordArmButton.setTooltip ("Arms or disarms recording for this device's tracks. "
                                    "Each track's own R button arms just that track.");
        recordArmButton.onClick = [this]
        {
            if (! syncingDeviceControls)
                NetworkAudioProcessor::setNetworkSourceRecordArm (selectedDeviceKey, recordArmButton.getToggleState());
        };
        addAndMakeVisible (recordArmButton);

        monitorButton.setButtonText ("Monitor");
        monitorButton.setTooltip ("Off: this device is still recorded when armed, but not heard.");
        monitorButton.onClick = [this]
        {
            if (! syncingDeviceControls)
                NetworkAudioProcessor::setNetworkSourceMonitor (selectedDeviceKey, monitorButton.getToggleState());
        };
        addAndMakeVisible (monitorButton);

        refreshDeviceBox();
        syncDeviceControls();

        serverLabel.setText ("Server", juce::dontSendNotification);
        portLabel.setText ("Port", juce::dontSendNotification);
        userLabel.setText ("User", juce::dontSendNotification);
        groupLabel.setText ("Group", juce::dontSendNotification);
        passwordLabel.setText ("Password", juce::dontSendNotification);
        for (auto* label : { &serverLabel, &portLabel, &userLabel, &groupLabel, &passwordLabel })
        {
            label->setColour (juce::Label::textColourId, juce::Colours::lightgrey);
            addAndMakeVisible (*label);
        }

        serverEditor.setText (MetroNetworkAudio::defaultServer, false);
        portEditor.setText (juce::String (MetroNetworkAudio::defaultServerPort), false);
        userEditor.setText ("METRO", false);
        groupEditor.setText ("studio", false);
        passwordEditor.setPasswordCharacter ('*');

        for (auto* editor : { &serverEditor, &portEditor, &userEditor, &groupEditor, &passwordEditor })
        {
            editor->setColour (juce::TextEditor::backgroundColourId, juce::Colour (0xFF191922));
            editor->setColour (juce::TextEditor::textColourId, juce::Colours::white);
            editor->setEnabled (false);
            addAndMakeVisible (*editor);
        }

        publicGroupButton.setButtonText ("Public group");
        publicGroupButton.setEnabled (false);
        addAndMakeVisible (publicGroupButton);

        const bool networkEnabled = enableButton.getToggleState();
        setNetworkControlEnabled (networkEnabled);
        directUsbButton.setVisible (true);
        directUsbButton.onClick = [this]
        {
            if (networkAudio == nullptr || ! enableButton.getToggleState())
            {
                directUsbButton.setToggleState (false, juce::dontSendNotification);
                updateDirectUsbButtonText();
                updateDirectUsbInstructions (false);
                updateStatus ("Enable Network audio before using Direct USB");
                return;
            }

            updateDirectUsbButtonText();

#if XIVA_HAS_AOO
            networkAudio->disconnect();
            networkAudio->disconnectDirectPeers();
            networkAudio->stop();
            if (directUsbButton.getToggleState())
            {
                // A wired (direct) link needs far less buffering than Wi-Fi/LAN: default to Low
                // unless the user chose a profile themselves.
                if (! userPickedProfile && networkAudio->getLatencyProfile() == MetroNetworkAudio::LatencyProfile::Normal)
                {
                    networkAudio->setLatencyProfile (MetroNetworkAudio::LatencyProfile::Low);
                    latencyProfileBox.setSelectedId (2, juce::dontSendNotification);
                }
                if (! networkAudio->startDirect (kDirectUsbPort))
                {
                    directUsbButton.setToggleState (false, juce::dontSendNotification);
                    updateDirectUsbButtonText();
                    updateDirectUsbInstructions (false);
                    updateStatus ("Could not start direct USB AOO backend");
                    return;
                }
                // Prime the reserved Apple USB peer addresses at the same UDP
                // port shown in the Direct USB instructions. Each isolated NCM
                // adapter uses its own /24 (.99 through .102). This is important
                // for AUv3-hosted SonoBus, which may wait for an incoming AOO
                // invite before emitting its first packet. Runtimes remain
                // invisible until a peer responds, so unused slots are harmless.
                const char* directPeers[] =
                {
                    "192.168.99.2",
                    "192.168.100.2",
                    "192.168.101.2",
                    "192.168.102.2"
                };
                int configuredPeers = 0;
                for (const auto* peer : directPeers)
                    if (networkAudio->connectDirectPeer (peer, kDirectUsbPort, 0))
                        ++configuredPeers;

                updateStatus (utf8 ("Direct USB — waiting for Apple device"));
                updateDirectUsbInstructions (true, configuredPeers);
            }
            else
            {
                updateDirectUsbInstructions (false);
                if (! networkAudio->start())
                    updateStatus ("Could not start AOO network backend");
                else
                    updateStatus (directUsbButton.getToggleState()
                              ? utf8 ("Ready — Direct USB audio")
                              : utf8 ("Ready — local Wi-Fi/LAN audio"));
            }
#endif
        };

        connectButton.onClick = [this] { connectClicked(); };
        addAndMakeVisible (connectButton);

        disconnectButton.onClick = [this] { disconnectClicked(); };
        addAndMakeVisible (disconnectButton);

        addAndMakeVisible (statusLabel);

        directUsbProgressLabel.setColour (juce::Label::textColourId, juce::Colours::lightgrey);
        directUsbProgressLabel.setFont (juce::Font (14.0f));
        directUsbProgressLabel.setText ("USB connection: idle", juce::dontSendNotification);
        addAndMakeVisible (directUsbProgressLabel);

        directUsbProgressValue = 0.0;
        directUsbProgress.setTextToDisplay ("");
        addAndMakeVisible (directUsbProgress);

        directUsbInfoButton.setColour (juce::TextButton::textColourOffId, juce::Colour (0xFF7FE0EC));
        directUsbInfoButton.onClick = [this] { showDirectUsbInfoPopup(); };
        directUsbInfoButton.setVisible (false);
        addAndMakeVisible (directUsbInfoButton);

        updateStatus (networkEnabled
                          ? (networkAudio != nullptr && networkAudio->isRunning()
                                 ? utf8 ("Connected — waiting for network sources")
                                 : utf8 ("Ready — local Wi-Fi/LAN audio"))
                          : "Disabled");

        sourcesLabel.setText ("Sources", juce::dontSendNotification);
        sourcesLabel.setColour (juce::Label::textColourId, juce::Colours::white);
        sourcesLabel.setFont (juce::Font (15.0f, juce::Font::bold));
        addAndMakeVisible (sourcesLabel);

        sourceModel.onLabelChanged = [this] { refreshSources(); };
        sourceList.setModel (&sourceModel);
        sourceList.setColour (juce::ListBox::backgroundColourId, juce::Colour (0xFF111118));
        sourceList.setColour (juce::ListBox::outlineColourId, juce::Colour (0xFF30303A));
        sourceList.setOutlineThickness (1);
        sourceList.setRowHeight (64);
        addAndMakeVisible (sourceList);

        logPanelState ("PANEL open");

        startTimerHz (10);
    }

    // Marks panel open/close in metro-aoo-log.txt together with the live backend
    // state the panel read, so a capture proves the reopen and what it showed.
    void logPanelState (const juce::String& tag) const
    {
        const bool running = networkAudio != nullptr && networkAudio->isRunning();
        const bool direct  = running && networkAudio->isDirectMode();
        const bool enabled = getNetworkAudioChannelState().enabled.load (std::memory_order_relaxed);

        MetroNetworkAudio::logDiagnostic (tag
            + " backendRunning=" + juce::String (running ? 1 : 0)
            + " directMode="     + juce::String (direct ? 1 : 0)
            + " channelEnabled=" + juce::String (enabled ? 1 : 0)
            + " switchNetwork="  + juce::String (enableButton.getToggleState() ? 1 : 0)
            + " switchUsb="      + juce::String (directUsbButton.getToggleState() ? 1 : 0));
    }

    ~NetworkAudioSettingsComponent() override
    {
        logPanelState ("PANEL close");
        stopTimer();
        sourceList.setModel (nullptr);
        setLookAndFeel (nullptr);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xFF0D0D14));
        for (auto* panel : { &devicePanelBounds, &channelPanelBounds, &connectionPanelBounds, &sourcesPanelBounds })
        {
            if (panel->isEmpty())
                continue;
            g.setColour (juce::Colour (0xFF15151C));
            xivaSharp::fill (g, panel->toFloat(), 8.0f);
            g.setColour (juce::Colour (0xFF2A2A34));
            xivaSharp::draw (g, panel->toFloat(), 8.0f, 1.0f);
        }
    }

    // AUDIT: none of this panel's toggle-style controls (the two TextButton
    // toggles, plus the ToggleButton checkboxes) previously had any border —
    // BenchLookAndFeel::drawButtonBackground only ever fills a flat rectangle
    // (theme.button when off, theme.accent when on), with no outline drawn at
    // any point. That made an OFF toggle pixel-identical to a plain one-shot
    // action button (Connect / Join, Disconnect) — see the "Network audio:
    // OFF" confusion this session started from. Framing every toggle here,
    // drawn after children so it's never occluded, fixes that without
    // touching the shared LookAndFeel (and therefore without changing how
    // one-shot buttons look anywhere else in the app).
    void paintOverChildren (juce::Graphics& g) override
    {
        const auto& theme = getTheme();

        auto frame = [&] (const juce::Component& c, bool on)
        {
            if (! c.isVisible())
                return;
            g.setColour (on ? theme.accent : theme.separator);
            xivaSharp::draw (g, c.getBounds().toFloat().expanded (3.0f), 3.0f, on ? 1.6f : 1.0f);
        };

        frame (enableButton,      enableButton.getToggleState());
        frame (directUsbButton,   directUsbButton.getToggleState());
        frame (muteButton,        muteButton.getToggleState());
        frame (soloButton,        soloButton.getToggleState());
        frame (recordArmButton,   recordArmButton.getToggleState());
        frame (monitorButton,     monitorButton.getToggleState());
        frame (publicGroupButton, publicGroupButton.getToggleState());
    }

    juce::TextButton& getDirectUsbButton() noexcept { return directUsbButton; }

    /** The connect-info button is only meant to appear once direct USB mode has produced its
        text, and only while the AOO page is showing. Used by the page switcher. */
    void applyDirectUsbInfoVisibility (bool pageVisible) noexcept
    {
        directUsbInfoButton.setVisible (pageVisible && directUsbInfoText.isNotEmpty());
    }

    /** Keeps the page title visible on the other tab too (it sits left of the tab buttons). */
    void setNetworkTitleVisible (bool v) noexcept { networkTitle.setVisible (v); }

    void resized() override
    {
        constexpr int kPad = 16;
        constexpr int kLabelColW = 100;
        constexpr int kValueColW = 70;
        constexpr int kRowH = 24;
        constexpr int kRowGap = 8;
        constexpr int kSectionGap = 14;
        constexpr int kCardPad = 10;

        auto area = getLocalBounds().reduced (kPad);
        auto headerRow = area.removeFromTop (26);
        networkTitle.setBounds (headerRow.removeFromLeft (300));
        area.removeFromTop (2);
        transportLabel.setBounds (area.removeFromTop (18));
        area.removeFromTop (kSectionGap);

        if (showDeviceSelector)
        {
            auto deviceCardArea = area.removeFromTop (2 * kCardPad + 380);
            devicePanelBounds = deviceCardArea;
            audioSelector.setBounds (deviceCardArea.reduced (kCardPad));
            area.removeFromTop (kSectionGap);
        }
        else
        {
            devicePanelBounds = {};
        }

        auto channelCardArea = area.removeFromTop (2 * kCardPad + 18 + kRowGap + 5 * kRowH + 4 * kRowGap);
        channelPanelBounds = channelCardArea;
        auto channelInner = channelCardArea.reduced (kCardPad);
        channelTitle.setBounds (channelInner.removeFromTop (18));
        channelInner.removeFromTop (kRowGap);

        auto channelHeaderRow = channelInner.removeFromTop (kRowH);
        enableButton.setBounds (channelHeaderRow.removeFromLeft (220));
        channelHeaderRow.removeFromLeft (10);
        directUsbButton.setBounds (channelHeaderRow.removeFromLeft (140));
        channelInner.removeFromTop (kRowGap);

        auto latencyRow = channelInner.removeFromTop (kRowH);
        latencyProfileLabel.setBounds (latencyRow.removeFromLeft (kLabelColW));
        latencyProfileBox.setBounds (latencyRow.removeFromLeft (160));
        latencyReadout.setBounds (latencyRow.reduced (10, 0));
        channelInner.removeFromTop (kRowGap);

        auto deviceRow = channelInner.removeFromTop (kRowH);
        deviceLabel.setBounds (deviceRow.removeFromLeft (kLabelColW));
        deviceBox.setBounds (deviceRow);
        channelInner.removeFromTop (kRowGap);

        auto gainRow = channelInner.removeFromTop (kRowH);
        gainLabel.setBounds (gainRow.removeFromLeft (kLabelColW));
        gainValueLabel.setBounds (gainRow.removeFromRight (kValueColW));
        gainRow.removeFromRight (10);
        gainSlider.setBounds (gainRow);
        channelInner.removeFromTop (kRowGap);

        constexpr int kToggleGap = 8; // clearance so each toggle's frame stays visually separate
        auto toggleRow = channelInner.removeFromTop (kRowH);
        toggleRow.removeFromLeft (kLabelColW);
        muteButton.setBounds (toggleRow.removeFromLeft (70));
        toggleRow.removeFromLeft (kToggleGap);
        soloButton.setBounds (toggleRow.removeFromLeft (70));
        toggleRow.removeFromLeft (kToggleGap);
        recordArmButton.setBounds (toggleRow.removeFromLeft (100));
        toggleRow.removeFromLeft (kToggleGap);
        monitorButton.setBounds (toggleRow.removeFromLeft (90));
        area.removeFromTop (kSectionGap);

        constexpr int kInstructionsH = kRowH; // single-line clickable prompt, not an inline text block

        auto connectionCardArea = area.removeFromTop (2 * kCardPad + 3 * kRowH + 2 * kRowGap
                                                        + (kRowGap + 6) + 30 + 8 + kRowH
                                                        + kRowGap + (kRowH + 6)       // progress row
                                                        + kRowGap + kInstructionsH);
        connectionPanelBounds = connectionCardArea;
        auto connectionInner = connectionCardArea.reduced (kCardPad);

        auto row = connectionInner.removeFromTop (kRowH);
        serverLabel.setBounds (row.removeFromLeft (kLabelColW));
        portEditor.setBounds (row.removeFromRight (90));
        row.removeFromRight (8);
        portLabel.setBounds (row.removeFromRight (40));
        row.removeFromRight (8);
        serverEditor.setBounds (row);
        connectionInner.removeFromTop (kRowGap);

        row = connectionInner.removeFromTop (kRowH);
        userLabel.setBounds (row.removeFromLeft (kLabelColW));
        auto userField = row.removeFromLeft ((row.getWidth() - 70) / 2);
        userEditor.setBounds (userField);
        row.removeFromLeft (8);
        groupLabel.setBounds (row.removeFromLeft (54));
        groupEditor.setBounds (row);
        connectionInner.removeFromTop (kRowGap);

        row = connectionInner.removeFromTop (kRowH);
        passwordLabel.setBounds (row.removeFromLeft (kLabelColW));
        passwordEditor.setBounds (row.removeFromLeft (200));
        row.removeFromLeft (12);
        publicGroupButton.setBounds (row.removeFromLeft (120));
        connectionInner.removeFromTop (kRowGap + 6);

        auto buttonRow = connectionInner.removeFromTop (30);
        buttonRow.removeFromLeft (kLabelColW);
        connectButton.setBounds (buttonRow.removeFromLeft (150));
        buttonRow.removeFromLeft (10);
        disconnectButton.setBounds (buttonRow.removeFromLeft (110));
        connectionInner.removeFromTop (8);

        auto statusRow = connectionInner.removeFromTop (kRowH);
        statusRow.removeFromLeft (kLabelColW);
        statusLabel.setBounds (statusRow);
        connectionInner.removeFromTop (kRowGap);

        auto progressRow = connectionInner.removeFromTop (kRowH + 6);
        progressRow.removeFromLeft (kLabelColW);
        directUsbProgressLabel.setBounds (progressRow.removeFromTop (kRowH));
        directUsbProgress.setBounds (progressRow.reduced (0, 3));
        connectionInner.removeFromTop (kRowGap);

        auto instructionsRow = connectionInner.removeFromTop (kInstructionsH);
        instructionsRow.removeFromLeft (kLabelColW);
        directUsbInfoButton.setBounds (instructionsRow.removeFromLeft (280));
        area.removeFromTop (kSectionGap);

        sourcesPanelBounds = area;
        auto sourcesInner = area.reduced (kCardPad);
        sourcesLabel.setBounds (sourcesInner.removeFromTop (22));
        sourcesInner.removeFromTop (6);
        sourceList.setBounds (sourcesInner);
    }

private:
    // getAllAddresses() returns every interface JUCE can see, including
    // junk that's never a usable connection target: link-local autoconfig
    // (169.254.0.0/16 — what Windows assigns an adapter that got no DHCP
    // reply), multicast (224.0.0.0-239.255.255.255), and loopback. Left
    // unfiltered, the instructions turned into an 11-address wall of text
    // — that was the actual unreadability problem, not just the label's size.
    static bool isUsableDirectUsbAddress (const juce::IPAddress& addr)
    {
        if (addr.isNull() || addr.isIPv6)
            return false;
        if (addr == juce::IPAddress::local())
            return false;
        if (addr.address[0] == 169 && addr.address[1] == 254)
            return false;
        if (addr.address[0] >= 224)
            return false;
        return true;
    }

    // Builds the connect-info text and drives the small clickable prompt;
    // the actual readable display is the popup in showDirectUsbInfoPopup().
    //
    // configuredPeers is how many of the hardcoded candidate addresses
    // connectDirectPeer() accepted locally (valid IP string, backend
    // running). AOO direct mode is UDP and connectDirectPeer() performs no
    // handshake, so this count says nothing about whether a device is
    // actually plugged in or listening on the other end — don't word the
    // popup as if a peer has "responded".
    void updateDirectUsbInstructions (bool visible, int configuredPeers = 0)
    {
        juce::ignoreUnused (configuredPeers);

        if (! visible)
        {
            directUsbInfoButton.setVisible (false);
            directUsbInfoText = {};
            directUsbProgressLabel.setText ("USB connection: idle", juce::dontSendNotification);
            directUsbProgressValue = 0.0;
            return;
        }

        // Direct USB uses one isolated subnet per Apple NCM adapter. The
        // Windows-side addresses are .1 and the Apple peers are .2 on the
        // reserved .99-.102 subnets.
        constexpr int directUsbPort = kDirectUsbPort;

        directUsbInfoText =
            "USB Direct peers:\n"
            "  192.168.99.2:" + juce::String (directUsbPort) + "\n"
            "  192.168.100.2:" + juce::String (directUsbPort) + "\n"
            "  192.168.101.2:" + juce::String (directUsbPort) + "\n"
            "  192.168.102.2:" + juce::String (directUsbPort)
            + "\n\nUse the matching peer address in SonoBus on each iPad.";

        directUsbInfoButton.setButtonText ("SonoBus connect info (4 USB peers)");
        directUsbInfoButton.setVisible (true);
    }

    void showDirectUsbInfoPopup()
    {
        if (directUsbInfoText.isEmpty())
            return;

        juce::AlertWindow::showMessageBoxAsync (
            juce::AlertWindow::InfoIcon,
            "Connect from SonoBus",
            "On the other device, open SonoBus -> Connect Direct and enter:\n\n" + directUsbInfoText,
            "OK",
            this);
    }

    void updateDirectUsbButtonText()
    {
        directUsbButton.setButtonText (directUsbButton.getToggleState() ? "USB AUDIO: ON" : "USB AUDIO: OFF");
        directUsbButton.setColour (juce::TextButton::buttonColourId,
                                   directUsbButton.getToggleState() ? juce::Colour (0xff168c9e)
                                                                    : juce::Colour (0xff2a2a30));
    }

    void updateEnableButtonText()
    {
        const bool enabled = enableButton.getToggleState();
        enableButton.setButtonText (enabled ? "Network audio: ON" : "Network audio: OFF");
    }

    void setNetworkControlEnabled (bool enabled)
    {
        getNetworkAudioChannelState().enabled.store (enabled, std::memory_order_relaxed);
        connectButton.setEnabled (enabled);
        directUsbButton.setEnabled (enabled);
        updateDirectUsbButtonText();
        disconnectButton.setEnabled (enabled);
        serverEditor.setEnabled (enabled);
        portEditor.setEnabled (enabled);
        userEditor.setEnabled (enabled);
        groupEditor.setEnabled (enabled);
        passwordEditor.setEnabled (enabled);
        publicGroupButton.setEnabled (enabled);
        deviceBox.setEnabled (enabled);
        syncDeviceControls();
    }

    // Rebuilds the Device list from the online sources, only when it actually changed
    // (so an open drop-down is not disturbed). Keeps the selection when the device is
    // still there, otherwise selects the first device.
    void refreshDeviceBox()
    {
        std::vector<int64_t> keys;
        juce::StringArray names;
#if XIVA_HAS_AOO
        if (networkAudio != nullptr)
            for (const auto& source : networkAudio->getSources())
            {
                if (! source.online)
                    continue;
                keys.push_back (source.sourceKey);
                names.add (source.user.isNotEmpty() ? source.user : juce::String ("Unknown source"));
            }
#endif
        if (keys == deviceKeys && names == deviceNames)
            return;

        deviceKeys = keys;
        deviceNames = names;

        deviceBox.clear (juce::dontSendNotification);
        for (int i = 0; i < names.size(); ++i)
            deviceBox.addItem (names[i], i + 1);

        int select = 0;
        for (int i = 0; i < (int) keys.size(); ++i)
            if (keys[(size_t) i] == selectedDeviceKey) { select = i; break; }

        if (! keys.empty())
        {
            deviceBox.setSelectedId (select + 1, juce::dontSendNotification);
            selectedDeviceKey = keys[(size_t) select];
        }
        else
        {
            deviceBox.setText ("No device connected", juce::dontSendNotification);
            selectedDeviceKey = 0;
        }
    }

    // Shows the selected device's real state (its tracks) in the controls. The controls are
    // only usable while that device has at least one track to act on.
    void syncDeviceControls()
    {
        const bool networkOn = getNetworkAudioChannelState().enabled.load (std::memory_order_relaxed);
        const auto state = NetworkAudioProcessor::getNetworkSourceState (selectedDeviceKey);
        const bool usable = networkOn && state.numTracks > 0;

        for (auto* c : std::initializer_list<juce::Component*> { &gainSlider, &muteButton, &soloButton,
                                                                  &recordArmButton, &monitorButton })
            c->setEnabled (usable);

        const juce::ScopedValueSetter<bool> guard (syncingDeviceControls, true);
        if (state.numTracks > 0)
        {
            if (muteButton.getToggleState() != state.muted)
                muteButton.setToggleState (state.muted, juce::dontSendNotification);
            if (soloButton.getToggleState() != state.solo)
                soloButton.setToggleState (state.solo, juce::dontSendNotification);
            if (recordArmButton.getToggleState() != state.recordArmed)
                recordArmButton.setToggleState (state.recordArmed, juce::dontSendNotification);
            if (monitorButton.getToggleState() != state.monitor)
                monitorButton.setToggleState (state.monitor, juce::dontSendNotification);
            if (! gainSlider.isMouseButtonDown() && std::abs (gainSlider.getValue() - state.gainDb) > 0.05)
                gainSlider.setValue (state.gainDb, juce::dontSendNotification);
            gainValueLabel.setText (juce::String (state.gainDb, 1) + " dB", juce::dontSendNotification);
        }
        else
        {
            for (auto* b : { &muteButton, &soloButton, &recordArmButton })
                b->setToggleState (false, juce::dontSendNotification);
            monitorButton.setToggleState (true, juce::dontSendNotification);
            gainValueLabel.setText (selectedDeviceKey != 0 ? "no track" : "-", juce::dontSendNotification);
        }
        repaint();   // the toggle frames are painted over the children
    }

    void setNetworkAudioEnabled (bool enabled)
    {
#if XIVA_HAS_AOO
        if (enabled)
        {
            if (networkAudio == nullptr)
            {
                enableButton.setToggleState (false, juce::dontSendNotification);
                updateEnableButtonText();
                setNetworkControlEnabled (false);
                updateStatus ("AOO network audio is unavailable");
                return;
            }

            const bool started = networkAudio->isRunning()
                               || (directUsbButton.getToggleState()
                                       ? networkAudio->startDirect (kDirectUsbPort)
                                       : networkAudio->start());
            if (! started)
            {
                enableButton.setToggleState (false, juce::dontSendNotification);
                updateEnableButtonText();
                setNetworkControlEnabled (false);
                updateDirectUsbInstructions (false);
                updateStatus ("Could not start AOO network backend");
                return;
            }

            setNetworkControlEnabled (true);
            updateEnableButtonText();
            if (directUsbButton.getToggleState())
                updateDirectUsbInstructions (true);
            updateStatus (utf8 ("Ready — local Wi-Fi/LAN audio"));
        }
        else
        {
            if (networkAudio != nullptr)
            {
                networkAudio->disconnect();
                networkAudio->disconnectDirectPeers();
                networkAudio->stop();
            }
            setNetworkControlEnabled (false);
            updateEnableButtonText();
            updateDirectUsbInstructions (false);
            updateStatus ("Disabled");
            refreshSources();
        }
#else
        juce::ignoreUnused (enabled);
        enableButton.setToggleState (false, juce::dontSendNotification);
        updateEnableButtonText();
        setNetworkControlEnabled (false);
        updateStatus ("AOO backend is not enabled in this build");
#endif
    }

    void updateLatencyReadout()
    {
        juce::String t;
        if (devMgrPtr != nullptr)
            if (auto* d = devMgrPtr->getCurrentAudioDevice())
                if (d->getCurrentSampleRate() > 0.0)
                {
                    const double sr = d->getCurrentSampleRate();
                    t << "Audio out " << juce::String (1000.0 * (d->getOutputLatencyInSamples() + d->getCurrentBufferSizeSamples()) / sr, 1)
                      << " ms (" << d->getCurrentBufferSizeSamples() << " smp, " << d->getTypeName() << ")";
                }
#if XIVA_HAS_AOO
        if (networkAudio != nullptr && networkAudio->isRunning())
            t << (t.isEmpty() ? "" : "  |  ") << "Network buffer " << networkAudio->getSinkBufferMs() << " ms"
              << (networkAudio->isDirectMode() ? " (direct)" : "");
#endif
        if (latencyReadout.getText() != t)
            latencyReadout.setText (t, juce::dontSendNotification);
    }

    void timerCallback() override
    {
        updateLatencyReadout();
        refreshSources();
        updateDirectUsbProgress();

        // Stay in step with the device list and with the tracks' own controls in the
        // Arranger and Mixer.
        refreshDeviceBox();
        syncDeviceControls();
    }

    void updateDirectUsbProgress()
    {
        if (! directUsbButton.getToggleState() || networkAudio == nullptr)
        {
            directUsbProgressLabel.setText ("USB connection: idle", juce::dontSendNotification);
            directUsbProgressValue = 0.0;
            return;
        }

        const auto sources = networkAudio->getSources();
        int responding = 0;
        int audioReady = 0;

        for (const auto& source : sources)
        {
            if (! source.online)
                continue;

            ++responding;
            if (source.channels > 0 && source.sampleRate > 0.0)
                ++audioReady;
        }

        responding = juce::jlimit (0, 4, responding);
        audioReady = juce::jlimit (0, 4, audioReady);

        if (audioReady >= 4)
        {
            directUsbProgressLabel.setText (
                juce::String::fromUTF8 ("USB connection: 4/4 devices connected • 4/4 audio ready"),
                juce::dontSendNotification);
        }
        else if (responding > 0)
        {
            directUsbProgressLabel.setText (
                "USB connection: " + juce::String (responding) + juce::String::fromUTF8 ("/4 responding • ")
                + juce::String (audioReady) + "/4 audio ready",
                juce::dontSendNotification);
        }
        else
        {
            directUsbProgressLabel.setText (
                juce::String::fromUTF8 ("USB connection: waiting for Apple USB devices…"),
                juce::dontSendNotification);
        }

        directUsbProgressValue = responding / 4.0;
        directUsbProgress.repaint();
    }

    void connectClicked()
    {
#if XIVA_HAS_AOO
        if (networkAudio == nullptr)
        {
            updateStatus ("AOO network audio is unavailable");
            return;
        }

        if (directUsbButton.getToggleState())
        {
            if (networkAudio->isRunning()) networkAudio->disconnectDirectPeers();
            if (! networkAudio->isRunning() && ! networkAudio->startDirect (kDirectUsbPort))
            {
                updateDirectUsbInstructions (false);
                updateStatus ("Could not start direct USB AOO backend");
                return;
            }

            // Bootstrap all four reserved Apple USB peers immediately. These
            // runtimes are internal AOO handshake state only: they are NOT
            // published as sources until an iPad actually responds. This is
            // important when hosted SonoBus/AUv3 waits for the host invite and
            // does not emit the first packet itself.
            const char* directPeers[] =
            {
                "192.168.99.2",
                "192.168.100.2",
                "192.168.101.2",
                "192.168.102.2"
            };

            int configuredPeers = 0;
            for (const auto* peer : directPeers)
                if (networkAudio->connectDirectPeer (peer, kDirectUsbPort, 0))
                    ++configuredPeers;

            updateStatus (utf8 ("Direct USB backend started; bootstrapping Apple peers"));
            updateDirectUsbInstructions (true, configuredPeers);
            return;
        }

        if (! networkAudio->isRunning())
        {
            if (! networkAudio->start())
            {
                updateStatus ("Could not start AOO network backend");
                return;
            }
        }

        const int port = juce::jmax (1, portEditor.getText().getIntValue());
        if (! networkAudio->connectToServer (serverEditor.getText(), port,
                                             userEditor.getText(), passwordEditor.getText()))
        {
            updateStatus ("AOO connection request was rejected");
            return;
        }

        updateStatus ("Connecting to AOO server...");

        const auto group = groupEditor.getText();
        const auto password = passwordEditor.getText();
        const bool isPublic = publicGroupButton.getToggleState();
        juce::Timer::callAfterDelay (1500, [this, group, password, isPublic]
        {
            if (networkAudio == nullptr || ! networkAudio->isRunning())
                return;

            if (networkAudio->joinGroup (group, password, isPublic))
                updateStatus (utf8 ("Connected — waiting for network sources"));
            else
                updateStatus ("Connected, but group join could not be queued");
        });
#else
        juce::ignoreUnused (networkAudio);
        updateStatus ("AOO backend is not enabled in this build");
#endif
    }

    void disconnectClicked()
    {
#if XIVA_HAS_AOO
        if (networkAudio != nullptr)
        {
            networkAudio->disconnect();
            networkAudio->disconnectDirectPeers();
        }
#endif
        updateDirectUsbInstructions (false);
        updateStatus ("Disconnected");
        refreshSources();
    }

    void refreshSources()
    {
        sourceList.updateContent();
        sourceList.repaint();
        updateHostTimingHint();
    }

    // The AOO sinks run at 48 kHz and use a block size that follows the host
    // callback. Flag a device whose rate or callback size the sinks cannot
    // track, but only while there are sources to hear (and only after a track
    // has pulled audio, which is when the callback format becomes known).
    void updateHostTimingHint()
    {
        juce::String text = "Sources";
        auto colour = juce::Colours::white;

#if XIVA_HAS_AOO
        if (networkAudio != nullptr && sourceModel.getNumRows() > 0)
        {
            const auto timing = networkAudio->getHostTiming();
            if (timing.isKnown() && ! timing.matchesAoo())
            {
                text += "   |   DEVICE " + juce::String (timing.sampleRate, 0) + " Hz / "
                        + juce::String (timing.blockSize)
                        + " samples - USB AUDIO IS TUNED FOR 48000 Hz / "
                        + juce::String (timing.aooBlockSize);
                colour = juce::Colour (0xFFE0A83D);
            }
        }
#endif

        if (sourcesLabel.getText() != text)
        {
            sourcesLabel.setText (text, juce::dontSendNotification);
            sourcesLabel.setColour (juce::Label::textColourId, colour);
        }
    }

    void updateStatus (const juce::String& text)
    {
        auto stateColour = juce::Colours::grey;
        if (text.startsWithIgnoreCase ("Connected"))
            stateColour = juce::Colour (0xFF4CAF50);
        else if (text.startsWithIgnoreCase ("Connecting") || text.startsWithIgnoreCase ("Ready"))
            stateColour = juce::Colour (0xFFE0A83D);
        else if (text.containsIgnoreCase ("could not") || text.containsIgnoreCase ("rejected")
                  || text.containsIgnoreCase ("unavailable"))
            stateColour = juce::Colour (0xFFE05A4C);

        statusLabel.setColour (juce::Label::textColourId, stateColour);
        statusLabel.setText ("STATUS  |  " + text, juce::dontSendNotification);
    }

    class SourceListModel : public juce::ListBoxModel
    {
    public:
        explicit SourceListModel (MetroNetworkAudio* owner) : owner (owner) {}

        // Set by the settings component so the list refreshes after a rename.
        std::function<void()> onLabelChanged;

        // Right-click a Direct USB source to rename it (SonoBus sends no device
        // name over a direct link) or reset it to the default "USB n" name.
        void listBoxItemClicked (int row, const juce::MouseEvent& e) override
        {
#if XIVA_HAS_AOO
            if (owner == nullptr || ! e.mods.isPopupMenu())
                return;

            const auto sources = owner->getSources();
            int visibleRow = 0;
            for (const auto& candidate : sources)
            {
                if (! candidate.online)
                    continue;
                if (visibleRow++ != row)
                    continue;

                if (candidate.peerAddress.isEmpty())
                    return;   // group sources carry their own names

                showRenameMenu (candidate.peerAddress, candidate.user);
                return;
            }
#else
            juce::ignoreUnused (row, e);
#endif
        }

        int getNumRows() override
        {
#if XIVA_HAS_AOO
            if (owner == nullptr)
                return 0;

            const auto sources = owner->getSources();
            int count = 0;
            for (const auto& source : sources)
                if (source.online)
                    ++count;
            return count;
#else
            return 0;
#endif
        }

        void paintListBoxItem (int rowNumber, juce::Graphics& g,
                               int width, int height, bool rowIsSelected) override
        {
#if XIVA_HAS_AOO
            if (owner == nullptr)
                return;
            const auto sources = owner->getSources();
            const MetroNetworkAudio::SourceInfo* source = nullptr;
            int visibleRow = 0;
            for (const auto& candidate : sources)
            {
                if (! candidate.online)
                    continue;
                if (visibleRow++ == rowNumber)
                {
                    source = &candidate;
                    break;
                }
            }
            if (source == nullptr)
                return;

            if (rowIsSelected)
                g.fillAll (juce::Colour (0xFF242430));

            const auto& s = *source;
            const auto name = s.user.isNotEmpty() ? s.user : "Unknown source";
            const auto details = s.group + "  |  "
                               + (s.channels > 0 && s.sampleRate > 0.0
                                      ? juce::String (s.channels) + " ch  |  " + juce::String (s.sampleRate, 0) + " Hz"
                                      : juce::String ("waiting for source format"))
                               + "  |  loss " + juce::String (s.packetLoss * 100.0f, 1) + "%"
                               + (s.strayPacketsPerSec > 0
                                      ? "  |  EXTRA SENDER ON PORT " + juce::String (s.strayPort)
                                            + " - CLOSE THE OTHER SONOBUS"
                                      : juce::String());

            // Live link status: LED + label on the name line, level meter on the
            // details line (meter only while a track is actually reading audio).
            const auto status = describeLinkState (s);
            constexpr int kLedD = 14, kStatusW = 340, kMeterW = 150, kMeterH = 8;

            const float ledY = (float) (height / 2 - kLedD) * 0.5f + 3.0f;
            g.setColour (status.colour);
            g.fillEllipse (12.0f, ledY, (float) kLedD, (float) kLedD);

            const int nameX = 12 + kLedD + 10;
            g.setColour (s.online ? juce::Colours::white : juce::Colours::grey);
            g.setFont (juce::Font (22.0f, juce::Font::bold));
            g.drawText (name, nameX, 3, width - nameX - kStatusW - 20, height / 2, juce::Justification::centredLeft);

            g.setColour (status.colour);
            g.setFont (juce::Font (16.0f, juce::Font::bold));
            g.drawText (status.text, width - kStatusW - 10, 3, kStatusW, height / 2, juce::Justification::centredRight);

            const bool showMeter = s.linkState == MetroNetworkAudio::LinkState::Receiving
                                || s.linkState == MetroNetworkAudio::LinkState::Silent;
            const int detailsW = width - nameX - 10 - (showMeter ? kMeterW + 20 : 0);
            g.setColour (s.strayPacketsPerSec > 0 ? juce::Colour (0xFFE0A83D) : juce::Colours::lightgrey);
            g.setFont (juce::Font (16.0f));
            g.drawText (details, nameX, height / 2, detailsW, height / 2 - 2,
                        juce::Justification::centredLeft);

            if (showMeter)
            {
                const float dB = juce::Decibels::gainToDecibels (s.peakLevel, -60.0f);
                const float fill = juce::jlimit (0.0f, 1.0f, juce::jmap (dB, -60.0f, 0.0f, 0.0f, 1.0f));
                const juce::Rectangle<float> bar ((float) (width - kMeterW - 10),
                                                  (float) (height / 2 + (height / 2 - 2 - kMeterH) / 2),
                                                  (float) kMeterW, (float) kMeterH);
                g.setColour (juce::Colour (0xFF30303A));
                xivaSharp::fill (g, bar, 3.0f);
                g.setColour (s.peakLevel >= 1.0f ? juce::Colour (0xFFE05A4C)          // clipping
                             : dB > -6.0f        ? juce::Colour (0xFFE0A83D)          // hot
                                                 : juce::Colour (0xFF4CAF50));
                xivaSharp::fill (g, bar.withWidth (bar.getWidth() * fill), 3.0f);
            }
#else
            juce::ignoreUnused (rowNumber, g, width, height, rowIsSelected);
#endif
        }

    private:
        void showRenameMenu (const juce::String& address, const juce::String& currentLabel)
        {
            const bool hasOverride = currentLabel != MetroNetworkAudio::defaultSourceLabel (address);

            juce::PopupMenu menu;
            menu.addSectionHeader (address);
            menu.addItem (1, "Rename device...");
            menu.addItem (2, "Reset name to default (" + MetroNetworkAudio::defaultSourceLabel (address) + ")", hasOverride);

            menu.showMenuAsync (juce::PopupMenu::Options(),
                                [this, address, currentLabel] (int choice)
                                {
                                    if (choice == 1)
                                        askForNewLabel (address, currentLabel);
                                    else if (choice == 2)
                                        applyLabel (address, {});
                                });
        }

        void askForNewLabel (const juce::String& address, const juce::String& currentLabel)
        {
            auto* window = new juce::AlertWindow ("Rename device",
                                                  "Name shown for the device at " + address
                                                      + ". Its existing and new tracks use this name.",
                                                  juce::MessageBoxIconType::NoIcon);
            window->addTextEditor ("label", currentLabel, "Name:");
            window->addButton ("Rename", 1, juce::KeyPress (juce::KeyPress::returnKey));
            window->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));

            juce::Component::SafePointer<juce::AlertWindow> safeWindow (window);
            window->enterModalState (true,
                                     juce::ModalCallbackFunction::create ([this, address, safeWindow] (int result)
                                     {
                                         if (result == 1 && safeWindow != nullptr)
                                             applyLabel (address, safeWindow->getTextEditorContents ("label"));
                                     }),
                                     true);
        }

        void applyLabel (const juce::String& address, const juce::String& label)
        {
            if (owner == nullptr)
                return;

#if XIVA_HAS_AOO
            // Remember who carried the old name so tracks already created from this
            // device can be renamed too (not just tracks created afterwards).
            struct Previous { int64_t sourceKey; juce::String label; };
            std::vector<Previous> previous;
            for (const auto& source : owner->getSources())
                if (source.peerAddress == address)
                    previous.push_back ({ source.sourceKey, source.user });
#endif

            owner->setSourceLabel (address, label);
            NetworkAudioLabels::save (owner->getSourceLabels());

#if XIVA_HAS_AOO
            const auto newLabel = label.trim().isNotEmpty() ? label.trim()
                                                            : MetroNetworkAudio::defaultSourceLabel (address);
            int renamedTracks = 0;
            for (const auto& p : previous)
                renamedTracks += NetworkAudioProcessor::renameActiveNetworkAudioTracks (p.sourceKey, p.label, newLabel);

            // Arranger track headers and Mixer rows read the track name when they paint,
            // so repaint every window once to show the new name straight away.
            if (renamedTracks > 0)
                for (int i = 0; i < juce::TopLevelWindow::getNumTopLevelWindows(); ++i)
                    if (auto* window = juce::TopLevelWindow::getTopLevelWindow (i))
                        window->repaint();
#endif

            if (onLabelChanged)
                onLabelChanged();
        }

        struct LinkStatusView { juce::String text; juce::Colour colour; };

        static LinkStatusView describeLinkState (const MetroNetworkAudio::SourceInfo& s)
        {
            using LS = MetroNetworkAudio::LinkState;
            const juce::Colour grey (0xFF8A8A94), blue (0xFF7FA6C9), green (0xFF4CAF50),
                               amber (0xFFE0A83D), red (0xFFE05A4C);
            switch (s.linkState)
            {
                case LS::WaitingForFormat: return { "WAITING FOR FORMAT", grey };
                case LS::ReadyNoTrack:     return { s.rxPacketsPerSec > 0
                                                        ? "READY - NO TRACK YET  |  " + juce::String (s.rxPacketsPerSec) + " pkt/s"
                                                        : juce::String ("READY - NO PACKETS"), blue };
                case LS::Buffering:        return { "BUFFERING", amber };
                case LS::Receiving:        return { "RECEIVING AUDIO", green };
                case LS::Silent:           return { "RECEIVING SILENCE - CHECK IPAD INPUT", amber };
                case LS::NoData:           return { "NO DATA", red };
                case LS::Unknown:          break;
            }
            return { {}, grey };
        }

        MetroNetworkAudio* owner = nullptr;
    };

    BenchLookAndFeel settingsLookAndFeel;
    bool showDeviceSelector = false;

protected:
    // Exposed so a derived settings view (e.g. MetroNetworkAudioSettingsSelector)
    // can lay out an alternate full-page view using the same content region,
    // without duplicating this class's layout constants.
    juce::Rectangle<int> devicePanelBounds, channelPanelBounds, connectionPanelBounds, sourcesPanelBounds;

private:
    juce::AudioDeviceSelectorComponent audioSelector;
    MetroNetworkAudio* networkAudio = nullptr;

    juce::Label networkTitle;
    juce::Label transportLabel;
    juce::TextButton directUsbButton;
    juce::Label latencyProfileLabel;
    juce::ComboBox latencyProfileBox;
    juce::Label latencyReadout;
    juce::AudioDeviceManager* devMgrPtr = nullptr;
    bool userPickedProfile = false;
    juce::TextButton enableButton { "Network audio: OFF" };
    juce::Label channelTitle;
    juce::Label deviceLabel;
    juce::ComboBox deviceBox;
    std::vector<int64_t> deviceKeys;      // sourceKey per Device entry (entry id = index + 1)
    juce::StringArray deviceNames;
    int64_t selectedDeviceKey = 0;        // the device the controls below act on (0 = none)
    bool syncingDeviceControls = false;   // true while the controls are being updated from state
    juce::Label gainLabel;
    juce::Slider gainSlider;
    juce::Label gainValueLabel;
    juce::ToggleButton muteButton;
    juce::ToggleButton soloButton;
    juce::ToggleButton recordArmButton;
    juce::ToggleButton monitorButton;
    juce::Label serverLabel;
    juce::TextEditor serverEditor;
    juce::Label portLabel;
    juce::TextEditor portEditor;
    juce::Label userLabel;
    juce::TextEditor userEditor;
    juce::Label groupLabel;
    juce::TextEditor groupEditor;
    juce::Label passwordLabel;
    juce::TextEditor passwordEditor;
    juce::ToggleButton publicGroupButton;
    juce::TextButton connectButton { "Connect / Join" };
    juce::TextButton disconnectButton { "Disconnect" };
    juce::Label statusLabel;
    juce::Label directUsbProgressLabel;
    double directUsbProgressValue = 0.0;
    juce::ProgressBar directUsbProgress;
    juce::TextButton directUsbInfoButton { "SonoBus connect info" };
    juce::String directUsbInfoText;
    juce::Label sourcesLabel;
    juce::ListBox sourceList;
    SourceListModel sourceModel;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (NetworkAudioSettingsComponent)
};