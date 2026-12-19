// Ounce2NX's uam as a library: one compute shader from GLSL to a .dksh file,
// written by uam's own code (DekoCompiler::OutputDksh), so the file is the
// one its command line makes. Built with uam's sources (lsfg.cmake).
#include "compiler_iface.h"

#include "uam_bridge.h"

extern "C" int o2n_uam_compute(const char* glsl, const char* dksh_path)
{
    DekoCompiler compiler{pipeline_stage_compute};
    if (!compiler.CompileGlsl(glsl)) {
        return 0;
    }
    compiler.OutputDksh(dksh_path);
    return 1;
}
