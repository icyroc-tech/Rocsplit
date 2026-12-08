#pragma once
// RocSplit separation engine — portable C++ (no JUCE dependency).
//
// A C++ port of the Mac app's ONNX engine
// (~/workspace/stem-sep/mac/separate_onnx.py, switched 2026-11-28):
//
//   * Fast = SCNet-large alone (Mac tier "scnet"): the mix is
//     standardized by its mono mean/std, cut into 485,100-sample
//     segments at a 0.5 step with linear crossfades, and each segment
//     runs the SCNet graph (mix_spec (1,4,2049,T) -> stems_spec
//     (1,16,2049,T)) between a windowless normalized STFT/iSTFT pair —
//     the MSST demix pipeline, replicating run_large.py.
//   * Best = 0.75 * SCNet-large + 0.25 * Spleeter 4stems (Mac tier
//     "blend"): Spleeter runs its four magnitude models over a Hann
//     STFT, builds soft ratio masks with the model card's band
//     extension, and the two engines' stems are blended per sample —
//     replicating run_blend.py. A stem is scaled by 0.999/peak only if
//     the blend would clip past 1.0.
//
// Both models are MIT-licensed (SCNet-large weights per starrytong/SCNet
// issue #35; Spleeter pretrained 4stems per the Spleeter JOSS paper).
// This engine REPLACES the previous separation core the app shipped
// before 2026-12-08: that core's weights are not cleared for commercial
// use (provided only for scientific purposes), so they are gone from
// the tree entirely.
//
// Used by the RocSplit Windows app and the console harness. All sample
// formats are float32, stereo, 44,100 Hz.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace rocsplit {

inline constexpr int kSampleRate = 44100;
inline constexpr int kChannels = 2;
inline constexpr int kNumStems = 4;
inline constexpr int kSegmentSamples = 485100;  // SCNet segment (11 s)
inline constexpr double kSegmentStep = 0.5;     // Mac STEP
inline constexpr int kNfft = 4096;
inline constexpr int kHop = 1024;

// Blend weights (Mac separate_onnx.py W_SCNET / W_SPLEETER).
inline constexpr double kBlendScnet = 0.75;
inline constexpr double kBlendSpleeter = 0.25;

// Stem order matches the SCNet graph output order (and the Mac SOURCES
// list): drums, bass, other, vocals.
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

// Quality tiers, mirroring the Mac app's Best/Fast picker.
enum class Quality : int { Fast = 0, Best = 1 };

// Called after each work unit (an SCNet segment, then — in Best mode —
// each Spleeter stem model) with (units done, units total).
using ProgressCallback = std::function<void(int done, int total)>;

class Separator {
public:
    // Loads the models from modelDir, which must contain
    // scnet-large.onnx and, for Quality::Best, spleeter/{vocals,drums,
    // bass,other}.onnx. numThreads <= 0 uses the Mac engine's 6 intra-op
    // threads (inter-op is always 1, as in the reference).
    static std::unique_ptr<Separator> create(const std::string& modelDir,
                                             Quality quality,
                                             std::string* error = nullptr,
                                             int numThreads = 0);
    ~Separator();
    Separator(const Separator&) = delete;
    Separator& operator=(const Separator&) = delete;

    // Separates interleaved stereo float32 input (numFrames frames).
    // stemsOut must hold kNumStems * kChannels * numFrames floats, laid
    // out stem-major then channel: index ((stem * kChannels) + ch) *
    // numFrames + t. Returns false and sets *error on failure.
    bool separate(const float* interleaved, std::size_t numFrames, float* stemsOut,
                  std::string* error = nullptr,
                  const ProgressCallback& progress = {});

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    explicit Separator(std::unique_ptr<Impl> impl);
};

}  // namespace rocsplit
