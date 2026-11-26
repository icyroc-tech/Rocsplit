#pragma once
// RocSplit separation engine — portable C++ (no JUCE dependency).
//
// Wraps the HTDemucs ONNX core (htdemucs_core.onnx: STFT/iSTFT live on the
// host, exactly as in demucs) with a host-side implementation of:
//   * HTDemucs._spec / _magnitude / _mask / _ispec (demucs/htdemucs.py,
//     demucs/spec.py conventions: periodic Hann, normalized STFT with
//     1/sqrt(nfft) scaling, reflect centering, cac=True real stacking),
//   * apply_model's chunking (demucs/apply.py): segment 343,980 samples,
//     25% overlap, triangle transition weights (transition_power = 1),
//     per-chunk center padding to the training length via TensorChunk.padded
//     + center_trim — i.e. the deterministic shifts=0 path of apply_model.
//
// Used by the RocSplit plugin, the Windows app, and the console harness in
// main.cpp. All sample formats are float32, stereo, 44,100 Hz.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace rocsplit {

inline constexpr int kSampleRate = 44100;
inline constexpr int kChannels = 2;
inline constexpr int kNumStems = 4;
inline constexpr int kSegmentSamples = 343980;  // HTDemucs training segment (7.8 s)
inline constexpr int kNfft = 4096;
inline constexpr int kHop = 1024;

// Stem order matches HTDemucs `sources` for the htdemucs model.
enum class Stem : int { Drums = 0, Bass = 1, Other = 2, Vocals = 3 };
inline const char* stemName(Stem s) {
    switch (s) {
        case Stem::Drums: return "drums";
        case Stem::Bass: return "bass";
        case Stem::Other: return "other";
        case Stem::Vocals: return "vocals";
    }
    return "?";
}

// Called after each model segment with (segments done, segments total).
using ProgressCallback = std::function<void(int done, int total)>;

class Separator {
public:
    // Loads the ONNX core. numThreads <= 0 leaves ONNX Runtime's default.
    static std::unique_ptr<Separator> create(const std::string& modelPath,
                                             std::string* error = nullptr,
                                             int numThreads = 0);
    ~Separator();
    Separator(const Separator&) = delete;
    Separator& operator=(const Separator&) = delete;

    // Separates interleaved stereo float32 input (numFrames frames).
    // stemsOut must hold kNumStems * kChannels * numFrames floats, laid out
    // stem-major then channel: index ((stem * kChannels) + ch) * numFrames + t
    // (identical layout to demucs' (sources, channels, time) output).
    // Returns false and sets *error on failure.
    bool separate(const float* interleaved, std::size_t numFrames, float* stemsOut,
                  std::string* error = nullptr,
                  const ProgressCallback& progress = {});

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    explicit Separator(std::unique_ptr<Impl> impl);
};

}  // namespace rocsplit
