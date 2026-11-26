// STFT/iSTFT implementing demucs' exact conventions — see stft.h.
#include "stft.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace rocsplit::dsp {
namespace {

constexpr double kPi = 3.14159265358979323846;

// Iterative radix-2 FFT (n = 4096 here), float precision.
class Fft {
public:
    explicit Fft(int n) : n_(n), rev_(n), roots_(n / 2) {
        int bits = 0;
        while ((1 << bits) < n) ++bits;
        for (int i = 0; i < n; ++i) {
            int r = 0;
            for (int b = 0; b < bits; ++b)
                if (i & (1 << b)) r |= 1 << (bits - 1 - b);
            rev_[i] = r;
        }
        for (int k = 0; k < n / 2; ++k) {
            const double a = -2.0 * kPi * k / n;
            roots_[k] = {(float)std::cos(a), (float)std::sin(a)};
        }
    }

    // Unscaled forward DFT: X[k] = sum_n x[n] * exp(-2 pi i k n / N).
    void forward(std::complex<float>* a) const {
        for (int i = 0; i < n_; ++i) {
            const int j = rev_[i];
            if (j > i) std::swap(a[i], a[j]);
        }
        for (int len = 2; len <= n_; len <<= 1) {
            const int half = len / 2;
            const int step = n_ / len;
            for (int i = 0; i < n_; i += len) {
                for (int k = 0; k < half; ++k) {
                    const std::complex<float> w = roots_[k * step];
                    const std::complex<float> u = a[i + k];
                    const std::complex<float> v = a[i + k + half] * w;
                    a[i + k] = u + v;
                    a[i + k + half] = u - v;
                }
            }
        }
    }

    // Inverse DFT with the 1/N scaling (torch.fft.ifft convention).
    void inverse(std::complex<float>* a) const {
        for (int i = 0; i < n_; ++i) a[i] = std::conj(a[i]);
        forward(a);
        const float s = 1.0f / (float)n_;
        for (int i = 0; i < n_; ++i) a[i] = std::conj(a[i]) * s;
    }

private:
    int n_;
    std::vector<int> rev_;
    std::vector<std::complex<float>> roots_;
};

const Fft& fft() {
    static const Fft f(kNfft);
    return f;
}

// Periodic Hann window (torch.hann_window default), double-computed.
const std::vector<float>& hann() {
    static const std::vector<float> w = [] {
        std::vector<float> v(kNfft);
        for (int i = 0; i < kNfft; ++i)
            v[i] = (float)(0.5 - 0.5 * std::cos(2.0 * kPi * i / kNfft));
        return v;
    }();
    return w;
}

// torch F.pad mode='reflect' index map: mirror about the edge samples,
// edges not repeated (period 2*(len-1)).
inline int reflectIndex(int i, int len) {
    if (len <= 1) return 0;
    const int period = 2 * (len - 1);
    int m = i % period;
    if (m < 0) m += period;
    return m >= len ? period - m : m;
}

}  // namespace

void spec(const float* x, int channels, int length,
          std::vector<std::complex<float>>& z, int& framesOut) {
    const int le = specFrames(length);
    framesOut = le;
    const int pad = kHop / 2 * 3;                        // 1536
    const int padRight = pad + le * kHop - length;
    const int paddedLen = length + pad + padRight;       // == le*hop + 2*pad
    const int xeLen = paddedLen + kNfft;                 // center=True pad
    const int totalFrames = le + 4;
    const float scale = 1.0f / std::sqrt((float)kNfft);  // normalized=True
    const auto& win = hann();

    z.assign((size_t)channels * le * kFreqBins, {0.f, 0.f});
    std::vector<float> xp(paddedLen), xe(xeLen);
    std::vector<std::complex<float>> frame(kNfft);

    for (int c = 0; c < channels; ++c) {
        const float* xc = x + (size_t)c * length;
        for (int i = 0; i < paddedLen; ++i)
            xp[i] = xc[reflectIndex(i - pad, length)];
        for (int i = 0; i < xeLen; ++i)
            xe[i] = xp[reflectIndex(i - kNfft / 2, paddedLen)];

        for (int f = 0; f < totalFrames; ++f) {
            const float* src = xe.data() + (size_t)f * kHop;
            for (int n = 0; n < kNfft; ++n) frame[n] = {src[n] * win[n], 0.f};
            fft().forward(frame.data());
            if (f < 2 || f >= 2 + le) continue;  // _spec crops 2 frames/side
            auto* dst = z.data() + ((size_t)c * le + (f - 2)) * kFreqBins;
            for (int k = 0; k < kFreqBins; ++k) dst[k] = frame[k] * scale;
        }
    }
}

void magnitude(const std::complex<float>* z, int channels, int frames,
               float* mag) {
    // mag layout: [2*channel][freq][frame]; stacked channel 2c = Re, 2c+1 = Im
    // of audio channel c. z layout: [channel][frame][freq].
    for (int c = 0; c < channels; ++c) {
        for (int t = 0; t < frames; ++t) {
            const auto* zt = z + ((size_t)c * frames + t) * kFreqBins;
            float* re = mag + ((size_t)(2 * c) * kFreqBins) * frames + t;
            float* im = mag + ((size_t)(2 * c + 1) * kFreqBins) * frames + t;
            for (int f = 0; f < kFreqBins; ++f) {
                re[(size_t)f * frames] = zt[f].real();
                im[(size_t)f * frames] = zt[f].imag();
            }
        }
    }
}

void ispec(const std::complex<float>* z, int frames, int length, float* out) {
    const int pad = kHop / 2 * 3;                        // 1536
    // (ispectro's `length` argument would be le * kHop + 2 * pad; the
    // center-trimmed OLA output already has exactly that many samples.)
    const int totalFrames = frames + 4;                  // F.pad(z, (2, 2))
    const int rawLen = (totalFrames - 1) * kHop + kNfft;
    const float scale = std::sqrt((float)kNfft);        // normalized=True
    const auto& win = hann();

    std::vector<float> ola(rawLen, 0.f), env(rawLen, 0.f);
    std::vector<std::complex<float>> buf(kNfft);

    for (int f = 0; f < totalFrames; ++f) {
        std::fill(buf.begin(), buf.end(), std::complex<float>{0.f, 0.f});
        if (f >= 2 && f < 2 + frames) {
            const auto* src = z + (size_t)(f - 2) * kFreqBins;
            for (int k = 0; k < kFreqBins; ++k) buf[k] = src[k];
            // bin kFreqBins (2048) is the zero freq-pad from _ispec.
            for (int k = 1; k < kFreqBins; ++k)
                buf[kNfft - k] = std::conj(buf[k]);
        }
        fft().inverse(buf.data());
        const size_t off = (size_t)f * kHop;
        for (int n = 0; n < kNfft; ++n) {
            ola[off + n] += buf[n].real() * win[n];
            env[off + n] += win[n] * win[n];
        }
    }

    // center=True: drop nfft/2 from both ends -> `target` samples remain,
    // then _ispec slices [pad, pad + length).
    for (int i = 0; i < length; ++i) {
        const size_t raw = (size_t)(kNfft / 2 + pad + i);
        const float e = env[raw];
        out[i] = (e > 1e-8f ? ola[raw] / e : 0.f) * scale;
    }
}

}  // namespace rocsplit::dsp
