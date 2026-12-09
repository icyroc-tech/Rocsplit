#include "MainComponent.h"
#include "RocLog.h"

namespace
{
    juce::String statusName (Licensing::Status s)
    {
        switch (s)
        {
            case Licensing::Status::Valid:        return "valid";
            case Licensing::Status::LegacyKey:    return "legacy (pre-locking v1 key)";
            case Licensing::Status::WrongMachine: return "wrong machine";
            case Licensing::Status::Invalid:
            default:                              return "invalid";
        }
    }
}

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

    for (auto* b : { &chooseSongButton, &outputButton, &separateButton, &activateButton,
                     &splitDrumsButton })
    {
        b->addListener (this);
        addAndMakeVisible (b);
    }
    tglKitSplit.setToggleState (true, juce::dontSendNotification);
    addAndMakeVisible (tglKitSplit);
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

    // Diagnostics: the app keeps a plain-text log of everything it
    // does (see RocLog.h). These two buttons are how a tester gets
    // that log to us when something breaks on their machine.
    diagLabel.setText ("If something doesn't work right, save the log and email it to us "
                       "\xe2\x80\x94 it shows us exactly what the app did.",
                       juce::dontSendNotification);
    diagLabel.setFont (juce::Font (12.0f));
    diagLabel.setColour (juce::Label::textColourId, juce::Colours::lightgrey);
    addAndMakeVisible (diagLabel);
    for (auto* b : { &saveLogButton, &emailLogButton })
    {
        b->addListener (this);
        addAndMakeVisible (b);
    }

    logBox.setMultiLine (true);
    logBox.setReadOnly (true);
    addAndMakeVisible (logBox);

    // Record the license state this launch started with (outcome
    // only — serial and machine code, never the key itself).
    {
        auto lic = Licensing::storedLicense();
        if (lic.valid)
            RocLog::log ("license", "stored key: valid \xe2\x80\x94 serial " + lic.serial
                                    + ", machine " + Licensing::machineCode());
        else if (lic.status == Licensing::Status::Valid && lic.staleCheckIn)
            RocLog::log ("license", "stored key paused by the 90-day backstop "
                                    "(no successful check-in in over 90 days)");
        else if (lic.status == Licensing::Status::LegacyKey)
            RocLog::log ("license", "stored key is a pre-locking (v1) key "
                                    "\xe2\x80\x94 free replacement needed");
        else if (lic.status == Licensing::Status::WrongMachine)
            RocLog::log ("license", "stored key is locked to a different machine "
                                    "(this machine: " + Licensing::machineCode() + ")");
        else
            RocLog::log ("license", "no valid stored key \xe2\x80\x94 trial mode ("
                                    + juce::String (Licensing::trialRemaining())
                                    + " of 3 separations left)");
    }

    refreshLicenseUI();
    refreshSeparateEnabled();
    setSize (720, 742);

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
    switch (result)
    {
        case Licensing::CheckInResult::Ok:
            RocLog::log ("license", "check-in: ok");
            break;
        case Licensing::CheckInResult::Unknown:
            RocLog::log ("license", "check-in: unknown");
            break;
        case Licensing::CheckInResult::Revoked:
            RocLog::log ("license", "check-in: REVOKED \xe2\x80\x94 license dropped");
            break;
        case Licensing::CheckInResult::Failed:
            RocLog::log ("license", "check-in: no answer (soft failure \xe2\x80\x94 nothing changes)");
            break;
    }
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
    orow.removeFromLeft (10);
    tglKitSplit.setBounds (orow.removeFromLeft (100));
    orow.removeFromLeft (10);
    splitDrumsButton.setBounds (orow.removeFromLeft (130));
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
    diagLabel.setBounds (area.removeFromTop (30));
    auto drow = area.removeFromTop (28);
    saveLogButton.setBounds (drow.removeFromLeft (190));
    drow.removeFromLeft (10);
    emailLogButton.setBounds (drow.removeFromLeft (230));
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
    else if (b == &splitDrumsButton) startKitSplit();
    else if (b == &activateButton)
    {
        const auto status = Licensing::activateKey (licenseEditor.getText());
        // Log the OUTCOME only — never the key text.
        if (status == Licensing::Status::Valid)
            RocLog::log ("license", "activation: valid \xe2\x80\x94 serial "
                                    + Licensing::storedLicense().serial
                                    + ", machine " + Licensing::machineCode());
        else
            RocLog::log ("license", "activation rejected: " + statusName (status)
                                    + " (this machine: " + Licensing::machineCode() + ")");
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
    else if (b == &saveLogButton)  saveLogToDesktop();
    else if (b == &emailLogButton) emailLog();
}

void MainComponent::saveLogToDesktop()
{
    auto f = RocLog::saveCopyToDesktop();
    if (f.existsAsFile())
        log ("Log saved to your Desktop: " + f.getFileName());
    else
        log ("No log file yet \xe2\x80\x94 it starts the next time RocSplit runs a job.");
}

void MainComponent::emailLog()
{
    // A mailto link cannot attach a file, so: put a fresh copy on
    // the Desktop first, then open the tester's mail app addressed
    // to us with the attach step spelled out.
    auto saved = RocLog::saveCopyToDesktop();
    const auto fileName = saved.existsAsFile() ? saved.getFileName()
                                               : juce::String ("RocSplit-log.txt");
    juce::String body = "Hi Kravyn Audio,\n\n"
        "The RocSplit log file is on my Desktop: " + fileName
        + " \xe2\x80\x94 please attach it to this email before sending "
          "(the app cannot attach it for me).\n\n"
        "My Windows version is " + juce::SystemStats::getOperatingSystemName() + ".\n"
        "What I was doing when things went wrong:\n\n";
    juce::URL ("mailto:icyroc@gmail.com")
        .withParameter ("subject", "RocSplit beta log")
        .withParameter ("body", body)
        .launchInDefaultBrowser();
    log ("Your mail app should open with the message ready \xe2\x80\x94 attach "
         + fileName + " from your Desktop before sending.");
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
                               && ! engine.isRunning() && ! kitEngine.isRunning());
    splitDrumsButton.setEnabled (lastDrumsFile.existsAsFile()
                                 && ! engine.isRunning() && ! kitEngine.isRunning());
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

    separationStart = juce::Time::getCurrentTime();
    RocLog::log ("separate", "start: " + songFile.getFileName()
                             + " \xe2\x80\x94 mode " + (req.bestQuality ? "Best" : "Fast")
                             + ", output folder: " + outputFolder.getFullPathName());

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
                const auto elapsed = (juce::Time::getCurrentTime() - separationStart).inSeconds();
                RocLog::log ("separate", juce::String (ok ? "done in " : "FAILED in ")
                                         + juce::String (elapsed, 1) + "s \xe2\x80\x94 " + message);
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
                // One-feed flow (the Mac's autoKit): with Kit split
                // on, this run's drums stem goes straight into the
                // kit splitter, no second press.
                juce::File drumsOut;
                if (ok)
                    for (auto& f : outputs)
                        if (f.getFileName().endsWith ("_drums.wav"))
                            drumsOut = f;
                if (drumsOut.existsAsFile())
                    lastDrumsFile = drumsOut;
                refreshSeparateEnabled();
                if (ok && drumsOut.existsAsFile() && tglKitSplit.getToggleState())
                {
                    RocLog::log ("kit", "auto kit split after separation "
                                        "(Kit split switch on)");
                    startKitSplit();
                }
            });
        });
}

void MainComponent::startKitSplit()
{
    if (kitEngine.isRunning() || engine.isRunning())
        return;

    if (! lastDrumsFile.existsAsFile())
    {
        const auto msg = juce::String ("Split Drums needs a drums stem "
                                       "\xe2\x80\x94 separate a song first "
                                       "with Drums kept on.");
        statusLabel.setText (msg, juce::dontSendNotification);
        log (msg);
        RocLog::log ("kit", "not started: no drums stem found");
        return;
    }

    // "<song> - kit" beside the stems, the Mac's folder pattern.
    auto base = lastDrumsFile.getFileNameWithoutExtension();
    if (base.endsWith ("_drums"))
        base = base.dropLastCharacters (6);

    KitEngine::Request req;
    req.drumsFile = lastDrumsFile;
    req.kitFolder = lastDrumsFile.getParentDirectory()
                        .getChildFile (base + " - kit");

    progress = 0.0;
    statusLabel.setText ("Splitting drums...", juce::dontSendNotification);
    splitDrumsButton.setEnabled (false);
    separateButton.setEnabled (false);

    kitEngine.start (req,
        [this] (double frac, const juce::String& status)
        {
            juce::MessageManager::callAsync ([this, frac, status]
            {
                progress = frac;
                statusLabel.setText (status, juce::dontSendNotification);
            });
        },
        [this] (bool ok, const juce::String& message, const juce::Array<juce::File>& pieces)
        {
            juce::MessageManager::callAsync ([this, ok, message, pieces]
            {
                progress = ok ? 1.0 : 0.0;
                statusLabel.setText (message, juce::dontSendNotification);
                log (message);
                for (auto& f : pieces)
                    log ("  -> " + f.getFullPathName());
                refreshSeparateEnabled();
            });
        });
}

void MainComponent::log (const juce::String& line)
{
    logBox.moveCaretToEnd();
    logBox.insertTextAtCaret (line + "\n");
}
