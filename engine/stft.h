#pragma once
// Host-side spectral transforms for the SCNet-large + Spleeter engine,
// replicating the Mac reference implementation exactly
// (~/workspace/stem-sep/mac/run_large.py and run_blend.py, numpy):
//
//   * SCNet (run_large.py stft/istft): NO window (rectangular),
//     torch.stft(normalized=True) convention — frames scaled by
//     1/sqrt(nfft), center=True reflect padding; the iSTFT is the plain
//     overlap-add inverse (rectangular window envelope), scaled back by
//     sqrt(nfft), computed in double precision like numpy's complex128
//     path, with the center pad cropped off.
//   * Spleeter (run_blend.py stft/istft): periodic Hann window,
//     UNnormalized rfft, a front zero pad of nfft-hop samples (no center
//     padding), iSTFT by weighted overlap-add divided by the sum of
//     squared window values. All double precision, like the reference
//     (which runs its STFT on the float64 mix).
//
// Layouts:
//   SCNet z:     [frame][freq] complex, freq count = kFreqBinsFull (2049)
//   Spleeter z:  [frame][freq] complex, freq count = kFreqBinsFull (2049)
//   MDX23C z:    [frame][freq] complex, freq count = kMdxBins (1024)

#include <complex>
#include <vector>

#include "engine.h"

namespace rocsplit::dsp {

inline constexpr int kFreqBinsFull = kNfft / 2 + 1;  // 2049
inline constexpr int kSpleeterPad = kNfft - kHop;    // 3072 front zero pad

// --- SCNet ---------------------------------------------------------------
// Frames produced for a segment of `length` samples (length is always a
// multiple of kHop in the engine): length / kHop + 1.
inline int scnetFrames(int length) { return length / kHop + 1; }

// STFT of one channel: x[length] -> z ([frame][freq], scnetFrames(length)
// frames). Reflect-centers like torch.stft(center=True, pad_mode='reflect').
void scnetStft(const float* x, int length,
               std::vector<std::complex<float>>& z, int& framesOut);

// Inverse of scnetStft: z ([frame][freq], `frames` frames) -> out, which
// receives (frames - 1) * kHop samples (the center crop is applied).
void scnetIstft(const std::complex<float>* z, int frames, double* out);

// --- Spleeter --------------------------------------------------------------
// Frames produced for a waveform of `length` samples:
// ceil((kSpleeterPad + length) / kHop).
inline int spleeterFrames(int length) {
    return (kSpleeterPad + length + kHop - 1) / kHop;
}

// STFT of one channel: x[length] (double) -> spec ([frame][freq],
// spleeterFrames(length) frames), periodic Hann, front zero pad.
void spleeterStft(const double* x, int length,
                  std::vector<std::complex<double>>& spec);

// Inverse of spleeterStft: writes `length` samples to out (front pad
// trimmed), dividing by the squared-window envelope where it is > 1e-8.
void spleeterIstft(const std::complex<double>* spec, int frames, int length,
                   double* out);

// --- MDX23C DrumSep --------------------------------------------------------
// The torch.stft / torch.istft pair inside the Mac drumsplit model
// (model_mdx23c.py, class STFT): periodic Hann window, n_fft 2048,
// hop 512, center=True reflect padding, UNnormalized. The forward keeps
// only the first kMdxBins of the 1025 rfft bins (the model's dim_f
// truncation); the inverse zero-pads the spectrum back to 1025 bins
// before the overlap-add, like torch.istft (squared-window envelope
// division where it is > 1e-8, center pad cropped).
inline constexpr int kMdxNfft = 2048;
inline constexpr int kMdxHop = 512;
inline constexpr int kMdxBins = 1024;  // dim_f (of 1025 rfft bins)

// Frames produced for a segment of `length` samples (length is always
// a multiple of kMdxHop in the kit engine): length / kMdxHop + 1.
inline int mdxFrames(int length) { return length / kMdxHop + 1; }

// STFT of one channel: x[length] -> z ([frame][freq], mdxFrames(length)
// frames). Reflect-centers like torch.stft(center=True).
void mdxStft(const float* x, int length,
             std::vector<std::complex<float>>& z, int& framesOut);

// Inverse of mdxStft: z ([frame][freq], kMdxBins bins per frame) ->
// out, which receives (frames - 1) * kMdxHop samples (the center crop
// is applied).
void mdxIstft(const std::complex<float>* z, int frames, double* out);

}  // namespace rocsplit::dsp
