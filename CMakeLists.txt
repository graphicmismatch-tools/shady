cmake_minimum_required(VERSION 3.24)
project(shady LANGUAGES C CXX)
if(APPLE)
  enable_language(OBJC)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# --- slangc: external tool, never built here ---------------------------------
# Looks in tools/slang/bin first, then PATH. Override with -DSLANGC_EXECUTABLE=...
find_program(SLANGC_EXECUTABLE slangc HINTS "${CMAKE_SOURCE_DIR}/tools/slang/bin"
             DOC "slangc used at runtime to compile shaders")
if(SLANGC_EXECUTABLE)
  set(slangc_path "${SLANGC_EXECUTABLE}")
else()
  set(slangc_path "slangc")
  message(WARNING "slangc not found; the app will look for it on PATH at runtime. See README.md.")
endif()
file(TO_CMAKE_PATH "${slangc_path}" slangc_path)

# --- Dependencies, pinned to exact commits -----------------------------------
# Offline: -DFETCHCONTENT_SOURCE_DIR_SDL3=... and the same for IMGUI, UFBX and CGLTF
#      or: -DFETCHCONTENT_FULLY_DISCONNECTED=ON with an already populated FETCHCONTENT_BASE_DIR
include(FetchContent)
set(SDL3_COMMIT  4efb4a0d95e8187a77f2574d197e6843e483c5bf) # release-3.4.22
set(IMGUI_COMMIT 1ddd7ee13d12cf2663ca175141e38398fab39711) # v1.93.1
set(UFBX_COMMIT  29903ab594e6c569e41ec1bf683aff23a5356116) # v0.25.0, reads FBX and OBJ
set(CGLTF_COMMIT 360db1a95480fe102ae9c69b27c5d101167ff5ba) # v1.15

set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
foreach(unused AUDIO CAMERA JOYSTICK HAPTIC SENSOR)
  set(SDL_${unused} OFF CACHE BOOL "" FORCE)
endforeach()

# Commit archives instead of git clones: same pin, no multi-hundred-MB history.
FetchContent_Declare(SDL3  URL "https://github.com/libsdl-org/SDL/archive/${SDL3_COMMIT}.tar.gz")
FetchContent_Declare(imgui URL "https://github.com/ocornut/imgui/archive/${IMGUI_COMMIT}.tar.gz")
FetchContent_Declare(ufbx  URL "https://github.com/ufbx/ufbx/archive/${UFBX_COMMIT}.tar.gz")
FetchContent_Declare(cgltf URL "https://github.com/jkuhlmann/cgltf/archive/${CGLTF_COMMIT}.tar.gz")
FetchContent_MakeAvailable(SDL3 imgui ufbx cgltf)

add_library(ufbx STATIC ${ufbx_SOURCE_DIR}/ufbx.c)
target_include_directories(ufbx SYSTEM PUBLIC ${ufbx_SOURCE_DIR} ${cgltf_SOURCE_DIR}) # cgltf is only a header

add_library(imgui_sdl STATIC
  ${imgui_SOURCE_DIR}/imgui.cpp
  ${imgui_SOURCE_DIR}/imgui_draw.cpp
  ${imgui_SOURCE_DIR}/imgui_tables.cpp
  ${imgui_SOURCE_DIR}/imgui_widgets.cpp
  ${imgui_SOURCE_DIR}/misc/cpp/imgui_stdlib.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_sdlgpu3.cpp)
target_include_directories(imgui_sdl SYSTEM PUBLIC
  ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends ${imgui_SOURCE_DIR}/misc/cpp)
target_link_libraries(imgui_sdl PUBLIC SDL3::SDL3-static)

# --- App ----------------------------------------------------------------------
add_executable(shady
  src/main.cpp src/gpu_backend.cpp src/compiler.cpp src/mesh.cpp src/exporters.cpp src/help.cpp src/smoke_test.cpp
  src/editor.cpp src/language_server.cpp src/syntax.cpp src/json.cpp src/project.cpp src/bridge.cpp
  src/headless.cpp src/mcp.cpp)
target_link_libraries(shady PRIVATE imgui_sdl ufbx)
target_compile_definitions(shady PRIVATE
  SLANGC_EXECUTABLE="${slangc_path}"
  SOURCE_DIR="${CMAKE_SOURCE_DIR}")
if(MSVC)
  target_compile_options(shady PRIVATE /W4 /utf-8)
  target_compile_definitions(shady PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
else()
  target_compile_options(shady PRIVATE -Wall -Wextra)
endif()

# --- Self-contained folder: cmake --install build --component shady --prefix <dir>
install(TARGETS shady RUNTIME DESTINATION . COMPONENT shady)
install(FILES LICENSE README.md DESTINATION . COMPONENT shady)
install(DIRECTORY shaders docs plugins DESTINATION . COMPONENT shady)
install(FILES "${SDL3_SOURCE_DIR}/LICENSE.txt" DESTINATION licenses RENAME SDL3.txt COMPONENT shady)
install(FILES "${imgui_SOURCE_DIR}/LICENSE.txt" DESTINATION licenses RENAME imgui.txt COMPONENT shady)
install(FILES "${ufbx_SOURCE_DIR}/LICENSE" DESTINATION licenses RENAME ufbx.txt COMPONENT shady)
install(FILES "${cgltf_SOURCE_DIR}/LICENSE" DESTINATION licenses RENAME cgltf.txt COMPONENT shady)
# slangc from tools/slang, minus what Shady never uses (LLVM alone is 150 MB).
install(DIRECTORY tools/slang DESTINATION . COMPONENT shady USE_SOURCE_PERMISSIONS OPTIONAL
  PATTERN "*slang-llvm*" EXCLUDE
  PATTERN "*gfx*" EXCLUDE
  PATTERN "tools/slang/include" EXCLUDE
  PATTERN "*.lib" EXCLUDE
  PATTERN "*.pdb" EXCLUDE
  PATTERN "generated" EXCLUDE)

# Needs slangc, a GPU (or a software Vulkan driver) and a display (xvfb-run works).
enable_testing()
add_test(NAME smoke COMMAND shady --smoke "${CMAKE_BINARY_DIR}/smoke")
