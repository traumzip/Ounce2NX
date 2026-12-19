// o2n-lsfg-build <root>: makes frame generation's shaders from
// <root>/lsfg/Lossless.dll as the settings app does (desktop builds only).
#include <cstdio>
#include <string>

#include "lsfg_build.hpp"

int main(int argc, char** argv)
{
    if (argc != 2) {
        std::fprintf(stderr, "usage: o2n-lsfg-build <root>\n");
        return 2;
    }
    const std::string root = argv[1];
    std::string error;
    bool ok = o2n::lsfgBuild(root, [](int done, int total) { std::printf("%d/%d\n", done, total); },
                             &error);
    if (!ok) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    std::printf("built: %s\n", o2n::lsfgBuilt(root) ? "yes" : "no");
    return 0;
}
