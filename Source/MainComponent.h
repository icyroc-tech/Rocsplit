#pragma once
#include <juce_gui_extra/juce_gui_extra.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include "SeparatorEngine.h"
#include "Licensing.h"

// RocSplit (Windows edition) — main window. Mirrors the Mac app's core flow:
// pick a song -> quality + stem toggles -> SEPARATE -> stems in the output
// folder. Same licensing (STEM1 keys, 3 free trial separations).
class MainComponent : public juce::Component,
                      public juce::FileDragAndDropTarget,
                      private juce::TextButton::Listener
{
public:
    MainComponent();
    ~MainComponent() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void filesDropped (const juce::StringArray& files, int x, int y) override;

private:
    void buttonClicked (juce::Button*) override;
    void chooseSong();
    void chooseOutputFolder();
    void runCheckIn();
    void onCheckInResult (Licensing::CheckInResult result);
    void refreshLicenseUI();
    void refreshSeparateEnabled();
    void startSeparation();
    void log (const juce::String& line);

    juce::Colour ice { 0.45f, 0.76f, 1.0f, 1.0f };
    juce::Colour gold { 0.96f, 0.76f, 0.32f, 1.0f };

    juce::Label titleLabel, brandLabel, songLabel, statusLabel, licenseLabel;
    juce::Label machineHintLabel;
    juce::TextEditor machineCodeEditor;
    juce::TextButton chooseSongButton { "Choose song..." }, outputButton { "Output folder..." };
    juce::TextButton separateButton { "SEPARATE" }, activateButton { "Activate" };
    juce::TextButton copyCodeButton { "Copy code" };
    juce::ComboBox qualityBox;
    juce::ToggleButton tglVocals { "Vocals" }, tglDrums { "Drums" }, tglBass { "Bass" },
                       tglOther { "Other" }, tglInstrumental { "Instrumental" },
                       tglLimiter { "Limiter" };
    juce::TextEditor licenseEditor;
    juce::ProgressBar progressBar;
    double progress = 0.0;
    juce::TextEditor logBox;

    juce::File songFile, outputFolder;
    juce::AudioFormatManager formatManager;
    SeparatorEngine engine;
    std::unique_ptr<juce::FileChooser> chooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainComponent)
};
