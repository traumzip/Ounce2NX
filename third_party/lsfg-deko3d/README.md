lsfg-deko3d (PalindromicBreadLoaf, GPL-3.0-or-later), from NaGaa95/Cemu-nx (third_party/lsfg-deko3d,
commit b8c55be8), without include/lsfg/backend/waves.hpp and src/compile_uam.cpp (Cemu-nx's uam bridge).
Unmodified except include/lsfg/common/version.hpp, generated there by CMake and fixed strings here: the
SPIRV-Cross and uam the settings app builds in (scripts/build-shader-tools.sh).

The runtime (app/Makefile) builds all of src/ but prepare.cpp and translate.cpp, which make the shaders:
the settings app builds those (src/settings/lsfg), with src/settings/lsfg/uam_compile.cpp in place of
compile_uam.cpp. The shaders are made on the console from the player's own Lossless.dll and are never part
of this tree.
