// Frame generation's shaders (o2n/fg.h), made on the console from the
// player's own copy of Lossless Scaling's Lossless.dll: the same for every
// game, made once and again only when the DLL changes.
#pragma once

#include <functional>
#include <string>

namespace o2n {

// The folder of the settings app's root ("<root>/lsfg"): Lossless.dll goes
// there, and the shaders are made in cache/Performance in it.
std::string lsfgDir(const std::string& root);
std::string lsfgDllPath(const std::string& root);

// Lossless.dll is in the folder.
bool lsfgDllPresent(const std::string& root);
// The shaders are there and were made from the Lossless.dll there now.
bool lsfgBuilt(const std::string& root);
// This build of the app can make them (built with uam and SPIRV-Cross).
bool lsfgCanBuild();
// Makes them from the Lossless.dll there. progress(done, total) after each
// shader, on the calling thread. False with *error on failure; the old
// shaders, if any, stay until the new ones are all made.
bool lsfgBuild(const std::string& root, const std::function<void(int, int)>& progress,
               std::string* error);

// The file uam writes each shader to (uam_compile.cpp).
std::string& lsfgScratch();

} // namespace o2n
