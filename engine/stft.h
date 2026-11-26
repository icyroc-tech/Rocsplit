#pragma once
// Host-side spectral transforms matching demucs (HTDemucs._spec/_magnitude/
// _mask/_ispec in demucs/htdemucs.py, built on demucs/spec.py) in convention:
//
//   * periodic Hann window, nfft = 4096, hop = 1024
//   * torch.stft(normalized=True): frames scaled by 1/sqrt(nfft)
//   * torch.istft(normalized=True): weighted overlap-add divided by the
//     squared-window envelope, scaled by sqrt(nfft) (empirically verified:
//     istft(normalized=False) is exactly the plain WOLA inverse, and the
//     normalized=True result is sqrt(nfft) times it)
//   * center=True reflect padding on both transforms
//   * _spec's own reflect pad1d (3*hop/2 on the left) plus its crop of the
//     Nyquist bin and of the first/last two frames
//   * cac=True stacking: audio channel c contributes [real, imag] as
//     stacked channels 2c and 2c+1
//
// Layouts:
//   spec z:      [channel][frame][freq]  complex, freq count = kFreqBins
//   magnitude:   [2*channel][freq][frame] float (the ONNX core's input)

#include <complex>
#include <vector>

#include "engine.h"

namespace rocsplit::dsp {

inline constexpr int kFreqBins = kNfft / 2;      // 2048 (Nyquist bin cropped)
inline constexpr int kFreqBinsFull = kNfft / 2 + 1;  // 2049 inside _ispec

// Frames produced by _spec for a waveform of `length` samples: ceil(len/hop).
inline int specFrames(int length) { return (length + kHop - 1) / kHop; }

// HTDemucs._spec: planar input x[channel][length] -> z (layout above),
// framesOut = specFrames(length).
void spec(const float* x, int channels, int length,
          std::vector<std::complex<float>>& z, int& framesOut);

// HTDemucs._magnitude with cac=True: z -> real-stacked magnitude tensor.
void magnitude(const std::complex<float>* z, int channels, int frames,
               float* mag);

// HTDemucs._ispec for ONE channel: z is [frame][freq] (kFreqBins bins,
// `frames` frames as produced by spec()); writes `length` samples to out.
void ispec(const std::complex<float>* z, int frames, int length, float* out);

}  // namespace rocsplit::dsp
