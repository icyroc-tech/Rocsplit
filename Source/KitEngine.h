#pragma once
#include <juce_core/juce_core.h>
#include <functional>

// Drum kit-split interface: runs the MDX23C-DrumSep engine
// (engine/kit.cpp, a C++ port of the Mac app's drumsplit.py) over a
// separated drums stem and writes the six kit pieces — kick, snare,
// toms, hh, ride, crash — as 16-bit WAVs into the kit folder, the
// same deliverable the Mac app produces in its "<song> - kit" folder.
// Linked when ROCSPLIT_ENGINE_ONNX is set; until then, start()
// reports the not-linked state honestly instead of faking a split.
class KitEngine
{
public:
    struct Request
    {
        juce::File drumsFile;    // the separated drums stem to split
        juce::File kitFolder;    // folder to create and fill with pieces
    };

    using ProgressFn = std::function<void (double fraction, const juce::String& status)>;
    using DoneFn = std::function<void (bool success, const juce::String& message,
                                       const juce::Array<juce::File>& pieces)>;

    void start (Request request, ProgressFn progress, DoneFn done);
    void cancel();
    bool isRunning() const { return running; }

private:
    std::atomic<bool> running { false };
    std::atomic<bool> cancelled { false };
    std::unique_ptr<juce::Thread> worker;
};
