// Frame generation's shaders, made on the console (lsfg_build.hpp).
#include "lsfg_build.hpp"

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <vector>

#ifdef O2N_LSFG_BUILDER
#include <lsfg/common/cache_store.hpp>
#include <lsfg/common/pe_resources.hpp>
#include <lsfg/common/prepare.hpp>
#include <lsfg/common/sha256.hpp>
#include <lsfg/common/shader_set.hpp>
#endif

namespace o2n {

namespace {

bool exists(const std::string& path)
{
    struct stat st;
    return stat(path.c_str(), &st) == 0;
}

// A folder of files (no folders in it) and the folder.
void removeFlat(const std::string& dir)
{
    if (DIR* d = opendir(dir.c_str())) {
        std::vector<std::string> names;
        while (dirent* e = readdir(d)) {
            std::string n = e->d_name;
            if (n != "." && n != "..") {
                names.push_back(n);
            }
        }
        closedir(d);
        for (const auto& n : names) {
            std::remove((dir + "/" + n).c_str());
        }
    }
    rmdir(dir.c_str());
}

std::string cacheDir(const std::string& root)
{
    return lsfgDir(root) + "/cache";
}

#ifdef O2N_LSFG_BUILDER
bool readFile(const std::string& path, std::vector<std::uint8_t>& out)
{
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        return false;
    }
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    bool ok = size > 0 && size <= 512L * 1024 * 1024;
    if (ok) {
        out.resize(static_cast<std::size_t>(size));
        ok = std::fread(out.data(), 1, out.size(), f) == out.size();
    }
    std::fclose(f);
    return ok;
}

// The options the runtime loads with (nvn_fg.cpp: performance, high precision).
lsfg::prepare::Options options()
{
    lsfg::prepare::Options o;
    o.precision = lsfg::shaders::Precision::high;
    o.graph.performance = true;
    return o;
}
#endif

} // namespace

std::string lsfgDir(const std::string& root)
{
    return root + "/lsfg";
}

std::string lsfgDllPath(const std::string& root)
{
    return lsfgDir(root) + "/Lossless.dll";
}

bool lsfgDllPresent(const std::string& root)
{
    return exists(lsfgDllPath(root));
}

bool lsfgCanBuild()
{
#ifdef O2N_LSFG_BUILDER
    return true;
#else
    return false;
#endif
}

bool lsfgBuilt(const std::string& root)
{
#ifdef O2N_LSFG_BUILDER
    std::vector<std::uint8_t> dll;
    if (!readFile(lsfgDllPath(root), dll)) {
        return false;
    }
    lsfg::cache::Loaded cached;
    if (!lsfg::succeeded(lsfg::cache::read(cacheDir(root) + "/Performance", cached))) {
        return false;
    }
    return cached.header.dll_size == dll.size() && cached.header.dll_hash == lsfg::sha256(dll);
#else
    return exists(cacheDir(root) + "/Performance/manifest.bin");
#endif
}

bool lsfgBuild(const std::string& root, const std::function<void(int, int)>& progress,
               std::string* error)
{
#ifdef O2N_LSFG_BUILDER
    std::vector<std::uint8_t> dll;
    if (!readFile(lsfgDllPath(root), dll)) {
        *error = "Could not read " + lsfgDllPath(root);
        return false;
    }
    const lsfg::prepare::Options opt = options();

    // How many shaders: for the progress.
    int total = 0;
    {
        lsfg::pe::ResourceTable table;
        lsfg::shaders::ShaderSet set;
        std::vector<lsfg::shaders::ModuleRequest> requests;
        if (!lsfg::succeeded(lsfg::pe::enumerate_resources(dll, table)) ||
            !lsfg::succeeded(lsfg::shaders::identify(dll, table.resources, set)) ||
            !lsfg::succeeded(
                lsfg::shaders::required_modules(set, opt.precision, opt.graph.performance, requests))) {
            *error = "This Lossless.dll is not a version frame generation knows";
            return false;
        }
        total = static_cast<int>(requests.size());
    }
    progress(0, total);

    const std::string cache = cacheDir(root);
    const std::string fresh = cache + "/Performance.new";
    const std::string live = cache + "/Performance";
    const std::string old = cache + "/Performance.old";
    mkdir(lsfgDir(root).c_str(), 0777);
    mkdir(cache.c_str(), 0777);
    removeFlat(fresh);
    removeFlat(old);
    mkdir(fresh.c_str(), 0777);
    lsfgScratch() = cache + "/compile.dksh";

    lsfg::prepare::Result result;
    int done = 0;
    lsfg::ErrorCode code;
    try {
        code = lsfg::prepare::run(dll, opt, result, [&](const lsfg::prepare::ModuleReport&) {
            progress(++done, total);
        });
    } catch (...) {
        code = lsfg::ErrorCode::shader_compile_failed;
    }
    std::remove(lsfgScratch().c_str());
    if (!lsfg::succeeded(code)) {
        removeFlat(fresh);
        *error = "The shaders could not be made (" + std::string(lsfg::error_name(code)) + ")";
        return false;
    }
    lsfg::cache::Loaded check;
    if (!lsfg::succeeded(lsfg::cache::write(fresh, result.contents)) ||
        !lsfg::succeeded(lsfg::cache::read(fresh, check)) ||
        !lsfg::cache::same_modules(check, result.contents)) {
        removeFlat(fresh);
        *error = "The shaders could not be saved to the SD card";
        return false;
    }
    // The new ones in place of the old ones.
    if (exists(live) && std::rename(live.c_str(), old.c_str()) != 0) {
        removeFlat(fresh);
        *error = "The old shaders could not be replaced";
        return false;
    }
    if (std::rename(fresh.c_str(), live.c_str()) != 0) {
        std::rename(old.c_str(), live.c_str());
        removeFlat(fresh);
        *error = "The shaders could not be put in place";
        return false;
    }
    removeFlat(old);
    return true;
#else
    *error = "This build of the settings app cannot make frame generation's shaders";
    return false;
#endif
}

#ifndef O2N_LSFG_BUILDER
std::string& lsfgScratch()
{
    static std::string path;
    return path;
}
#endif

} // namespace o2n
