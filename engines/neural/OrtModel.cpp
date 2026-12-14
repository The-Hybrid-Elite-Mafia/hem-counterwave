// ONNX Runtime backend for the AI Rebuild.
//
// The runtime library is loaded at run time from the AI pack folder (LoadLibrary / dlopen), never linked: the
// CounterWave programs start and work normally on a PC without the pack, and the option says plainly what is missing.
// Only the C API header is needed at build time (fetched with the pinned ONNX Runtime release, see CMakeLists.txt).
#include "engines/neural/AiRebuild.h"

#include <mutex>
#include <string>

#if defined(CW_HAVE_ORT_HEADERS)
#include <onnxruntime_c_api.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#endif

namespace cw::neural {

#if defined(CW_HAVE_ORT_HEADERS)
namespace {

// The loaded runtime: one per process, kept for the life of the program (unloading ONNX Runtime is not supported).
struct Runtime {
    const OrtApi* api = nullptr;
    OrtEnv* env = nullptr;
    std::string error;
};

std::string statusText(const OrtApi* api, OrtStatus* st) {
    std::string s = api->GetErrorMessage(st);
    api->ReleaseStatus(st);
    return s;
}

Runtime& runtimeFor(const std::filesystem::path& dir) {
    static std::mutex m;
    static Runtime rt;
    std::lock_guard lock(m);
    if (rt.api) return rt; // loaded once; a failed attempt is retried (the user may have fixed the folder)
    rt.error.clear();
    using GetApiBaseFn = const OrtApiBase*(ORT_API_CALL*)();
    GetApiBaseFn getBase = nullptr;
#ifdef _WIN32
    // Absolute path only: a relative name would let Windows search other folders (DLL planting).
    std::error_code absEc;
    const auto lib = std::filesystem::absolute(dir / "onnxruntime.dll", absEc);
    // Altered search path: the runtime's own dependencies (the Visual C++ runtime DLLs shipped in the pack) are found
    // next to it.
    HMODULE h = LoadLibraryExW(lib.wstring().c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!h) {
        rt.error = "could not load " + lib.string() + " (Windows error " + std::to_string(GetLastError()) + ")";
        return rt;
    }
    getBase = reinterpret_cast<GetApiBaseFn>(reinterpret_cast<void*>(GetProcAddress(h, "OrtGetApiBase")));
#else
    // Absolute path only: a bare or relative name would make dlopen search LD_LIBRARY_PATH and the system folders.
    std::error_code absEc;
    const auto lib = std::filesystem::absolute(dir / "libonnxruntime.so", absEc);
    void* h = dlopen(lib.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!h) {
        const char* e = dlerror();
        rt.error = "could not load " + lib.string() + (e ? std::string(": ") + e : std::string());
        return rt;
    }
    getBase = reinterpret_cast<GetApiBaseFn>(dlsym(h, "OrtGetApiBase"));
#endif
    if (!getBase) {
        rt.error = "the ONNX Runtime library has no OrtGetApiBase";
        return rt;
    }
    const OrtApiBase* base = getBase();
    rt.api = base ? base->GetApi(ORT_API_VERSION) : nullptr;
    if (!rt.api) {
        rt.error = std::string("the ONNX Runtime library is too old (need API ") + std::to_string(ORT_API_VERSION) + ", found " +
                   (base ? base->GetVersionString() : "unknown") + ")";
        return rt;
    }
    if (OrtStatus* st = rt.api->CreateEnv(ORT_LOGGING_LEVEL_ERROR, "counterwave", &rt.env)) {
        rt.error = "ONNX Runtime could not start: " + statusText(rt.api, st);
        rt.api = nullptr;
    }
    return rt;
}

class OrtSpectralModel final : public ISpectralModel {
public:
    OrtSpectralModel(const OrtApi* api, OrtSession* s, OrtMemoryInfo* mi, std::string in, std::string out)
        : api_(api), session_(s), mem_(mi), inName_(std::move(in)), outName_(std::move(out)) {}
    ~OrtSpectralModel() override {
        if (session_) api_->ReleaseSession(session_);
        if (mem_) api_->ReleaseMemoryInfo(mem_);
    }
    OrtSpectralModel(const OrtSpectralModel&) = delete;
    OrtSpectralModel& operator=(const OrtSpectralModel&) = delete;

    std::expected<void, std::string> run(const std::vector<float>& spec, std::size_t frames, std::vector<float>& out) override {
        const int64_t shape[4] = {1, kRows, static_cast<int64_t>(frames), 2};
        if (spec.size() != static_cast<std::size_t>(kRows) * frames * 2) return std::unexpected("spectrum has the wrong size");
        OrtValue* in = nullptr;
        // ONNX Runtime does not write to inputs; the API takes a non-const pointer.
        if (OrtStatus* st = api_->CreateTensorWithDataAsOrtValue(mem_, const_cast<float*>(spec.data()), spec.size() * sizeof(float), shape, 4,
                                                                 ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &in))
            return std::unexpected(statusText(api_, st));
        const char* inNames[1] = {inName_.c_str()};
        const char* outNames[1] = {outName_.c_str()};
        OrtValue* res = nullptr;
        OrtStatus* st = api_->Run(session_, nullptr, inNames, &in, 1, outNames, 1, &res);
        api_->ReleaseValue(in);
        if (st) return std::unexpected(statusText(api_, st));
        float* p = nullptr;
        OrtTensorTypeAndShapeInfo* info = nullptr;
        size_t count = 0;
        if ((st = api_->GetTensorMutableData(res, reinterpret_cast<void**>(&p))) == nullptr && (st = api_->GetTensorTypeAndShape(res, &info)) == nullptr) {
            st = api_->GetTensorShapeElementCount(info, &count);
            api_->ReleaseTensorTypeAndShapeInfo(info);
        }
        if (st) {
            api_->ReleaseValue(res);
            return std::unexpected(statusText(api_, st));
        }
        out.assign(p, p + count);
        api_->ReleaseValue(res);
        return {};
    }

private:
    const OrtApi* api_;
    OrtSession* session_;
    OrtMemoryInfo* mem_;
    std::string inName_, outName_;
};

std::expected<std::unique_ptr<ISpectralModel>, std::string> loadModel(const Runtime& rt, const std::filesystem::path& file, int threads) {
    const OrtApi* api = rt.api;
    OrtSessionOptions* opts = nullptr;
    if (OrtStatus* st = api->CreateSessionOptions(&opts)) return std::unexpected(statusText(api, st));
    struct OptsGuard {
        const OrtApi* a;
        OrtSessionOptions* o;
        ~OptsGuard() { a->ReleaseSessionOptions(o); }
    } guard{api, opts};
    if (OrtStatus* st = api->SetSessionGraphOptimizationLevel(opts, ORT_ENABLE_ALL)) return std::unexpected(statusText(api, st));
    if (threads > 0)
        if (OrtStatus* st = api->SetIntraOpNumThreads(opts, threads)) return std::unexpected(statusText(api, st));
    OrtSession* session = nullptr;
#ifdef _WIN32
    const std::wstring path = file.wstring();
#else
    const std::string path = file.string();
#endif
    if (OrtStatus* st = api->CreateSession(rt.env, path.c_str(), opts, &session))
        return std::unexpected("could not open " + file.filename().string() + ": " + statusText(api, st));
    OrtAllocator* alloc = nullptr;
    std::string inName, outName;
    OrtStatus* st = api->GetAllocatorWithDefaultOptions(&alloc);
    char* name = nullptr;
    if (!st && !(st = api->SessionGetInputName(session, 0, alloc, &name))) {
        inName = name;
        st = api->AllocatorFree(alloc, name);
    }
    if (!st && !(st = api->SessionGetOutputName(session, 0, alloc, &name))) {
        outName = name;
        st = api->AllocatorFree(alloc, name);
    }
    OrtMemoryInfo* mi = nullptr;
    if (!st) st = api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &mi);
    if (st) {
        api->ReleaseSession(session);
        return std::unexpected(statusText(api, st));
    }
    return std::unique_ptr<ISpectralModel>(new OrtSpectralModel(api, session, mi, inName, outName));
}

} // namespace

std::expected<ModelLoader, std::string> openPack(const std::filesystem::path& dir, int threads) {
    std::error_code ec;
    if (dir.empty() || !std::filesystem::is_directory(dir, ec)) return std::unexpected("AI pack folder not found (" + dir.string() + ")");
    Runtime& rt = runtimeFor(dir);
    if (!rt.api) return std::unexpected("ONNX Runtime: " + rt.error);
    const Runtime* rtp = &rt;
    return ModelLoader([rtp, dir, threads](const std::string& file) -> std::expected<std::unique_ptr<ISpectralModel>, std::string> {
        std::error_code e2;
        if (!std::filesystem::is_regular_file(dir / file, e2)) return std::unexpected("the AI pack is missing " + file + " (" + dir.string() + ")");
        return loadModel(*rtp, dir / file, threads);
    });
}

#else

std::expected<ModelLoader, std::string> openPack(const std::filesystem::path& dir, int) {
    return std::unexpected("this build of CounterWave was made without AI Rebuild support (CW_WITH_AI_REBUILD=OFF); folder " + dir.string());
}

#endif

} // namespace cw::neural
