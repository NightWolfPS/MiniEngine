cmake_minimum_required(VERSION 3.20)
project(MiniEngine C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# CMake 4.x отказывается собирать зависимости со старым cmake_minimum_required (ENet, GLEW) — разрешаем
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

# Собранная игра должна быть самодостаточной: без внешних DLL и без установки Visual C++ Redistributable
if(MSVC)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

include(FetchContent)

set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(glew-cmake_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(glew-cmake_BUILD_STATIC ON CACHE BOOL "" FORCE)
set(ONLY_LIBS ON CACHE BOOL "" FORCE)

# FreeType: static, self-contained TTF/OTF rasterization for the UI Runtime.
set(FT_DISABLE_ZLIB ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BZIP2 ON CACHE BOOL "" FORCE)
set(FT_DISABLE_PNG ON CACHE BOOL "" FORCE)
set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BROTLI ON CACHE BOOL "" FORCE)
set(FT_DISABLE_HVF ON CACHE BOOL "" FORCE)

# Jolt is built as a static C++17 library. Keep its compiler options isolated from MiniEngine.
set(ENABLE_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
set(OVERRIDE_CXX_FLAGS OFF CACHE BOOL "" FORCE)
set(GENERATE_DEBUG_SYMBOLS OFF CACHE BOOL "" FORCE)
set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "" FORCE)
set(FLOATING_POINT_EXCEPTIONS_ENABLED OFF CACHE BOOL "" FORCE)
set(CPP_EXCEPTIONS_ENABLED OFF CACHE BOOL "" FORCE)
set(CPP_RTTI_ENABLED OFF CACHE BOOL "" FORCE)
set(USE_STATIC_MSVC_RUNTIME_LIBRARY ON CACHE BOOL "" FORCE)
set(DEBUG_RENDERER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
set(DEBUG_RENDERER_IN_DISTRIBUTION OFF CACHE BOOL "" FORCE)
set(PROFILER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
set(PROFILER_IN_DISTRIBUTION OFF CACHE BOOL "" FORCE)
set(ENABLE_INSTALL OFF CACHE BOOL "" FORCE)

FetchContent_Declare(glfw  GIT_REPOSITORY https://github.com/glfw/glfw.git            GIT_TAG 3.4)
FetchContent_Declare(glm   GIT_REPOSITORY https://github.com/g-truc/glm.git           GIT_TAG 1.0.1)
FetchContent_Declare(glew  GIT_REPOSITORY https://github.com/Perlmint/glew-cmake.git  GIT_TAG glew-cmake-2.2.0)
FetchContent_Declare(enet  GIT_REPOSITORY https://github.com/lsalzman/enet.git        GIT_TAG v1.3.18)
FetchContent_Declare(imgui GIT_REPOSITORY https://github.com/ocornut/imgui.git        GIT_TAG v1.91.5)
FetchContent_Declare(lua   GIT_REPOSITORY https://github.com/lua/lua.git              GIT_TAG v5.4.6)
FetchContent_Declare(stb   GIT_REPOSITORY https://github.com/nothings/stb.git        GIT_TAG master GIT_SHALLOW TRUE)
FetchContent_Declare(freetype GIT_REPOSITORY https://github.com/freetype/freetype.git GIT_TAG VER-2-13-3 GIT_SHALLOW TRUE)
FetchContent_Declare(miniaudio GIT_REPOSITORY https://github.com/mackron/miniaudio.git GIT_TAG 0.11.26 GIT_SHALLOW TRUE)
FetchContent_Declare(JoltPhysics
  GIT_REPOSITORY https://github.com/jrouwe/JoltPhysics.git
  GIT_TAG v5.7.0
  GIT_SHALLOW TRUE
  SOURCE_SUBDIR Build
)
FetchContent_MakeAvailable(glfw glm glew enet imgui lua stb freetype JoltPhysics)
FetchContent_MakeAvailable(miniaudio)

# Lua (в репозитории нет CMake — собираем исходники сами)
file(GLOB LUA_SRC ${lua_SOURCE_DIR}/*.c)
list(FILTER LUA_SRC EXCLUDE REGEX "(lua|luac|onelua)\\.c$")
add_library(lua_lib STATIC ${LUA_SRC})
target_include_directories(lua_lib PUBLIC ${lua_SOURCE_DIR})

# Dear ImGui (редактор)
add_library(imgui_lib STATIC
  ${imgui_SOURCE_DIR}/imgui.cpp ${imgui_SOURCE_DIR}/imgui_draw.cpp
  ${imgui_SOURCE_DIR}/imgui_tables.cpp ${imgui_SOURCE_DIR}/imgui_widgets.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp)
target_include_directories(imgui_lib PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_link_libraries(imgui_lib PUBLIC glfw)

add_executable(engine src/main.cpp src/Audio.cpp)
target_compile_definitions(engine PRIVATE GLEW_STATIC NOMINMAX WIN32_LEAN_AND_MEAN)
target_include_directories(engine PRIVATE ${enet_SOURCE_DIR}/include ${glew_SOURCE_DIR}/include ${stb_SOURCE_DIR} ${miniaudio_SOURCE_DIR})
target_link_libraries(engine PRIVATE glfw glm::glm libglew_static enet lua_lib imgui_lib freetype Jolt)
if(WIN32)
  target_link_libraries(engine PRIVATE ws2_32 winmm)
endif()
if(MINGW)
  target_link_options(engine PRIVATE -static -static-libgcc -static-libstdc++)
endif()

# Копируем скрипты и сцены рядом с exe
add_custom_command(TARGET engine POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/scripts $<TARGET_FILE_DIR:engine>/scripts
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/scenes  $<TARGET_FILE_DIR:engine>/scenes
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/textures $<TARGET_FILE_DIR:engine>/textures
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/ui $<TARGET_FILE_DIR:engine>/ui
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/fonts $<TARGET_FILE_DIR:engine>/fonts
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/audio $<TARGET_FILE_DIR:engine>/audio)
