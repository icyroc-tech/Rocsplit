#include "MainComponent.h"

MainComponent::MainComponent() : progressBar (progress)
{
    formatManager.registerBasicFormats();

    titleLabel.setText ("RocSplit", juce::dontSendNotification);
    titleLabel.setFont (juce::Font (26.0f, juce::Font::bold));
    titleLabel.setColour (juce::Label::textColourId, juce::Colour (0.45f, 0.76f, 1.0f));
    addAndMakeVisible (titleLabel);

    brandLabel.setText ("K R A V Y N   A U D I O", juce::dontSendNotification);
    brandLabel.setFont (juce::Font (12.0f, juce::Font::bold));
    brandLabel.setColour (juce::Label::textColourId, juce::Colour (0.96f, 0.76f, 0.32f));
    addAndMakeVisible (brandLabel);

    songLabel.setText ("Drop a song here, or choose one. (WAV / MP3 / FLAC / M4A)",
                       juce::dontSendNotification);
    songLabel.setColour (juce::Label::textColourId, juce::Colours::lightgrey);
    addAndMakeVisible (songLabel);

    for (auto* b : { &chooseSongButton, &outputButton, &separateButton, &activateButton })
    {
        b->addListener (this);
        addAndMakeVisible (b);
    }
    separateButton.setColour (juce::TextButton::buttonColourId, juce::Colour (0.96f, 0.76f, 0.32f));
    separateButton.setColour (juce::TextButton::textColourOffId, juce::Colours::black);

    qualityBox.addItem ("Best quality", 1);
    qualityBox.addItem ("Fast", 2);
    qualityBox.setSelectedId (1);
    addAndMakeVisible (qualityBox);

    for (auto* t : { &tglVocals, &tglDrums, &tglBass, &tglOther, &tglInstrumental, &tglLimiter })
    {
        t->setToggleState (true, juce::dontSendNotification);
        addAndMakeVisible (t);
    }
    tglLimiter.setToggleState (false, juce::dontSendNotification);

    outputFolder = juce::File::getSpecialLocation (juce::File::userMusicDirectory)
                       .getChildFile ("RocSplit Stems");
    outputButton.setButtonText ("Output: " + outputFolder.getFileName());

    licenseEditor.setTextToShowWhenEmpty ("Paste your STEM1 license key...",
                                          juce::Colours::grey);
    addAndMakeVisible (licenseEditor);

    addAndMakeVisible (progressBar);
    statusLabel.setColour (juce::Label::textColourId, juce::Colours::lightgrey);
    addAndMakeVisible (statusLabel);
    licenseLabel.setColour (juce::Label::textColourId, juce::Colour (0.96f, 0.76f, 0.32f));
    addAndMakeVisible (licenseLabel);

    // Machine code: keys are locked to a machine, so the buyer sends
    // this code to Kravyn Audio to get their key. Read-only editor so
    // the text is selectable/copyable, plus a one-click copy button.
    machineHintLabel.setText ("This PC's machine code \xe2\x80\x94 send it to Kravyn Audio "
                              "to get your license key:",
                              juce::dontSendNotification);
    machineHintLabel.setColour (juce::Label::textColourId, juce::Colours::lightgrey);
    addAndMakeVisible (machineHintLabel);
    machineCodeEditor.setReadOnly (true);
    machineCodeEditor.setMultiLine (false);
    machineCodeEditor.setText (Licensing::machineCode(), juce::dontSendNotification);
    addAndMakeVisible (machineCodeEditor);
    copyCodeButton.addListener (this);
    addAndMakeVisible (copyCodeButton);

    logBox.setMultiLine (true);
    logBox.setReadOnly (true);
    addAndMakeVisible (logBox);

    refreshLicenseUI();
    refreshSeparateEnabled();
    setSize (720, 668);

    // Soft license check-in on launch (async; a failure changes
    // nothing, a "revoked" answer drops the app back to trial).
    runCheckIn();
}

void MainComponent::runCheckIn()
{
    auto* app = juce::JUCEApplication::getInstance();
    Licensing::checkInAsync (app != nullptr ? app->getApplicationVersion() : juce::String(),
        [this] (Licensing::CheckInResult result) { onCheckInResult (result); });
}

void MainComponent::onCheckInResult (Licensing::CheckInResult result)
{
    if (result == Licensing::CheckInResult::Revoked)
        log ("This license has been revoked \xe2\x80\x94 contact Kravyn Audio.");
    refreshLicenseUI();
    refreshSeparateEnabled();
}

MainComponent::~MainComponent() = default;

void MainComponent::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0.07f, 0.075f, 0.09f));
}

void MainComponent::resized()
{
    auto area = getLocalBounds().reduced (18);
    titleLabel.setBounds (area.removeFromTop (34));
    brandLabel.setBounds (area.removeFromTop (18));
    area.removeFromTop (10);
    songLabel.setBounds (area.removeFromTop (22));
    auto row = area.removeFromTop (30);
    chooseSongButton.setBounds (row.removeFromLeft (150));
    row.removeFromLeft (10);
    qualityBox.setBounds (row.removeFromLeft (170));
    area.removeFromTop (8);
    auto toggles = area.removeFromTop (28);
    int tw = 105;
    tglVocals.setBounds (toggles.removeFromLeft (tw));
    tglDrums.setBounds (toggles.removeFromLeft (tw));
    tglBass.setBounds (toggles.removeFromLeft (tw));
    tglOther.setBounds (toggles.removeFromLeft (tw));
    tglInstrumental.setBounds (toggles.removeFromLeft (130));
    tglLimiter.setBounds (toggles.removeFromLeft (tw));
    area.removeFromTop (8);
    auto orow = area.removeFromTop (30);
    outputButton.setBounds (orow.removeFromLeft (260));
    area.removeFromTop (10);
    separateButton.setBounds (area.removeFromTop (40));
    area.removeFromTop (10);
    progressBar.setBounds (area.removeFromTop (22));
    statusLabel.setBounds (area.removeFromTop (22));
    area.removeFromTop (8);
    auto lrow = area.removeFromTop (30);
    licenseEditor.setBounds (lrow.removeFromRight (getWidth() - 130));
    activateButton.setBounds (lrow);
    licenseLabel.setBounds (area.removeFromTop (22));
    area.removeFromTop (6);
    machineHintLabel.setBounds (area.removeFromTop (20));
    auto mrow = area.removeFromTop (28);
    copyCodeButton.setBounds (mrow.removeFromRight (100));
    mrow.removeFromRight (8);
    machineCodeEditor.setBounds (mrow);
    area.removeFromTop (8);
    logBox.setBounds (area);
}

bool MainComponent::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (auto& f : files)
        if (formatManager.findFormatForFileExtension (juce::File (f).getFileExtension()) != nullptr)
            return true;
    return false;
}

void MainComponent::filesDropped (const juce::StringArray& files, int, int)
{
    if (files.size() > 0)
    {
        songFile = juce::File (files[0]);
        songLabel.setText (songFile.getFileName(), juce::dontSendNotification);
        refreshSeparateEnabled();
    }
}

void MainComponent::buttonClicked (juce::Button* b)
{
    if (b == &chooseSongButton) chooseSong();
    else if (b == &outputButton) chooseOutputFolder();
    else if (b == &separateButton) startSeparation();
    else if (b == &activateButton)
    {
        const auto status = Licensing::activateKey (licenseEditor.getText());
        if (status == Licensing::Status::Valid)
            licenseEditor.clear();
        log (Licensing::statusMessage (status));
        refreshLicenseUI();
        refreshSeparateEnabled();
        if (status == Licensing::Status::Valid)
            runCheckIn();   // soft check-in on activation
    }
    else if (b == &copyCodeButton)
    {
        juce::SystemClipboard::copyTextToClipboard (Licensing::machineCode());
        log ("Machine code copied.");
    }
}

void MainComponent::chooseSong()
{
    chooser = std::make_unique<juce::FileChooser> ("Choose a song", juce::File(),
                                                   "*.wav;*.mp3;*.flac;*.m4a;*.aif;*.aiff");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [this] (const juce::FileChooser& fc)
        {
            auto f = fc.getResult();
            if (f.existsAsFile())
            {
                songFile = f;
                songLabel.setText (f.getFileName(), juce::dontSendNotification);
                refreshSeparateEnabled();
            }
        });
}

void MainComponent::chooseOutputFolder()
{
    chooser = std::make_unique<juce::FileChooser> ("Output folder", outputFolder);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
        [this] (const juce::FileChooser& fc)
        {
            auto f = fc.getResult();
            if (f.isDirectory())
            {
                outputFolder = f;
                outputButton.setButtonText ("Output: " + f.getFileName());
            }
        });
}

void MainComponent::refreshLicenseUI()
{
    auto lic = Licensing::storedLicense();
    if (lic.valid)
        licenseLabel.setText ("Licensed to " + lic.name, juce::dontSendNotification);
    else if (lic.status == Licensing::Status::Valid && lic.staleCheckIn)
        licenseLabel.setText ("Connect to the internet once to refresh your license.",
                              juce::dontSendNotification);
    else if (lic.status == Licensing::Status::LegacyKey)
        licenseLabel.setText ("Key issued before machine locking \xe2\x80\x94 contact Kravyn "
                              "Audio for a free replacement key",
                              juce::dontSendNotification);
    else if (lic.status == Licensing::Status::WrongMachine)
        licenseLabel.setText ("Stored key is locked to a different machine",
                              juce::dontSendNotification);
    else
        licenseLabel.setText ("Free trial: " + juce::String (Licensing::trialRemaining())
                                  + " of 3 separations left",
                              juce::dontSendNotification);
}

void MainComponent::refreshSeparateEnabled()
{
    separateButton.setEnabled (songFile.existsAsFile() && Licensing::canSeparate()
                               && ! engine.isRunning());
}

void MainComponent::startSeparation()
{
    if (! Licensing::canSeparate())
    {
        log ("Trial separations are used up. Activate a license key to keep going.");
        return;
    }

    SeparatorEngine::Request req;
    req.inputFile = songFile;
    req.outputFolder = outputFolder;
    req.bestQuality = qualityBox.getSelectedId() == 1;
    req.stemsVocals = tglVocals.getToggleState();
    req.stemsDrums = tglDrums.getToggleState();
    req.stemsBass = tglBass.getToggleState();
    req.stemsOther = tglOther.getToggleState();
    req.instrumental = tglInstrumental.getToggleState();
    req.limiterOn = tglLimiter.getToggleState();

    progress = 0.0;
    statusLabel.setText ("Separating...", juce::dontSendNotification);
    separateButton.setEnabled (false);

    const bool licensed = Licensing::isLicensed();
    engine.start (req,
        [this] (double frac, const juce::String& status)
        {
            juce::MessageManager::callAsync ([this, frac, status]
            {
                progress = frac;
                statusLabel.setText (status, juce::dontSendNotification);
            });
        },
        [this, licensed] (bool ok, const juce::String& message, const juce::Array<juce::File>& outputs)
        {
            juce::MessageManager::callAsync ([this, ok, message, outputs, licensed]
            {
                progress = ok ? 1.0 : 0.0;
                statusLabel.setText (message, juce::dontSendNotification);
                log (message);
                for (auto& f : outputs)
                    log ("  -> " + f.getFullPathName());
                if (ok && ! licensed)
                {
                    Licensing::recordTrialSeparation();
                    refreshLicenseUI();
                }
                refreshSeparateEnabled();
            });
        });
}

void MainComponent::log (const juce::String& line)
{
    logBox.moveCaretToEnd();
    logBox.insertTextAtCaret (line + "\n");
}
