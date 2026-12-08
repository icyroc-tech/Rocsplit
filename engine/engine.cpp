// RocSplit engine: SCNet-large (+ Spleeter blend for Best) via ONNX
// Runtime, replicating the Mac reference pipelines in
// ~/workspace/stem-sep/mac/run_large.py (SCNet) and run_blend.py
// (Spleeter + blend), as wired by separate_onnx.py. This replaces the
// previous core removed 2026-12-08 for licensing reasons (see engine.h).
#include "engine.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include <onnxruntime_cxx_api.h>

#include "stft.h"

#ifdef _WIN32
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
namespace {
// ONNX Runtime's Windows API takes wchar_t paths; the app passes UTF-8.
std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(),
                                      nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}
}  // namespace
#endif

namespace rocsplit {
namespace {

// Spleeter stem order in run_blend.py (STEMS tuple / model file names);
// the mask math is order-sensitive only in float summation order.
constexpr int kSpleeterOrder[kNumStems] = {
    (int)Stem::Vocals, (int)Stem::Drums, (int)Stem::Bass, (int)Stem::Other};
constexpr const char* kSpleeterFiles[kNumStems] = {
    "vocals.onnx", "drums.onnx", "bass.onnx", "other.onnx"};
constexpr int kSpleeterSplitFrames = 512;   // run_blend.py T
constexpr int kSpleeterBins = 1024;         // run_blend.py F

std::string joinPath(const std::string& dir, const std::string& leaf) {
    if (dir.empty()) return leaf;
    const char last = dir.back();
    return (last == '/' || last == '\\') ? dir + leaf : dir + "/" + leaf;
}

// numpy.pad mode='reflect' index map (mirror about the edge samples).
inline int reflectIndex(int i, int len) {
    if (len <= 1) return 0;
    const int period = 2 * (len - 1);
    int m = i % period;
    if (m < 0) m += period;
    return m >= len ? period - m : m;
}

// Number of SCNet segments separate() will process for N samples —
// mirrors run_large.separate's starts formula.
int scnetSegmentCount(int64_t n) {
    const int64_t hop = (int64_t)(kSegmentSamples * kSegmentStep);
    const int64_t border = kSegmentSamples - hop;
    const bool wide = n > 2 * border && border > 0;
    const int64_t m = wide ? n + 2 * border : n;
    const int64_t d = m - kSegmentSamples;
    if (d <= 0) return 1;
    return (int)((d + hop - 1) / hop + 1);
}

struct Session {
    std::unique_ptr<Ort::Session> ort;
    std::string inputName, outputName;
};

std::unique_ptr<Session> loadSession(Ort::Env& env, const std::string& path,
                                     int numThreads, std::string* error) {
    auto s = std::make_unique<Session>();
    try {
        Ort::SessionOptions opts;
        opts.SetIntraOpNumThreads(numThreads > 0 ? numThreads : 6);
        opts.SetInterOpNumThreads(1);
        opts.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
       #ifdef _WIN32
        const std::wstring widePath = utf8ToWide(path);
        s->ort = std::make_unique<Ort::Session>(env, widePath.c_str(), opts);
       #else
        s->ort = std::make_unique<Ort::Session>(env, path.c_str(), opts);
       #endif
        Ort::AllocatorWithDefaultOptions alloc;
        s->inputName = s->ort->GetInputNameAllocated(0, alloc).get();
        s->outputName = s->ort->GetOutputNameAllocated(0, alloc).get();
    } catch (const Ort::Exception& e) {
        if (error) *error = std::string("ONNX Runtime: ") + e.what();
        return nullptr;
    }
    return s;
}

}  // namespace

struct Separator::Impl {
    Ort::Env env{ORT_LOGGING_LEVEL_WARNING, "rocsplit"};
    Quality quality = Quality::Fast;
    std::unique_ptr<Session> scnet;
    std::unique_ptr<Session> spleeter[kNumStems];  // kSpleeterOrder order

    // One SCNet segment: planar mix (2, kSegmentSamples) -> planar stems
    // (stem, ch, kSegmentSamples), float32 like run_large.run_segment.
    bool runScnetSegment(const float* seg, float* stems, std::string* error) {
        using namespace dsp;
        constexpr int L = kSegmentSamples;
        // SCNet.forward padding rule (run_large.run_segment).
        int pad = kHop - (L % kHop);
        if (((L + pad) / kHop) % 2 == 0) pad += kHop;
        const int paddedLen = L + pad;

        std::vector<float> x((size_t)kChannels * paddedLen, 0.f);
        for (int c = 0; c < kChannels; ++c)
            std::memcpy(x.data() + (size_t)c * paddedLen,
                        seg + (size_t)c * L, sizeof(float) * L);

        int frames = 0;
        std::vector<std::complex<float>> zl, zr;
        scnetStft(x.data(), paddedLen, zl, frames);
        scnetStft(x.data() + paddedLen, paddedLen, zr, frames);
        const int T = frames;

        std::vector<float> input((size_t)4 * kFreqBinsFull * T);
        for (int f = 0; f < kFreqBinsFull; ++f) {
            for (int t = 0; t < T; ++t) {
                const size_t i = (size_t)f * T + t;
                input[(size_t)0 * kFreqBinsFull * T + i] = zl[(size_t)t * kFreqBinsFull + f].real();
                input[(size_t)1 * kFreqBinsFull * T + i] = zl[(size_t)t * kFreqBinsFull + f].imag();
                input[(size_t)2 * kFreqBinsFull * T + i] = zr[(size_t)t * kFreqBinsFull + f].real();
                input[(size_t)3 * kFreqBinsFull * T + i] = zr[(size_t)t * kFreqBinsFull + f].imag();
            }
        }

        auto mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        const int64_t shape[] = {1, 4, kFreqBinsFull, T};
        std::vector<Ort::Value> inputs;
        inputs.push_back(Ort::Value::CreateTensor<float>(
            mem, input.data(), input.size(), shape, 4));
        const char* inNames[] = {scnet->inputName.c_str()};
        const char* outNames[] = {scnet->outputName.c_str()};
        std::vector<Ort::Value> outputs;
        try {
            outputs = scnet->ort->Run(Ort::RunOptions{nullptr}, inNames,
                                      inputs.data(), inputs.size(), outNames, 1);
        } catch (const Ort::Exception& e) {
            if (error) *error = std::string("ONNX Runtime: ") + e.what();
            return false;
        }
        const float* out = outputs[0].GetTensorData<float>();  // (1,16,2049,T)

        std::vector<std::complex<float>> z((size_t)T * kFreqBinsFull);
        std::vector<double> wave(paddedLen);
        for (int si = 0; si < kNumStems; ++si) {
            for (int c = 0; c < kChannels; ++c) {
                const int base = (si * kChannels + c) * 2;
                for (int t = 0; t < T; ++t)
                    for (int f = 0; f < kFreqBinsFull; ++f) {
                        const size_t o = ((size_t)base * kFreqBinsFull + f) * T + t;
                        z[(size_t)t * kFreqBinsFull + f] = {out[o], out[o + (size_t)kFreqBinsFull * T]};
                    }
                scnetIstft(z.data(), T, wave.data());
                float* dst = stems + ((size_t)si * kChannels + c) * L;
                for (int i = 0; i < L; ++i) dst[i] = (float)wave[i];
            }
        }
        return true;
    }

    // SCNet-large over the whole song (run_large.separate, step 0.5).
    // mix: planar float32 (2, N). stems: (stem, ch, N) float32.
    bool separateScnet(const float* mix, int64_t N, float* stems,
                       const ProgressCallback& progress, int progressTotal,
                       std::string* error) {
        // Standardize by the mono mean/std (ddof=1), in double.
        double sum = 0.0;
        for (int64_t t = 0; t < N; ++t)
            sum += ((double)mix[t] + (double)mix[N + t]) * 0.5;
        const double mean = N > 0 ? sum / (double)N : 0.0;
        double sq = 0.0;
        for (int64_t t = 0; t < N; ++t) {
            const double d = ((double)mix[t] + (double)mix[N + t]) * 0.5 - mean;
            sq += d * d;
        }
        double std = (N > 1) ? std::sqrt(sq / (double)(N - 1)) : 0.0;
        std += 1e-8;

        const int64_t L = kSegmentSamples;
        const int64_t hop = (int64_t)(L * kSegmentStep);
        const int64_t border = L - hop;
        const bool wide = N > 2 * border && border > 0;
        const int64_t M = wide ? N + 2 * border : N;

        // Standardized, reflect-padded (when wide) working signal.
        std::vector<float> x((size_t)kChannels * (size_t)M);
        for (int c = 0; c < kChannels; ++c) {
            const float* src = mix + (size_t)c * N;
            float* dst = x.data() + (size_t)c * (size_t)M;
            for (int64_t i = 0; i < M; ++i) {
                const int64_t idx = wide ? reflectIndex((int)(i - border), (int)N)
                                         : i;
                dst[i] = (float)(((double)src[idx] - mean) / std);
            }
        }

        const int numSegments = scnetSegmentCount(N);
        const int64_t fade = L / 10;
        std::vector<double> acc((size_t)kNumStems * kChannels * (size_t)M, 0.0);
        std::vector<double> wsum((size_t)M, 0.0);
        std::vector<float> part((size_t)kChannels * (size_t)L);
        std::vector<float> segStems((size_t)kNumStems * kChannels * (size_t)L);
        std::vector<double> w((size_t)L);

        for (int k = 0; k < numSegments; ++k) {
            const int64_t s = (int64_t)k * hop;
            const int64_t n = std::min<int64_t>(L, M - s);
            for (int c = 0; c < kChannels; ++c) {
                const float* src = x.data() + (size_t)c * (size_t)M + s;
                float* dst = part.data() + (size_t)c * (size_t)L;
                for (int64_t j = 0; j < L; ++j) {
                    if (j < n) dst[j] = src[j];
                    else if (n > L / 2) dst[j] = src[reflectIndex((int)j, (int)n)];
                    else dst[j] = 0.f;
                }
            }
            if (!runScnetSegment(part.data(), segStems.data(), error))
                return false;

            for (int64_t j = 0; j < L; ++j) w[(size_t)j] = 1.0;
            if (k > 0)
                for (int64_t j = 0; j < fade; ++j)
                    w[(size_t)j] = (double)j / (double)(fade - 1);
            if (k < numSegments - 1)
                for (int64_t j = 0; j < fade; ++j)
                    w[(size_t)(L - fade + j)] = 1.0 - (double)j / (double)(fade - 1);
            for (int si = 0; si < kNumStems * kChannels; ++si) {
                double* accRow = acc.data() + (size_t)si * (size_t)M + s;
                const float* y = segStems.data() + (size_t)si * (size_t)L;
                for (int64_t j = 0; j < n; ++j)
                    accRow[j] += (double)y[j] * w[(size_t)j];
            }
            for (int64_t j = 0; j < n; ++j) wsum[(size_t)(s + j)] += w[(size_t)j];
            if (progress) progress(k + 1, progressTotal);
        }

        for (int si = 0; si < kNumStems * kChannels; ++si) {
            const double* accRow = acc.data() + (size_t)si * (size_t)M;
            float* dst = stems + (size_t)si * (size_t)N;
            for (int64_t t = 0; t < N; ++t) {
                const int64_t idx = wide ? border + t : t;
                const double ws = wsum[(size_t)idx];
                dst[t] = (float)(accRow[idx] / (ws > 0.0 ? ws : 1.0) * std);
            }
        }
        return true;
    }

    // Spleeter 4stems over the whole song (run_blend.cmd_spleeter).
    // mix: planar float32 (2, N). stems: (stem, ch, N) float32, Stem order.
    bool separateSpleeter(const float* mix, int64_t N, float* stems,
                          const ProgressCallback& progress, int progressBase,
                          int progressTotal, std::string* error) {
        using namespace dsp;
        const int frames = spleeterFrames((int)N);
        const int splits = (frames + kSpleeterSplitFrames - 1) / kSpleeterSplitFrames;
        const int64_t splitFrames = (int64_t)splits * kSpleeterSplitFrames;

        // Per-channel Hann STFT of the float64 mix.
        std::vector<std::complex<double>> spec[kChannels];
        {
            std::vector<double> xd((size_t)N);
            for (int c = 0; c < kChannels; ++c) {
                for (int64_t t = 0; t < N; ++t) xd[(size_t)t] = (double)mix[(size_t)c * N + t];
                spleeterStft(xd.data(), (int)N, spec[c]);
            }
        }

        // Magnitude input (2, splits, 512, 1024) float32, zero-padded.
        std::vector<float> netIn((size_t)kChannels * (size_t)splitFrames * kSpleeterBins, 0.f);
        for (int c = 0; c < kChannels; ++c)
            for (int f = 0; f < frames; ++f) {
                const auto* src = spec[c].data() + (size_t)f * kFreqBinsFull;
                float* dst = netIn.data() + ((size_t)c * (size_t)splitFrames + f) * kSpleeterBins;
                for (int b = 0; b < kSpleeterBins; ++b)
                    dst[b] = (float)std::abs(src[b]);
            }

        // Run the four stem models.
        std::vector<float> est[kNumStems];
        auto mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        const int64_t inShape[] = {kChannels, splits, kSpleeterSplitFrames, kSpleeterBins};
        for (int s = 0; s < kNumStems; ++s) {
            std::vector<Ort::Value> inputs;
            inputs.push_back(Ort::Value::CreateTensor<float>(
                mem, netIn.data(), netIn.size(), inShape, 4));
            const char* inNames[] = {spleeter[s]->inputName.c_str()};
            const char* outNames[] = {spleeter[s]->outputName.c_str()};
            std::vector<Ort::Value> outputs;
            try {
                outputs = spleeter[s]->ort->Run(Ort::RunOptions{nullptr}, inNames,
                                                inputs.data(), inputs.size(),
                                                outNames, 1);
            } catch (const Ort::Exception& e) {
                if (error) *error = std::string("ONNX Runtime: ") + e.what();
                return false;
            }
            const size_t outCount =
                outputs[0].GetTensorTypeAndShapeInfo().GetElementCount();
            if (outCount != netIn.size()) {
                if (error)
                    *error = "spleeter model output size mismatch";
                return false;
            }
            const float* outData = outputs[0].GetTensorData<float>();
            est[s].assign(outData, outData + netIn.size());
            if (progress) progress(progressBase + s + 1, progressTotal);
        }

        // Soft ratio masks with the "average" band extension, per stem.
        std::vector<double> wave((size_t)N);
        std::vector<std::complex<double>> masked((size_t)frames * kFreqBinsFull);
        for (int s = 0; s < kNumStems; ++s) {
            const int stemIdx = kSpleeterOrder[s];
            for (int c = 0; c < kChannels; ++c) {
                for (int f = 0; f < frames; ++f) {
                    // mask over the modeled bins + their mean (for the tail)
                    float mask[kSpleeterBins];
                    double mean = 0.0;
                    for (int b = 0; b < kSpleeterBins; ++b) {
                        const size_t idx = ((size_t)c * (size_t)splitFrames + f) * kSpleeterBins + b;
                        double denom = 1e-10;
                        for (int o = 0; o < kNumStems; ++o) {
                            const double e = (double)est[o][idx];
                            denom += e * e;
                        }
                        const double e = (double)est[s][idx];
                        mask[b] = (float)((e * e + 1e-10 / kNumStems) / denom);
                        mean += (double)mask[b];
                    }
                    mean /= kSpleeterBins;
                    const auto* src = spec[c].data() + (size_t)f * kFreqBinsFull;
                    auto* dst = masked.data() + (size_t)f * kFreqBinsFull;
                    for (int b = 0; b < kFreqBinsFull; ++b)
                        dst[b] = src[b] * (b < kSpleeterBins ? (double)mask[b] : mean);
                }
                spleeterIstft(masked.data(), frames, (int)N, wave.data());
                float* dst = stems + ((size_t)stemIdx * kChannels + c) * (size_t)N;
                for (int64_t t = 0; t < N; ++t) dst[t] = (float)wave[(size_t)t];
            }
        }
        return true;
    }
};

Separator::Separator(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Separator::~Separator() = default;

std::unique_ptr<Separator> Separator::create(const std::string& modelDir,
                                             Quality quality,
                                             std::string* error, int numThreads) {
    auto impl = std::make_unique<Impl>();
    impl->quality = quality;
    impl->scnet = loadSession(impl->env, joinPath(modelDir, "scnet-large.onnx"),
                              numThreads, error);
    if (impl->scnet == nullptr) {
        if (error && error->empty())
            *error = "could not load scnet-large.onnx";
        return nullptr;
    }
    if (quality == Quality::Best) {
        for (int s = 0; s < kNumStems; ++s) {
            const std::string path =
                joinPath(joinPath(modelDir, "spleeter"), kSpleeterFiles[s]);
            impl->spleeter[s] = loadSession(impl->env, path, numThreads, error);
            if (impl->spleeter[s] == nullptr) {
                if (error && error->empty())
                    *error = "could not load " + path;
                return nullptr;
            }
        }
    }
    return std::unique_ptr<Separator>(new Separator(std::move(impl)));
}

bool Separator::separate(const float* interleaved, std::size_t numFrames,
                         float* stemsOut, std::string* error,
                         const ProgressCallback& progress) {
    const int64_t N = (int64_t)numFrames;
    if (N == 0) return true;

    // Deinterleave to planar.
    std::vector<float> mix((size_t)kChannels * (size_t)N);
    for (int64_t t = 0; t < N; ++t) {
        mix[(size_t)t] = interleaved[2 * (size_t)t];
        mix[(size_t)N + (size_t)t] = interleaved[2 * (size_t)t + 1];
    }

    const bool best = impl_->quality == Quality::Best;
    const int numSegments = scnetSegmentCount(N);
    const int total = numSegments + (best ? kNumStems : 0);

    std::vector<float> scnetStems((size_t)kNumStems * kChannels * (size_t)N);
    if (!impl_->separateScnet(mix.data(), N, scnetStems.data(), progress,
                              total, error))
        return false;
    if (!best) {
        std::memcpy(stemsOut, scnetStems.data(),
                    sizeof(float) * scnetStems.size());
        return true;
    }

    std::vector<float> spleeterStems((size_t)kNumStems * kChannels * (size_t)N);
    if (!impl_->separateSpleeter(mix.data(), N, spleeterStems.data(), progress,
                                 numSegments, total, error))
        return false;

    // Blend per stem (run_blend.cmd_blend): 0.75/0.25 in double, with the
    // 0.999/peak safety scale applied only if the blend would clip.
    for (int si = 0; si < kNumStems; ++si) {
        double peak = 0.0;
        for (int c = 0; c < kChannels; ++c) {
            const float* a = scnetStems.data() + ((size_t)si * kChannels + c) * (size_t)N;
            const float* b = spleeterStems.data() + ((size_t)si * kChannels + c) * (size_t)N;
            for (int64_t t = 0; t < N; ++t) {
                const double y = kBlendScnet * (double)a[t] + kBlendSpleeter * (double)b[t];
                peak = std::max(peak, std::abs(y));
            }
        }
        const double scale = peak > 1.0 ? 0.999 / peak : 1.0;
        for (int c = 0; c < kChannels; ++c) {
            const float* a = scnetStems.data() + ((size_t)si * kChannels + c) * (size_t)N;
            const float* b = spleeterStems.data() + ((size_t)si * kChannels + c) * (size_t)N;
            float* dst = stemsOut + ((size_t)si * kChannels + c) * (size_t)N;
            for (int64_t t = 0; t < N; ++t)
                dst[t] = (float)((kBlendScnet * (double)a[t] +
                                  kBlendSpleeter * (double)b[t]) * scale);
        }
    }
    return true;
}

}  // namespace rocsplit
