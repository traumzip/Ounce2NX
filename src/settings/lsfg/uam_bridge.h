// Ounce2NX's uam, linked into the settings app (lsfg.cmake).
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Compiles one GLSL compute shader to a .dksh file at dksh_path, as
   "uam --stage=comp" does. 1 when it compiled, 0 when it did not (no file
   written then). One at a time: uam keeps state between calls. */
int o2n_uam_compute(const char* glsl, const char* dksh_path);

#ifdef __cplusplus
}
#endif
