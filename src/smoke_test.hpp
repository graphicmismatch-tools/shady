#pragma once
#include "gpu_backend.hpp"

#include <filesystem>

// End-to-end check on the real GPU backend (`shady --smoke <dir>`): compile,
// render, survive a broken shader, export. Returns a process exit code.
int runSmokeTest(GpuBackend& gpu, const std::filesystem::path& outDir);
