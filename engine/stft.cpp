// STFT/iSTFT replicating the Mac reference pipelines — see stft.h.
#include "stft.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace rocsplit::dsp {
namespace {

constexpr double kPi = 3.14159265358979323846;

// Iterative radix-2 FFT (n = 4096 here), templated on the scalar type so
// the SCNet path can run float (numpy complex64) and the Spleeter / SCNet
// inverse paths can run double (numpy complex128).
template <typename T>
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
            roots_[k] = {(T)std::cos(a), (T)std::sin(a)};
        }
    }

    // Unscaled forward DFT: X[k] = sum_n x[n] * exp(-2 pi i k n / N).
    void forward(std::complex<T>* a) const {
        for (int i = 0; i < n_; ++i) {
            const int j = rev_[i];
            if (j > i) std::swap(a[i], a[j]);
        }
        for (int len = 2; len <= n_; len <<= 1) {
            const int half = len / 2;
            const int step = n_ / len;
            for (int i = 0; i < n_; i += len) {
                for (int k = 0; k < half; ++k) {
                    const std::complex<T> w = roots_[k * step];
                    const std::complex<T> u = a[i + k];
                    const std::complex<T> v = a[i + k + half] * w;
                    a[i + k] = u + v;
                    a[i + k + half] = u - v;
                }
            }
        }
    }

    // Inverse DFT with the 1/N scaling (numpy.fft.irfft convention).
    void inverse(std::complex<T>* a) const {
        for (int i = 0; i < n_; ++i) a[i] = std::conj(a[i]);
        forward(a);
        const T s = (T)1 / (T)n_;
        for (int i = 0; i < n_; ++i) a[i] = std::conj(a[i]) * s;
    }

private:
    int n_;
    std::vector<int> rev_;
    std::vector<std::complex<T>> roots_;
};

const Fft<float>& fftF() {
    static const Fft<float> f(kNfft);
    return f;
}
const Fft<double>& fftD() {
    static const Fft<double> f(kNfft);
    return f;
}
const Fft<float>& fftF2048() {
    static const Fft<float> f(kMdxNfft);
    return f;
}
const Fft<double>& fftD2048() {
    static const Fft<double> f(kMdxNfft);
    return f;
}

// Periodic Hann window (numpy.hanning(nfft + 1)[:-1] == torch.hann_window
// default), double-computed.
const std::vector<double>& hann() {
    static const std::vector<double> w = [] {
        std::vector<double> v(kNfft);
        for (int i = 0; i < kNfft; ++i)
            v[i] = 0.5 - 0.5 * std::cos(2.0 * kPi * i / kNfft);
        return v;
    }();
    return w;
}

// Periodic Hann window for the MDX23C transform (length 2048).
const std::vector<double>& hann2048() {
    static const std::vector<double> w = [] {
        std::vector<double> v(kMdxNfft);
        for (int i = 0; i < kMdxNfft; ++i)
            v[i] = 0.5 - 0.5 * std::cos(2.0 * kPi * i / kMdxNfft);
        return v;
    }();
    return w;
}

// numpy.pad mode='reflect' index map: mirror about the edge samples,
// edges not repeated (period 2*(len-1)).
inline int reflectIndex(int i, int len) {
    if (len <= 1) return 0;
    const int period = 2 * (len - 1);
    int m = i % period;
    if (m < 0) m += period;
    return m >= len ? period - m : m;
}

}  // namespace

// ------------------------------------------------------------------ SCNet
void scnetStft(const float* x, int length,
               std::vector<std::complex<float>>& z, int& framesOut) {
    const int frames = scnetFrames(length);
    framesOut = frames;
    const float scale = 1.0f / std::sqrt((float)kNfft);  // normalized=True
    z.assign((size_t)frames * kFreqBinsFull, {0.f, 0.f});
    std::vector<std::complex<float>> frame(kNfft);
    for (int t = 0; t < frames; ++t) {
        const int base = t * kHop - kNfft / 2;  // center=True reflect pad
        for (int n = 0; n < kNfft; ++n)
            frame[n] = {x[reflectIndex(base + n, length)], 0.f};
        fftF().forward(frame.data());
        auto* dst = z.data() + (size_t)t * kFreqBinsFull;
        for (int k = 0; k < kFreqBinsFull; ++k) dst[k] = frame[k] * scale;
    }
}

void scnetIstft(const std::complex<float>* z, int frames, double* out) {
    const int outLen = (frames - 1) * kHop;
    const int rawLen = outLen + kNfft;
    const double scale = std::sqrt((double)kNfft);  // undo normalized=True
    std::vector<double> buf(rawLen, 0.0), env(rawLen, 0.0);
    std::vector<std::complex<double>> spec(kNfft);
    for (int t = 0; t < frames; ++t) {
        const auto* src = z + (size_t)t * kFreqBinsFull;
        for (int k = 0; k < kFreqBinsFull; ++k)
            spec[k] = {(double)src[k].real() * scale,
                       (double)src[k].imag() * scale};
        for (int k = 1; k < kNfft / 2; ++k)
            spec[kNfft - k] = std::conj(spec[k]);
        fftD().inverse(spec.data());
        const size_t off = (size_t)t * kHop;
        for (int n = 0; n < kNfft; ++n) {
            buf[off + n] += spec[n].real();
            env[off + n] += 1.0;
        }
    }
    for (int i = 0; i < outLen; ++i) {
        const size_t raw = (size_t)(kNfft / 2 + i);
        const double e = env[raw];
        out[i] = e > 1e-8 ? buf[raw] / e : 0.0;
    }
}

// --------------------------------------------------------------- Spleeter
void spleeterStft(const double* x, int length,
                  std::vector<std::complex<double>>& spec) {
    const int frames = spleeterFrames(length);
    const int total = (frames - 1) * kHop + kNfft;
    const auto& win = hann();
    std::vector<double> p(total, 0.0);
    std::memcpy(p.data() + kSpleeterPad, x, sizeof(double) * (size_t)length);
    spec.assign((size_t)frames * kFreqBinsFull, {0.0, 0.0});
    std::vector<std::complex<double>> frame(kNfft);
    for (int t = 0; t < frames; ++t) {
        const double* src = p.data() + (size_t)t * kHop;
        for (int n = 0; n < kNfft; ++n) frame[n] = {src[n] * win[n], 0.0};
        fftD().forward(frame.data());
        auto* dst = spec.data() + (size_t)t * kFreqBinsFull;
        for (int k = 0; k < kFreqBinsFull; ++k) dst[k] = frame[k];
    }
}

void spleeterIstft(const std::complex<double>* spec, int frames, int length,
                   double* out) {
    const int total = (frames - 1) * kHop + kNfft;
    const auto& win = hann();
    std::vector<double> ola(total, 0.0), wsum(total, 0.0);
    std::vector<std::complex<double>> frame(kNfft);
    for (int t = 0; t < frames; ++t) {
        const auto* src = spec + (size_t)t * kFreqBinsFull;
        for (int k = 0; k < kFreqBinsFull; ++k) frame[k] = src[k];
        for (int k = 1; k < kNfft / 2; ++k)
            frame[kNfft - k] = std::conj(frame[k]);
        fftD().inverse(frame.data());
        const size_t off = (size_t)t * kHop;
        for (int n = 0; n < kNfft; ++n) {
            ola[off + n] += frame[n].real() * win[n];
            wsum[off + n] += win[n] * win[n];
        }
    }
    for (int i = 0; i < length; ++i) {
        const size_t raw = (size_t)(kSpleeterPad + i);
        const double e = wsum[raw];
        out[i] = e > 1e-8 ? ola[raw] / e : 0.0;
    }
}

// --------------------------------------------------------------- MDX23C
void mdxStft(const float* x, int length,
             std::vector<std::complex<float>>& z, int& framesOut) {
    const int frames = mdxFrames(length);
    framesOut = frames;
    const auto& win = hann2048();
    z.assign((size_t)frames * kMdxBins, {0.f, 0.f});
    std::vector<std::complex<float>> frame(kMdxNfft);
    for (int t = 0; t < frames; ++t) {
        const int base = t * kMdxHop - kMdxNfft / 2;  // center=True
        for (int n = 0; n < kMdxNfft; ++n)
            frame[n] = {(float)(x[reflectIndex(base + n, length)] * win[n]),
                        0.f};
        fftF2048().forward(frame.data());
        auto* dst = z.data() + (size_t)t * kMdxBins;
        for (int k = 0; k < kMdxBins; ++k) dst[k] = frame[k];
    }
}

void mdxIstft(const std::complex<float>* z, int frames, double* out) {
    const int outLen = (frames - 1) * kMdxHop;
    const int rawLen = outLen + kMdxNfft;
    const auto& win = hann2048();
    std::vector<double> buf(rawLen, 0.0), env(rawLen, 0.0);
    std::vector<std::complex<double>> spec(kMdxNfft);
    for (int t = 0; t < frames; ++t) {
        const auto* src = z + (size_t)t * kMdxBins;
        for (int k = 0; k < kMdxBins; ++k)
            spec[k] = {(double)src[k].real(), (double)src[k].imag()};
        spec[kMdxBins] = {0.0, 0.0};  // zero-padded Nyquist bin (1024)
        for (int k = 1; k < kMdxNfft / 2; ++k)
            spec[kMdxNfft - k] = std::conj(spec[k]);
        fftD2048().inverse(spec.data());
        const size_t off = (size_t)t * kMdxHop;
        for (int n = 0; n < kMdxNfft; ++n) {
            buf[off + n] += spec[n].real() * win[n];
            env[off + n] += win[n] * win[n];
        }
    }
    for (int i = 0; i < outLen; ++i) {
        const size_t raw = (size_t)(kMdxNfft / 2 + i);
        const double e = env[raw];
        out[i] = e > 1e-8 ? buf[raw] / e : 0.0;
    }
}

}  // namespace rocsplit::dsp
