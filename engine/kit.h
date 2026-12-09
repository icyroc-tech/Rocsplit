#pragma once
// RocSplit drum KIT SPLITTING engine — portable C++ (no JUCE dependency).
//
// A C++ port of the Mac app's Split Drums engine
// (~/StemSeparator/drumsplit.py driving model_mdx23c.py's TFC_TDF_net,
// the MDX23C-DrumSep model by aufr33/jarredou). The separated drums
// stem goes in; six kit pieces come out — kick, snare, toms, hh
// (hi-hat), ride, crash — in the model's instrument order, which is
// also the Mac's STEMS list.
//
// The demix replicates MSST's generic demix exactly as drumsplit.py
// runs it:
//   * the mix is reflect-padded by a 97,920-sample border on both
//     ends when it is longer than twice the border,
//   * 130,560-sample chunks advance at a 32,640 step (num_overlap 4),
//     each windowed with a linear fade over its outer 13,056 samples
//     (the first chunk's fade-in and the last chunk's fade-out are
//     flattened to 1, as in the reference),
//   * weighted sums are divided by the window counter, the border is
//     stripped, and NaNs become 0.
// The network itself runs as an ONNX graph (mdx23c-drumsep.onnx —
// the checkpoint's weights in the model's own architecture, exported
// from the PyTorch reference) between the host-side torch-compatible
// STFT/iSTFT pair in engine/stft.h (the mdx* functions): the graph
// takes a (1, 4, 1024, T) spectrogram and returns (1, 6, 4, 1024, T),
// the same split the SCNet graph uses.
//
// Used by the RocSplit Windows app (via Source/KitEngine.cpp) and the
// console harness. All sample formats are float32, stereo, 44,100 Hz.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "engine.h"  // kSampleRate, kChannels, ProgressCallback

namespace rocsplit {

inline constexpr int kNumKitPieces = 6;
inline constexpr int kKitChunkSamples = 130560;  // drumsplit chunk_size

// Piece order = the model's instrument order (drumsplit.py STEMS).
enum class KitPiece : int {
    Kick = 0, Snare = 1, Toms = 2, HiHat = 3, Ride = 4, Crash = 5
};
inline const char* kitPieceName(KitPiece p) {
    switch (p) {
        case KitPiece::Kick:  return "kick";
        case KitPiece::Snare: return "snare";
        case KitPiece::Toms:  return "toms";
        case KitPiece::HiHat: return "hh";
        case KitPiece::Ride:  return "ride";
        case KitPiece::Crash: return "crash";
    }
    return "?";
}

class KitSeparator {
public:
    // Loads mdx23c-drumsep.onnx from modelDir. numThreads <= 0 uses
    // the same 6 intra-op threads as the separation engine.
    static std::unique_ptr<KitSeparator> create(const std::string& modelDir,
                                                std::string* error = nullptr,
                                                int numThreads = 0);
    ~KitSeparator();
    KitSeparator(const KitSeparator&) = delete;
    KitSeparator& operator=(const KitSeparator&) = delete;

    // Splits a planar stereo drums stem (kChannels * numFrames
    // floats) into the six kit pieces. piecesOut must hold
    // kNumKitPieces * kChannels * numFrames floats, laid out
    // piece-major then channel: index ((piece * kChannels) + ch) *
    // numFrames + t. Pieces are NOT clamped here — drumsplit.py
    // clamps to [-1, 1] when it writes its 16-bit WAVs, and so does
    // the caller. Returns false and sets *error on failure.
    bool split(const float* planar, std::size_t numFrames, float* piecesOut,
               std::string* error = nullptr,
               const ProgressCallback& progress = {});

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    explicit KitSeparator(std::unique_ptr<Impl> impl);
};

}  // namespace rocsplit
