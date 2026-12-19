// Copyright 2026 PalindromicBreadLoaf (palindromicbreadloaf@tuta.com)
// Copyright 2026 Ounce2NX contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// lsfg-deko3d's shader compile (lsfg/common/dksh.hpp) with Ounce2NX's uam
// (uam_bridge.h): in place of Cemu-nx's compile_uam.cpp. uam writes a file,
// so each shader goes through o2n::lsfgScratch() and is read back.
#include <lsfg/common/dksh.hpp>

#include <cstdio>
#include <mutex>
#include <string>

#include "lsfg_build.hpp"
#include "uam_bridge.h"

namespace o2n {
std::string& lsfgScratch()
{
    static std::string path;
    return path;
}
} // namespace o2n

namespace lsfg::dksh {

bool compiler_available() noexcept
{
    return true;
}

ErrorCode compile(const std::string_view glsl, Blob& out)
{
    out = Blob{};
    if (glsl.empty()) {
        return ErrorCode::invalid_argument;
    }
    static std::mutex mutex;
    std::lock_guard<std::mutex> lock(mutex);
    const std::string path = o2n::lsfgScratch();
    std::remove(path.c_str());
    const std::string source(glsl);
    if (!o2n_uam_compute(source.c_str(), path.c_str())) {
        out.log = "uam could not compile the shader";
        return ErrorCode::shader_compile_failed;
    }
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        return ErrorCode::shader_compile_failed;
    }
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (size > 0) {
        out.bytes.resize(static_cast<std::size_t>(size));
        if (std::fread(out.bytes.data(), 1, out.bytes.size(), f) != out.bytes.size()) {
            out.bytes.clear();
        }
    }
    std::fclose(f);
    std::remove(path.c_str());
    if (out.bytes.empty()) {
        return ErrorCode::shader_compile_failed;
    }
    return validate(out.bytes, out.program);
}

} // namespace lsfg::dksh
