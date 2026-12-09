// RocSplit kit-splitting engine: MDX23C-DrumSep via ONNX Runtime,
// replicating the Mac reference pipeline in ~/StemSeparator/
// drumsplit.py (MSST generic demix over TFC_TDF_net). See kit.h.
#include "kit.h"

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

// drumsplit.py build_config() + demix_generic constants.
constexpr int kChunk = kKitChunkSamples;   // 130560
constexpr int kStep = kChunk / 4;          // num_overlap 4 -> 32640
constexpr int kFade = kChunk / 10;         // 13056
constexpr int kBorder = kChunk - kStep;    // 97920

std::string joinPath(const std::string& dir, const std::string& leaf) {
    if (dir.empty()) return leaf;
    const char last = dir.back();
    return (last == '/' || last == '\\') ? dir + leaf : dir + "/" + leaf;
}

// numpy/torch 'reflect' pad index map (mirror about the edge samples).
inline int reflectIndex(int64_t i, int64_t len) {
    if (len <= 1) return 0;
    const int64_t period = 2 * (len - 1);
    int64_t m = i % period;
    if (m < 0) m += period;
    return (int)(m >= len ? period - m : m);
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

struct KitSeparator::Impl {
    Ort::Env env{ORT_LOGGING_LEVEL_WARNING, "rocsplit-kit"};
    std::unique_ptr<Session> session;

    // One chunk: planar mix (2, kChunk) -> planar pieces (6, 2, kChunk).
    bool runChunk(const float* part, float* pieces, std::string* error) {
        using namespace dsp;
        constexpr int T = kChunk / kMdxHop + 1;  // 256 frames
        std::vector<float> input((size_t)4 * kMdxBins * T);
        std::vector<std::complex<float>> z;
        int frames = 0;
        for (int c = 0; c < kChannels; ++c) {
            mdxStft(part + (size_t)c * kChunk, kChunk, z, frames);
            for (int f = 0; f < kMdxBins; ++f)
                for (int t = 0; t < T; ++t) {
                    const size_t o = (size_t)t * kMdxBins + f;
                    input[((size_t)(c * 2 + 0) * kMdxBins + f) * T + t] =
                        z[o].real();
                    input[((size_t)(c * 2 + 1) * kMdxBins + f) * T + t] =
                        z[o].imag();
                }
        }

        auto mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator,
                                              OrtMemTypeDefault);
        const int64_t shape[] = {1, 4, kMdxBins, T};
        std::vector<Ort::Value> inputs;
        inputs.push_back(Ort::Value::CreateTensor<float>(
            mem, input.data(), input.size(), shape, 4));
        const char* inNames[] = {session->inputName.c_str()};
        const char* outNames[] = {session->outputName.c_str()};
        std::vector<Ort::Value> outputs;
        try {
            outputs = session->ort->Run(Ort::RunOptions{nullptr}, inNames,
                                        inputs.data(), inputs.size(),
                                        outNames, 1);
        } catch (const Ort::Exception& e) {
            if (error) *error = std::string("ONNX Runtime: ") + e.what();
            return false;
        }
        const float* out = outputs[0].GetTensorData<float>();  // (1,6,4,1024,T)

        std::vector<std::complex<float>> zbuf((size_t)T * kMdxBins);
        std::vector<double> wave(kChunk);
        for (int p = 0; p < kNumKitPieces; ++p) {
            for (int c = 0; c < kChannels; ++c) {
                const int base = (p * 4 + c * 2) * kMdxBins;
                for (int t = 0; t < T; ++t)
                    for (int f = 0; f < kMdxBins; ++f) {
                        const size_t o =
                            ((size_t)base + f) * T + t;
                        zbuf[(size_t)t * kMdxBins + f] = {
                            out[o], out[o + (size_t)kMdxBins * T]};
                    }
                mdxIstft(zbuf.data(), T, wave.data());
                float* dst = pieces + ((size_t)p * kChannels + c) * kChunk;
                for (int i = 0; i < kChunk; ++i) dst[i] = (float)wave[i];
            }
        }
        return true;
    }
};

KitSeparator::KitSeparator(std::unique_ptr<Impl> impl)
    : impl_(std::move(impl)) {}
KitSeparator::~KitSeparator() = default;

std::unique_ptr<KitSeparator> KitSeparator::create(
    const std::string& modelDir, std::string* error, int numThreads) {
    auto impl = std::make_unique<Impl>();
    const std::string path = joinPath(modelDir, "mdx23c-drumsep.onnx");
    impl->session = loadSession(impl->env, path, numThreads, error);
    if (impl->session == nullptr) {
        if (error && error->empty())
            *error = "could not load mdx23c-drumsep.onnx";
        return nullptr;
    }
    return std::unique_ptr<KitSeparator>(new KitSeparator(std::move(impl)));
}

bool KitSeparator::split(const float* planar, std::size_t numFrames,
                         float* piecesOut, std::string* error,
                         const ProgressCallback& progress) {
    const int64_t N = (int64_t)numFrames;
    if (N == 0) return true;

    // Reflect border for longer inputs (demix_generic).
    const bool wide = N > 2 * (int64_t)kBorder;
    const int64_t M = wide ? N + 2 * (int64_t)kBorder : N;
    std::vector<float> mix((size_t)kChannels * (size_t)M);
    for (int c = 0; c < kChannels; ++c) {
        const float* src = planar + (size_t)c * (size_t)N;
        float* dst = mix.data() + (size_t)c * (size_t)M;
        for (int64_t i = 0; i < M; ++i)
            dst[i] = wide ? src[reflectIndex(i - kBorder, N)] : src[i];
    }

    // Chunk window: linear fades over the outer kFade samples
    // (torch.linspace(0, 1, kFade) / (1, 0, kFade)).
    std::vector<double> windowBase(kChunk);
    for (int64_t j = 0; j < kChunk; ++j) windowBase[(size_t)j] = 1.0;
    for (int64_t j = 0; j < kFade; ++j) {
        windowBase[(size_t)j] = (double)j / (double)(kFade - 1);
        windowBase[(size_t)(kChunk - kFade + j)] =
            1.0 - (double)j / (double)(kFade - 1);
    }

    const int totalChunks = (int)((M + kStep - 1) / kStep);
    std::vector<double> acc((size_t)kNumKitPieces * kChannels * (size_t)M,
                            0.0);
    std::vector<double> counter((size_t)M, 0.0);
    std::vector<float> part((size_t)kChannels * kChunk);
    std::vector<float> chunkPieces(
        (size_t)kNumKitPieces * kChannels * kChunk);
    std::vector<double> window(kChunk);

    int done = 0;
    for (int64_t i = 0; i < M; i += kStep) {
        const int64_t chunkLen = std::min<int64_t>(kChunk, M - i);
        for (int c = 0; c < kChannels; ++c) {
            const float* src = mix.data() + (size_t)c * (size_t)M + i;
            float* dst = part.data() + (size_t)c * kChunk;
            for (int64_t j = 0; j < kChunk; ++j) {
                if (j < chunkLen) dst[j] = src[j];
                else if (chunkLen > kChunk / 2)
                    dst[j] = src[reflectIndex(j, chunkLen)];
                else dst[j] = 0.f;
            }
        }
        if (!impl_->runChunk(part.data(), chunkPieces.data(), error))
            return false;

        window = windowBase;
        if (i == 0)
            for (int64_t j = 0; j < kFade; ++j) window[(size_t)j] = 1.0;
        else if (i + kStep >= M)
            for (int64_t j = 0; j < kFade; ++j)
                window[(size_t)(kChunk - kFade + j)] = 1.0;

        for (int pc = 0; pc < kNumKitPieces * kChannels; ++pc) {
            double* accRow = acc.data() + (size_t)pc * (size_t)M + i;
            const float* y = chunkPieces.data() + (size_t)pc * kChunk;
            for (int64_t j = 0; j < chunkLen; ++j)
                accRow[j] += (double)y[j] * window[(size_t)j];
        }
        for (int64_t j = 0; j < chunkLen; ++j)
            counter[(size_t)(i + j)] += window[(size_t)j];
        ++done;
        if (progress) progress(done, totalChunks);
    }

    for (int pc = 0; pc < kNumKitPieces * kChannels; ++pc) {
        const double* accRow = acc.data() + (size_t)pc * (size_t)M;
        float* dst = piecesOut + (size_t)pc * (size_t)N;
        for (int64_t t = 0; t < N; ++t) {
            const int64_t idx = wide ? kBorder + t : t;
            const double w = counter[(size_t)idx];
            double v = w != 0.0 ? accRow[idx] / w : 0.0;
            if (std::isnan(v)) v = 0.0;  // torch.nan_to_num
            dst[t] = (float)v;
        }
    }
    return true;
}

}  // namespace rocsplit
