# haku-based-mac 原生桌面前端 (haku-based-mac)：基于静态链接 SDL3 + CAMetalLayer + CVDisplayLink。

set(NC_SDL3 "${NC_DEPS}/SDL3")
if(NOT EXISTS "${NC_SDL3}/CMakeLists.txt")
  message(STATUS "haku-based-mac: 未找到 SDL3 (${NC_SDL3})，跳过 macOS 桌面前端目标")
  return()
endif()

# 裁剪仅保留桌面前端所需的 SDL3 子系统（Cocoa 视频、Metal 视图、事件循环与 HIDAPI 手柄），
# 禁用 SDL 音频/渲染器/OpenGL 等模块以缩短编译时间并避免与 AudioToolbox 重复。
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
set(SDL_AUDIO OFF CACHE BOOL "" FORCE)
set(SDL_CAMERA OFF CACHE BOOL "" FORCE)
set(SDL_DIALOG OFF CACHE BOOL "" FORCE)
set(SDL_GPU OFF CACHE BOOL "" FORCE)
set(SDL_OPENGL OFF CACHE BOOL "" FORCE)
set(SDL_OPENGLES OFF CACHE BOOL "" FORCE)
set(SDL_RENDER OFF CACHE BOOL "" FORCE)
set(SDL_VULKAN OFF CACHE BOOL "" FORCE)
set(SDL_POWER OFF CACHE BOOL "" FORCE)
set(SDL_SENSOR OFF CACHE BOOL "" FORCE)
set(SDL_HAPTIC OFF CACHE BOOL "" FORCE)
set(SDL_VIDEO ON CACHE BOOL "" FORCE)
set(SDL_METAL ON CACHE BOOL "" FORCE)
set(SDL_JOYSTICK ON CACHE BOOL "" FORCE)
set(SDL_HIDAPI ON CACHE BOOL "" FORCE)

# 临时保存并关闭 ThinLTO，防止 Release 模式下 LTO 影响 SDL3 的 Objective-C 编译单元
set(_nc_saved_ipo "${CMAKE_INTERPROCEDURAL_OPTIMIZATION}")
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION OFF)
add_subdirectory("${NC_SDL3}" "${CMAKE_BINARY_DIR}/sdl3-mac" EXCLUDE_FROM_ALL)
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION "${_nc_saved_ipo}")

add_executable(haku_based_mac
  "${CMAKE_CURRENT_SOURCE_DIR}/app/mac_main.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/app/mac_menu.m"
  "${CMAKE_CURRENT_SOURCE_DIR}/app/mac_cheats.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/app/cheat_text.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/app/present.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/app/vsync.c"
)
set_target_properties(haku_based_mac PROPERTIES OUTPUT_NAME "haku-based-mac")
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/app/mac_menu.m"
  PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
target_link_libraries(haku_based_mac PRIVATE
  haku_based_mac_native
  haku_based_mac_hle
  haku_based_mac_apu
  nc_slirp
  z
  SDL3::SDL3-static
  "-framework AppKit"
  "-framework UniformTypeIdentifiers"
  "-framework CoreVideo"
  "-framework CoreGraphics"
)
target_compile_options(haku_based_mac PRIVATE -Wall -Wno-unused-parameter)

# 生成自包含 macOS 应用包 target (haku-based-mac.app)
add_custom_target(haku_based_mac_app
  COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/cmake/package_mac_app.sh"
    "$<TARGET_FILE:haku_based_mac>"
    "${CMAKE_BINARY_DIR}/haku-based-mac.app"
    "${NC_REPO}"
  DEPENDS haku_based_mac "${CMAKE_CURRENT_SOURCE_DIR}/app/Info.plist"
  COMMENT "正在打包独立 macOS 应用 haku-based-mac.app"
  VERBATIM
)
