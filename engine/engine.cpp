// RocSplit engine: ONNX Runtime inference of the HTDemucs core plus the
// host-side transforms (stft.cpp) and apply_model chunking (demucs/apply.py,
// deterministic shifts=0 path).
//
// Vendored copy of ~/workspace/rocsplit-plugin/engine-cpp (parity-proven
// 2026-10-30) so this app builds standalone from its own repo. Keep the two
// in sync deliberately. Local patch vs the plugin copy: Separator::create
// converts the model path to a wide string on Windows, where ONNX Runtime
// requires wchar_t paths (in engine/engine.cpp only).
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

constexpr int kStride = (int)(kSegmentSamples * 0.75);  // 257,985 (overlap 0.25)
static_assert(kStride == 257985, "apply_model stride");

}  // namespace

struct Separator::Impl {
    Ort::Env env{ORT_LOGGING_LEVEL_WARNING, "rocsplit"};
    std::unique_ptr<Ort::Session> session;

    // Runs one full training-length segment: planar mix [ch][kSegmentSamples]
    // -> planar stems [stem][ch][kSegmentSamples].
    bool runSegment(const float* mix, float* stems, std::string* error) {
        using namespace dsp;
        int frames = 0;
        std::vector<std::complex<float>> z;
        spec(mix, kChannels, kSegmentSamples, z, frames);  // frames == 336

        std::vector<float> mag((size_t)(2 * kChannels) * kFreqBins * frames);
        magnitude(z.data(), kChannels, frames, mag.data());

        auto mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        const int64_t magShape[] = {1, 2 * kChannels, kFreqBins, frames};
        const int64_t mixShape[] = {1, kChannels, kSegmentSamples};
        std::vector<Ort::Value> inputs;
        inputs.push_back(Ort::Value::CreateTensor<float>(
            mem, mag.data(), mag.size(), magShape, 4));
        inputs.push_back(Ort::Value::CreateTensor<float>(
            mem, const_cast<float*>(mix), (size_t)kChannels * kSegmentSamples,
            mixShape, 3));
        const char* inNames[] = {"mag", "mix"};
        const char* outNames[] = {"spec_out", "time_out"};

        std::vector<Ort::Value> outputs;
        try {
            outputs = session->Run(Ort::RunOptions{nullptr}, inNames, inputs.data(),
                                   inputs.size(), outNames, 2);
        } catch (const Ort::Exception& e) {
            if (error) *error = std::string("ONNX Runtime: ") + e.what();
            return false;
        }

        // spec_out: [stem][2*ch][freq][frame]; time_out: [stem][ch][sample]
        const float* specOut = outputs[0].GetTensorData<float>();
        const float* timeOut = outputs[1].GetTensorData<float>();

        std::vector<std::complex<float>> zc((size_t)frames * kFreqBins);
        std::vector<float> wave(kSegmentSamples);
        for (int s = 0; s < kNumStems; ++s) {
            for (int c = 0; c < kChannels; ++c) {
                // _mask (cac=True): undo the real stacking for this stem.
                for (int t = 0; t < frames; ++t) {
                    for (int f = 0; f < kFreqBins; ++f) {
                        const size_t base =
                            (((size_t)s * (2 * kChannels) + 2 * c) * kFreqBins + f) *
                                frames + t;
                        // Imag part is the next stacked channel: stride
                        // kFreqBins * frames, not frames.
                        zc[(size_t)t * kFreqBins + f] = {
                            specOut[base],
                            specOut[base + (size_t)kFreqBins * frames]};
                    }
                }
                ispec(zc.data(), frames, kSegmentSamples, wave.data());
                float* dst = stems + ((size_t)s * kChannels + c) * kSegmentSamples;
                const float* to =
                    timeOut + ((size_t)s * kChannels + c) * kSegmentSamples;
                for (int i = 0; i < kSegmentSamples; ++i) dst[i] = wave[i] + to[i];
            }
        }
        return true;
    }
};

Separator::Separator(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Separator::~Separator() = default;

std::unique_ptr<Separator> Separator::create(const std::string& modelPath,
                                             std::string* error, int numThreads) {
    auto impl = std::make_unique<Impl>();
    try {
        Ort::SessionOptions opts;
        if (numThreads > 0) opts.SetIntraOpNumThreads(numThreads);
        opts.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
       #ifdef _WIN32
        const std::wstring widePath = utf8ToWide(modelPath);
        impl->session = std::make_unique<Ort::Session>(impl->env, widePath.c_str(),
                                                       opts);
       #else
        impl->session = std::make_unique<Ort::Session>(impl->env, modelPath.c_str(),
                                                       opts);
       #endif
    } catch (const Ort::Exception& e) {
        if (error) *error = std::string("ONNX Runtime: ") + e.what();
        return nullptr;
    }
    return std::unique_ptr<Separator>(new Separator(std::move(impl)));
}

bool Separator::separate(const float* interleaved, std::size_t numFrames,
                         float* stemsOut, std::string* error,
                         const ProgressCallback& progress) {
    const int64_t L = (int64_t)numFrames;
    if (L == 0) return true;

    // Deinterleave to planar.
    std::vector<float> mix((size_t)kChannels * L);
    for (int64_t t = 0; t < L; ++t) {
        mix[t] = interleaved[2 * t];
        mix[L + t] = interleaved[2 * t + 1];
    }

    std::vector<float> acc((size_t)kNumStems * kChannels * L, 0.f);
    std::vector<float> wsum((size_t)L, 0.f);

    // apply_model transition weights: triangle over the segment, peak 1
    // (transition_power = 1): w[i] = min(i+1, seg-i) / (seg/2).
    std::vector<float> weight(kSegmentSamples);
    for (int i = 0; i < kSegmentSamples; ++i)
        weight[i] = (float)std::min(i + 1, kSegmentSamples - i) /
                    (float)(kSegmentSamples / 2);

    const int numChunks = (int)((L + kStride - 1) / kStride);
    std::vector<float> segIn((size_t)kChannels * kSegmentSamples);
    std::vector<float> segOut((size_t)kNumStems * kChannels * kSegmentSamples);

    for (int chunk = 0; chunk < numChunks; ++chunk) {
        const int64_t offset = (int64_t)chunk * kStride;
        const int chunkLen = (int)std::min<int64_t>(kSegmentSamples, L - offset);

        // TensorChunk.padded(valid_length = kSegmentSamples): center the
        // chunk in a full segment, pulling real neighbour samples where
        // they exist and zero-padding only at the signal edges.
        const int delta = kSegmentSamples - chunkLen;
        const int64_t start = offset - delta / 2;
        for (int c = 0; c < kChannels; ++c) {
            const float* src = mix.data() + (size_t)c * L;
            float* dst = segIn.data() + (size_t)c * kSegmentSamples;
            for (int i = 0; i < kSegmentSamples; ++i) {
                const int64_t p = start + i;
                dst[i] = (p >= 0 && p < L) ? src[p] : 0.f;
            }
        }

        if (!impl_->runSegment(segIn.data(), segOut.data(), error)) return false;

        // center_trim to chunkLen (extra sample removed on the right),
        // weighted-accumulate exactly as apply_model's split path.
        const int trim = delta / 2;
        for (int j = 0; j < chunkLen; ++j) {
            const float w = weight[j];
            wsum[offset + j] += w;
            const size_t srcBase = (size_t)(trim + j);
            float* accRow = acc.data() + (size_t)(offset + j);
            for (int s = 0; s < kNumStems * kChannels; ++s)
                accRow[(size_t)s * L] += w * segOut[(size_t)s * kSegmentSamples + srcBase];
        }
        if (progress) progress(chunk + 1, numChunks);
    }

    for (int s = 0; s < kNumStems * kChannels; ++s) {
        float* dst = stemsOut + (size_t)s * L;
        const float* src = acc.data() + (size_t)s * L;
        for (int64_t t = 0; t < L; ++t) dst[t] = src[t] / wsum[t];
    }
    return true;
}

}  // namespace rocsplit
