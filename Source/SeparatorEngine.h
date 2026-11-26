#pragma once
#include <juce_core/juce_core.h>
#include <functional>

// Separation engine interface. The real engine is the ONNX Runtime build of
// HTDemucs proven in the RocSplit plugin project (phase 1, 2026-10-29):
// the ONNX core graph takes the real-stacked spectrogram + waveform; the
// host owns STFT/iSTFT and Demucs-weighted chunking. That C++ engine is
// shared between this app and the plugin — see ../rocsplit-plugin/onnx/.
// Until the engine is linked (ROCSPLIT_ENGINE_ONNX), start() reports the
// not-linked state honestly instead of faking a separation.
class SeparatorEngine
{
public:
    struct Request
    {
        juce::File inputFile;
        juce::File outputFolder;
        bool bestQuality = true;              // Best = htdemucs_ft, Fast = htdemucs
        bool stemsVocals = true, stemsDrums = true, stemsBass = true, stemsOther = true;
        bool instrumental = true;             // mixdown of the RAW separation's drums+bass+other,
                                              // regardless of which stems are kept as loose files.
                                              // Do NOT build it from the kept stems: on the Mac that
                                              // silently produced no instrumental when only
                                              // vocals+instrumental were kept (bug Sean hit 2026-11-13).
        bool limiterOn = false;
        double limiterCeilingDb = -1.0;
        double trimInSec = 0.0, trimOutSec = 0.0;   // 0/0 = full song
    };

    using ProgressFn = std::function<void (double fraction, const juce::String& status)>;
    using DoneFn = std::function<void (bool success, const juce::String& message,
                                       const juce::Array<juce::File>& outputs)>;

    void start (Request request, ProgressFn progress, DoneFn done);
    void cancel();
    bool isRunning() const { return running; }

private:
    std::atomic<bool> running { false };
    std::atomic<bool> cancelled { false };
    std::unique_ptr<juce::Thread> worker;
};
