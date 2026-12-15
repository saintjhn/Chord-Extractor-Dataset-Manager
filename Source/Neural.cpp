#include "Neural.h"
#include "BeatDetectionEngine.h"
#include "ort/onnxruntime_c_api.h"
#include <fstream>
#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#include "VerifyModel.h"
#else
#include <dlfcn.h>
#endif

namespace neural {
constexpr int rate = 22050, samples = 43844, hop = 256, keep = 128, trim = 22;
Paths installed() {
#ifdef _WIN32
    HMODULE module{};
    static const char anchor = 0;
    wchar_t file[32768]{}, local[MAX_PATH]{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&anchor), &module) ||
        !GetModuleFileNameW(module, file, 32768) ||
        FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, local)))
        return {};
    return {std::filesystem::path(file).parent_path() / "onnxruntime.dll",
            std::filesystem::path(local) / "ChordExtractor" / "nmp.onnx"};
#else
    return {};
#endif
}

// Only the CPU runtime adjacent to this module is loaded, never the DAW's working directory.
struct Runtime {
#ifdef _WIN32
    HMODULE lib{};
    ~Runtime() {
        if (lib)
            FreeLibrary(lib);
    }
#else
    void *lib{};
    ~Runtime() {
        if (lib)
            dlclose(lib);
    }
#endif
    const OrtApi *open(const std::filesystem::path &path) {
        if (!path.is_absolute())
            throw std::runtime_error("ORT path");
#ifdef _WIN32
        lib = LoadLibraryExW(path.c_str(), nullptr,
                             LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!lib) {
            const DWORD code = GetLastError();
            std::string error = "onnxruntime.dll load failed (Win32 " + std::to_string(code) + "). ";
            if (code == ERROR_MOD_NOT_FOUND) {
                if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
                    error += "Check the DLL beside the VST3. Reinstall the complete bundle.";
                else {
                    // Probe only after a failed load. Never change FL Studio's DLL search path.
                    for (auto name : {"VCRUNTIME140.dll", "VCRUNTIME140_1.dll",
                                      "MSVCP140.dll", "MSVCP140_1.dll"}) {
                        auto vc = LoadLibraryExA(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
                        if (!vc) {
                            const DWORD vcCode = GetLastError();
                            throw std::runtime_error(error + name + " probe failed (Win32 " +
                                std::to_string(vcCode) + "). Repair Microsoft Visual C++ x64.");
                        }
                        FreeLibrary(vc);
                    }
                    error += "Check dependent DLLs and reinstall the complete bundle.";
                }
            } else if (code == ERROR_BAD_EXE_FORMAT)
                error += "Check x64 architecture and DLL integrity.";
            else if (code == ERROR_PROC_NOT_FOUND)
                error += "Check dependency versions including Visual C++ x64.";
            throw std::runtime_error(error);
        }
        auto get = reinterpret_cast<decltype(&OrtGetApiBase)>(GetProcAddress(lib, "OrtGetApiBase"));
#else
        lib = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!lib)
            throw std::runtime_error("Cannot load ONNX Runtime");
        auto get = reinterpret_cast<decltype(&OrtGetApiBase)>(dlsym(lib, "OrtGetApiBase"));
#endif
        if (!get)
            throw std::runtime_error("OrtGetApiBase missing. Reinstall ONNX Runtime x64.");
        auto base = get();
        auto api = base ? base->GetApi(ORT_API_VERSION) : nullptr;
        if (!api)
            throw std::runtime_error("ONNX Runtime API " + std::to_string(ORT_API_VERSION) +
                                     " unavailable. Reinstall the bundled runtime.");
        return api;
    }
};
struct Engine {
    Runtime runtime;
    const OrtApi *api = nullptr;
    OrtEnv *env{};
    OrtSessionOptions *options{};
    OrtSession *session{};
    OrtMemoryInfo *memory{};
    OrtValue *input{}, *output{};
    std::array<float, samples> audio{};
    std::array<float, 172 * 88> predictions{};
    ~Engine() {
        if (!api)
            return;
        api->ReleaseValue(output);
        api->ReleaseValue(input);
        api->ReleaseMemoryInfo(memory);
        api->ReleaseSession(session);
        api->ReleaseSessionOptions(options);
        api->ReleaseEnv(env);
    }
    void check(OrtStatus *status) {
        if (!status)
            return;
        api->ReleaseStatus(status);
        throw std::runtime_error("ORT inference failed");
    }
    void init(const Paths &paths) {
        std::ifstream in(paths.model, std::ios::binary | std::ios::ate);
        if (!in || in.tellg() != 230444)
            throw std::runtime_error("Check nmp.onnx");
        std::vector<unsigned char> data(230444);
        if (!in.seekg(0).read(reinterpret_cast<char *>(data.data()), data.size()))
            throw std::runtime_error("Model read failed");
#ifdef _WIN32
        verifyBasicPitch(data);
#endif
        api = runtime.open(paths.library);
        check(api->CreateEnv(ORT_LOGGING_LEVEL_ERROR, "ChordExtractor", &env));
        check(api->DisableTelemetryEvents(env));
        check(api->CreateSessionOptions(&options));
        check(api->SetIntraOpNumThreads(options, 1));
        check(api->CreateSessionFromArray(env, data.data(), data.size(), options, &session));
        check(api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &memory));
        const int64_t x[] = {1, samples, 1}, y[] = {1, 172, 88};
        check(api->CreateTensorWithDataAsOrtValue(memory, audio.data(), sizeof(audio), x, 3,
                                                  ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &input));
        check(api->CreateTensorWithDataAsOrtValue(memory, predictions.data(), sizeof(predictions), y, 3,
                                                  ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &output));
    }
    void infer() {
        const char *x = "serving_default_input_2:0", *y = "StatefulPartitionedCall:1";
        check(api->Run(session, nullptr, &x, &input, 1, &y, 1, &output));
    }
};

// Polyphase windowed sinc. Position derives from the absolute sample index so
// rounding in one window cannot accumulate across the song.
struct Resampler {
    static constexpr int radius = 24;
    std::array<std::array<float, 2 * radius>, 256> table{};
    const Audio &a;
    explicit Resampler(const Audio &src) : a(src) {
        constexpr double pi = 3.141592653589793;
        const double cut = std::min(1., double(rate) / a.rate);
        for (int p = 0; p < 256; ++p) {
            double sum = 0;
            for (int i = 0; i < 2 * radius; ++i) {
                double d = i - radius + 1 - p / 256.;
                auto v = (d == 0 ? cut : sin(pi * d * cut) / (pi * d)) * (.5 + .5 * cos(pi * d / radius));
                table[p][i] = float(v);
                sum += v;
            }
            for (auto &v : table[p])
                v = float(v / sum);
        }
    }
    float mono(int64_t index) const {
        if (index < 0)
            return 0;
        auto pos = index * a.rate;
        auto base = pos / rate;
        auto frames = int64_t(a.stereo.size() / 2);
        if (base >= frames)
            return 0;
        if (a.rate == rate)
            return .5f * (a.stereo[2 * base] + a.stereo[2 * base + 1]);
        auto &weights = table[(pos % rate) * 256 / rate];
        float sum = 0;
        for (int i = 0; i < 2 * radius; ++i) {
            auto k = base - radius + 1 + i;
            if (k >= 0 && k < frames)
                sum += weights[i] * (a.stereo[2 * k] + a.stereo[2 * k + 1]);
        }
        return sum * .5f;
    }
};
Project analyse(const Audio &a, const Paths &paths, const std::atomic<bool> &cancel,
                std::atomic<int> &progress, Observer observer, int limit) {
    if (cancel)
        return {};
    auto engine = std::make_unique<Engine>();
    engine->init(paths);
    auto src = std::make_unique<Resampler>(a);
    Project result;
    result.neural = true;
    result.length = a.length();
    detectBeat(a, result);
    const int64_t total = int64_t(ceil(result.length * rate));
    std::array<int, 88> active{}, streak{};
    for (int64_t start = 0; start < total; start += keep * hop) {
        if (cancel)
            return {};
        for (int i = 0; i < samples; ++i)
            engine->audio[i] = src->mono(start + i - trim * hop);
        engine->infer();
        if (observer)
            observer(engine->predictions.data());
        // Retain just the centre of each prediction. Hysteresis spans windows.
        for (int j = 0; j < keep && start + j * hop < total; ++j) {
            Notes notes;
            double sum = 0;
            for (int n = 0; n < 88; ++n) {
                float v = engine->predictions[(j + trim) * 88 + n];
                if (!std::isfinite(v))
                    throw std::runtime_error("Invalid prediction");
                bool change = active[n] ? v < .20f : v >= .30f;
                streak[n] = change ? streak[n] + 1 : 0;
                if (streak[n] == 3) {
                    active[n] ^= 1;
                    streak[n] = 0;
                }
                if (active[n]) {
                    notes.push_back(n + 21);
                    sum += v;
                }
            }
            // Backdate both edges by the same two-frame confirmation delay.
            if (notes.empty())
                continue;
            const double t = std::max(0., double(start + (j - 2) * hop) / rate);
            double end = std::min(result.length, double(start + (j - 1) * hop) / rate);
            if (start + (j + 1) * hop >= total)
                end = result.length;
            auto &blocks = result.chords;
            if (!blocks.empty() && blocks.back().end == t && blocks.back().custom == notes)
                blocks.back().end = end;
            else {
                if (blocks.size() >= 100000)
                    throw std::runtime_error("Too many note blocks");
                blocks.push_back({t, end, notes.front() % 12, 0, -1, sum / notes.size(), std::move(notes)});
            }
        }
        progress = int(limit * std::min(total, start + keep * hop) / total);
    }
    return result;
}
} // namespace neural
