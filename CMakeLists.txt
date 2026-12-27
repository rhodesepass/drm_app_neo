cmake_minimum_required(VERSION 3.10)
project(epass_drm_app C)
include(FetchContent)

# ============================================================================
# Git 版本信息
# ============================================================================
set(EPASS_VERSION_SOURCE "${CMAKE_SOURCE_DIR}" CACHE PATH "Source checkout for build identification")
find_package(Git QUIET)
if(GIT_FOUND AND EXISTS "${EPASS_VERSION_SOURCE}/.git")
  execute_process(
      COMMAND ${GIT_EXECUTABLE} describe --tags --always --dirty
      WORKING_DIRECTORY "${EPASS_VERSION_SOURCE}"
      OUTPUT_VARIABLE GIT_TAG
      OUTPUT_STRIP_TRAILING_WHITESPACE
      ERROR_QUIET
  )
  execute_process(
      COMMAND ${GIT_EXECUTABLE} rev-parse --short HEAD
      WORKING_DIRECTORY "${EPASS_VERSION_SOURCE}"
      OUTPUT_VARIABLE GIT_COMMIT
      OUTPUT_STRIP_TRAILING_WHITESPACE
      ERROR_QUIET
  )
elseif(EPASS_SOURCE_REVISION)
  if(EPASS_RELEASE_VERSION)
    set(GIT_TAG "${EPASS_RELEASE_VERSION}")
  else()
    set(GIT_TAG "build")
  endif()
  string(SUBSTRING "${EPASS_SOURCE_REVISION}" 0 8 GIT_COMMIT)
else()
  set(GIT_TAG "local")
  set(GIT_COMMIT "unknown")
endif()
message(STATUS "Git tag: ${GIT_TAG}")
message(STATUS "Git commit: ${GIT_COMMIT}")

# ============================================================================
# 编译选项
# ============================================================================
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# D1s 使用 720 屏。F1C 仍有两种屏幕。
option(TARGET_PC "Build PC targets only (OFF = device targets only)" OFF)
if(TARGET_PC)
  message(STATUS "TARGET_PC=ON  → building PC targets only")
else()
  message(STATUS "TARGET_PC=OFF → building device targets only")
endif()

# 目标 SoC。差异是硬件绑定的，内核版本只是跟着 SoC 走的结果：
#   f1c = F1C200s + 5.4.99，DEBE/DEFE，VE 带 MPEG 旋转单元(SDROT)，
#         H.264 stateless 走 pre-stable uapi
#   d1s = D1s + 7.x，DE2 mixer，无旋转单元，走内核头里的 stable uapi
# uapi 差异全部封装在 srgnvdec 包里(按 SRGNVDEC_UAPI 构建)；这里的开关只剩
# drm_warpper 的 FB modifier 分支(tiled vs linear)在用，并在下方与找到的
# srgnvdec 配置对账。
set(EPASS_PLATFORM "f1c" CACHE STRING "Target SoC platform (f1c|d1s)")
set_property(CACHE EPASS_PLATFORM PROPERTY STRINGS f1c d1s)

if(EPASS_PLATFORM STREQUAL "f1c")
  set(EPASS_PLATFORM_F1C 1)
elseif(EPASS_PLATFORM STREQUAL "d1s")
  set(EPASS_PLATFORM_F1C 0)
else()
  message(FATAL_ERROR "EPASS_PLATFORM must be f1c or d1s (got '${EPASS_PLATFORM}')")
endif()
message(STATUS "EPASS_PLATFORM=${EPASS_PLATFORM}")

set(_fallback_config "${CMAKE_CURRENT_SOURCE_DIR}/assets/fallback/epconfig.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_fallback_config}")
file(READ "${_fallback_config}" _fallback_hex HEX)
string(REGEX REPLACE "(..)" "0x\\1," EPASS_FALLBACK_BYTES "${_fallback_hex}")
configure_file(cmake/fallback_config.h.in generated/fallback_config.h @ONLY)

if(TARGET_PC OR EPASS_PLATFORM STREQUAL "d1s")
  set(_menu_row_cache_default ON)
else()
  set(_menu_row_cache_default OFF)
endif()
option(EPASS_MENU_ROW_CACHE "Cache rendered C8 main menu scanlines" ${_menu_row_cache_default})
set_property(SOURCE src/ui_screens/row_cache.c APPEND PROPERTY
  COMPILE_DEFINITIONS EPASS_MENU_ROW_CACHE=$<BOOL:${EPASS_MENU_ROW_CACHE}>)

if(TARGET_PC OR EPASS_PLATFORM STREQUAL "d1s")
  set(_epass_draw_lines 128)
else()
  set(_epass_draw_lines 16)
endif()
set(EPASS_UI_DRAW_LINES ${_epass_draw_lines} CACHE STRING "ARGB8888 partial draw buffer height in full-width rows")
if(NOT EPASS_UI_DRAW_LINES MATCHES "^[1-9][0-9]*$" OR EPASS_UI_DRAW_LINES GREATER 640)
  message(FATAL_ERROR "EPASS_UI_DRAW_LINES must be between 1 and 640")
endif()
set_property(SOURCE src/render/lvgl_drm_warp.c APPEND PROPERTY
  COMPILE_DEFINITIONS EPASS_UI_DRAW_LINES=${EPASS_UI_DRAW_LINES})

set(EPASS_UI_C8_CACHE_BITS 13 CACHE STRING "log2 of the number of ARGB color lookup cache slots")
if(NOT EPASS_UI_C8_CACHE_BITS MATCHES "^(10|11|12|13|14|15|16)$")
  message(FATAL_ERROR "EPASS_UI_C8_CACHE_BITS must be between 10 and 16")
endif()
set_property(SOURCE src/render/ui_palette.c APPEND PROPERTY
  COMPILE_DEFINITIONS EPASS_UI_C8_CACHE_BITS=${EPASS_UI_C8_CACHE_BITS})

set(_spine_default OFF)
if(TARGET_PC OR EPASS_PLATFORM STREQUAL "d1s")
  set(_spine_default ON)
endif()
option(EPASS_ENABLE_SPINE "Enable Spine 3.8 C8 overlays" ${_spine_default})
if(EPASS_ENABLE_SPINE)
  include(cmake/Spine.cmake)
endif()
function(epass_link_spine name)
  target_compile_definitions(${name} PRIVATE EPASS_ENABLE_SPINE=$<BOOL:${EPASS_ENABLE_SPINE}>)
  if(EPASS_ENABLE_SPINE)
    target_link_libraries(${name} epass_spine)
    add_custom_command(TARGET ${name} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:${name}>/res/licenses
      COMMAND ${CMAKE_COMMAND} -E copy_if_different ${spine38_SOURCE_DIR}/LICENSE
        $<TARGET_FILE_DIR:${name}>/res/licenses/spine-runtime.txt
      VERBATIM)
  endif()
endfunction()

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
  set(APP_RELEASE ON CACHE BOOL "Build type" FORCE)
  message(STATUS "No build type specified, defaulting to release mode.")
else()
  if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(APP_RELEASE OFF CACHE BOOL "Build type" FORCE)
    message(STATUS "App is building in debug mode.")
  elseif(CMAKE_BUILD_TYPE STREQUAL "Release")
    set(APP_RELEASE ON CACHE BOOL "Build type" FORCE)
    message(STATUS "App is building in release mode.")
  else()
    message(FATAL_ERROR "Invalid build type: ${CMAKE_BUILD_TYPE}")
  endif()
endif()

# ============================================================================
# 依赖库查找
# ============================================================================
find_package(PNG REQUIRED)
find_package(PkgConfig REQUIRED)
# libdrm 仅设备/Linux PC 需要（drm_warpper.h 的结构体类型）；Windows(mingw) 无此
# 包，PC 的 drm_warpper.h 走占位类型（见 #ifdef _WIN32）。
if(NOT WIN32)
  pkg_check_modules(LIBDRM REQUIRED libdrm)
endif()
pkg_check_modules(FREETYPE REQUIRED freetype2)
if(NOT TARGET_PC)
  pkg_check_modules(LIBEVDEV REQUIRED libevdev)

  # 解码栈 —— 独立包 srgnvdec (buildroot staging 自动命中; 裸 dev 构建传
  # -DCMAKE_PREFIX_PATH=<srgnvdec 安装前缀>)。uapi 布局宏随 imported target
  # 带入, 不手传 -D。
  find_package(srgnvdec REQUIRED CONFIG)
  # 库的 uapi/PP 配置必须和 EPASS_PLATFORM 对上, 链错了控制结构体布局不匹配,
  # 到真机上才炸 —— 在 configure 期拦下。
  get_target_property(_srgnvdec_defs srgnvdec::srgnvdec INTERFACE_COMPILE_DEFINITIONS)
  string(REGEX MATCH "SRGNVDEC_UAPI_PRESTABLE=([01])" _m "${_srgnvdec_defs}")
  set(_srgnvdec_prestable "${CMAKE_MATCH_1}")
  string(REGEX MATCH "SRGNVDEC_HAVE_PP=([01])" _m "${_srgnvdec_defs}")
  set(_srgnvdec_pp "${CMAKE_MATCH_1}")
  if(NOT _srgnvdec_prestable STREQUAL "${EPASS_PLATFORM_F1C}")
    message(FATAL_ERROR "srgnvdec 编的是 UAPI_PRESTABLE=${_srgnvdec_prestable}, "
      "但 EPASS_PLATFORM=${EPASS_PLATFORM} 需要 ${EPASS_PLATFORM_F1C} "
      "(f1c=prestable/5.4, d1s=stable)")
  endif()
  if(EPASS_PLATFORM_F1C AND NOT _srgnvdec_pp STREQUAL "1")
    message(FATAL_ERROR "f1c 需要 SDROT, srgnvdec 必须以 SRGNVDEC_WITH_PP=ON 构建")
  endif()
endif()

# 系统共享字体 (buildroot 的 epass-fonts 包)。找到就用它导出的目录, 编译期把
# FONT_REGISTRY_DIR 定成 /usr/share/fonts/epass, font_registry 直接读那里,
# app 不再自带字体。找不到 (纯本地 dev 构建, 无 staging) 则回退到随可执行文件
# 自带 res/fonts (下方 RES_FONT 那套)。
pkg_check_modules(EPASS_FONTS QUIET epass-fonts)
if(EPASS_FONTS_FOUND)
  pkg_get_variable(EPASS_FONTS_DIR epass-fonts fontsdir)
  message(STATUS "epass-fonts found, shared font dir: ${EPASS_FONTS_DIR}")
else()
  message(STATUS "epass-fonts not found, bundling fonts into res/fonts (dev fallback)")
endif()

# ============================================================================
# LVGL —— 优先用系统共享库, 否则下载 release 归档就地静态编 (无 submodule)
# ============================================================================
# 设备/buildroot 构建: staging 里有 pkg-config 的 lvgl (共享库 + 权威 lv_conf.h)。
# 找到就建一个同名 INTERFACE 目标 lvgl, 下游 target_link_libraries(... lvgl) 一行
# 不用改 —— 等价于把静态 .a 换成 -llvgl, 符号名不变。
# 找不到 (纯本地 PC 开发, 无 sysroot) 则退回 FetchContent 下载 v9.5.0 release 归档
# 就地静态编, 用本仓库自带 src/lv_conf.h 作配置源。
find_package(PkgConfig REQUIRED)
pkg_check_modules(LVGL IMPORTED_TARGET lvgl)
if(LVGL_FOUND)
  message(STATUS "LVGL: using system shared lib ${LVGL_VERSION} (${LVGL_LIBDIR})")
  # 同名 INTERFACE 目标 lvgl 转发系统库 (include/-L/-llvgl 都由 PkgConfig::LVGL 带);
  # 不能直接 target_link_libraries(lvgl INTERFACE ${LVGL_LIBRARIES}), 因为它值就是
  # 字符串 "lvgl" —— 会被当成对本目标自身的引用, -llvgl 反而丢掉。
  add_library(lvgl INTERFACE)
  target_link_libraries(lvgl INTERFACE PkgConfig::LVGL)
else()
  message(STATUS "LVGL: system lib not found, fetching v9.5.0 release archive (static)")
  include(FetchContent)
  set(LV_BUILD_CONF_PATH ${CMAKE_SOURCE_DIR}/src/lv_conf.h CACHE PATH "lv_conf.h path" FORCE)
  set(CONFIG_LV_BUILD_EXAMPLES OFF CACHE BOOL "Build LVGL examples" FORCE)
  set(CONFIG_LV_BUILD_DEMOS OFF CACHE BOOL "Build LVGL demos" FORCE)
  set(CONFIG_LV_USE_THORVG_INTERNAL OFF CACHE BOOL "Use internal ThorVG (needs CXX)" FORCE)
  # 独立工具链可能没 C++ 前端: 把 CXX 指向 C 编译器并跳过探测 (反正没真 .cpp 要编)
  set(CMAKE_CXX_COMPILER ${CMAKE_C_COMPILER} CACHE FILEPATH "" FORCE)
  set(CMAKE_CXX_COMPILER_FORCED TRUE)
  # 解到名为 lvgl 的目录 (而非默认 _deps/lvgl-src), 好让下面把父目录加进 include 后
  # 工程里的 #include <lvgl/lvgl.h> 照旧能解析。
  FetchContent_Declare(lvgl
    URL https://github.com/lvgl/lvgl/archive/refs/tags/v9.5.0.tar.gz
    SOURCE_DIR ${CMAKE_BINARY_DIR}/_lvgl/lvgl)
  FetchContent_MakeAvailable(lvgl)
  include(cmake/LvglDraw.cmake)
  epass_patch_lvgl_draw()
  # os_desktop.cmake 无条件把 src 下 .cpp (glTF/TFT_eSPI/LovyanGFX/vg_lite_tvg 桥接)
  # 塞进 lvgl 库, 摘掉以免那个假 CXX 去真编 C++。
  get_target_property(LVGL_SRCS lvgl SOURCES)
  list(FILTER LVGL_SRCS EXCLUDE REGEX "\\.cpp$")
  set_target_properties(lvgl PROPERTIES SOURCES "${LVGL_SRCS}")
  target_include_directories(lvgl PRIVATE ${FREETYPE_INCLUDE_DIRS})
endif()

# ============================================================================
# 源文件
# ============================================================================
# 平台无关的公共源；显示/视频/按键三个后端缝按 target 追加：
#   设备 = drm_warpper.c + mediaplayer.c(链 srgnvdec) + key_enc_evdev.c
#   PC   = drm_warpper_sdl.c + mediaplayer_ffmpeg.c + key_sdl.c
set(EPASS_PASS_SOURCES
  src/overlay/pass_cards.c
  src/overlay/pass_theme.c
  src/overlay/pass_stage.c
  src/overlay/pass_celestial.c
  src/overlay/pass_signal.c
  src/overlay/pass_verdict.c
)

set(EPASS_SOURCES
  src/main.c

  src/prts/prts.c
  src/prts/catalog_index.c
  src/prts/operators.c

  src/apps/apps.c
  src/apps/apps_sort.c
  src/apps/apps_autostart.c
  src/apps/extmap.c
  src/apps/apps_cfg_parse.c
  src/apps/ipc_common.c

  src/render/layer_animation.c
  src/render/lvgl_drm_warp.c
  src/render/fbdraw.c
  src/render/c8pal.c
  src/render/video_memory_budget.c

  src/ui/font_registry.c
  src/ui/ui_theme.c
  src/ui/filemanager.c
  src/ui/battery.c
  src/ui/ipc_helper.c
  src/ui/uix_session.c

  # 手写 UI (取代 EEZ)
  src/ui_screens/screen_manager.c
  src/ui_screens/styles.c
  src/ui_screens/screens/screen_common.c
  src/ui_screens/handoff.c
  src/ui_screens/row_cache.c
  src/render/ui_palette.c
  src/ui_screens/screens/screen_mainmenu.c
  src/ui_screens/screens/screen_oplist.c
  src/ui_screens/screens/screen_sysinfo.c
  src/ui_screens/screens/screen_spinner.c
  src/ui_screens/screens/screen_displayimg.c
  src/ui_screens/screens/screen_filemanager.c
  src/ui_screens/screens/screen_settings.c
  src/ui_screens/screens/screen_clock.c
  src/ui_screens/screens/screen_bluetooth.c
  src/ui_screens/screens/screen_streetpass.c
  src/ui_screens/screens/badge_editor.c
  src/ui_screens/screens/screen_packages.c
  src/ui_screens/screens/screen_fido.c
  src/ui_screens/screens/screen_maintain.c
  src/fido/fido_store.c
  src/system/bmc_ble_ctrl.c
  src/system/streetpass.c
  src/system/badge_library.c
  src/system/boot_info.c
  src/system/boot_source.c
  src/system/factory_reset.c
  src/system/sd_format.c
  src/ui_screens/screens/screen_applist.c
  src/ui_screens/screens/screen_warning.c
  src/ui_screens/screens/screen_confirm.c
  src/ui_screens/screens/screen_usbselect.c
  src/ui_screens/ui_preview.c
  src/ui_screens/platform/ui_backend_device.c
  src/ui_screens/platform/ui_plane_device.c
  src/ui_screens/platform/ui_services_device.c

  src/overlay/overlay.c
  src/overlay/transitions.c
  src/overlay/opinfo.c
  ${EPASS_PASS_SOURCES}
  src/overlay/spine.c

  src/utils/spsc_queue.c
  src/utils/log.c
  src/utils/timer.c
  src/utils/settings.c
  src/utils/cacheassets.c
  src/utils/respath.c
  src/utils/code128.c
  src/utils/cJSON.c
  src/utils/uuid.c
  src/utils/misc.c
  src/utils/bmc.c
  src/utils/imgscale.c
)

# 纯 POSIX 子系统：IPC(unix socket + epoll) 与 posix 定时器后端。设备端与 Linux
# PC 都用；Windows PC 交叉编译时剔除（apps.c/main.c 已 #ifdef _WIN32 stub 掉调用
# 侧，timer 换 win32 后端）。见下方 add_epass_pc_target 的 if(WIN32) 分流。
set(POSIX_ONLY_SOURCES
  src/apps/ipc_server.c
  src/apps/ipc_handler.c
  src/system/usb_control.c
  src/utils/timer_backend_posix.c
)

string(TIMESTAMP COMPILE_TIME "%Y-%m-%d %H:%M:%S")

set(ASSETS_DIR ${CMAKE_SOURCE_DIR}/assets)
set(FONT_DIR   ${CMAKE_SOURCE_DIR}/font)
file(GLOB RES_PNG  CONFIGURE_DEPENDS ${ASSETS_DIR}/*.png ${ASSETS_DIR}/*.c8)
file(GLOB RES_FONT CONFIGURE_DEPENDS ${FONT_DIR}/*.otf)

# 两档共用一份 fallback；资源单独更新时也要复制，无需重新链接播放器。
function(add_fallback_assets app_720)
  set(copy_script "${CMAKE_CURRENT_BINARY_DIR}/copy_fallback_$<CONFIG>.cmake")
  set(fallback_dir "${ASSETS_DIR}/fallback")
  file(GLOB_RECURSE files RELATIVE "${fallback_dir}" CONFIGURE_DEPENDS "${fallback_dir}/*")
  set(copy_commands "")
  foreach(file IN LISTS files)
    string(APPEND copy_commands "configure_file([[${fallback_dir}/${file}]] [[$<TARGET_FILE_DIR:${app_720}>/res/fallback/${file}]] COPYONLY)\n")
  endforeach()
  file(GENERATE OUTPUT "${copy_script}" CONTENT "${copy_commands}")
  add_custom_target(copy_fallback_assets COMMAND ${CMAKE_COMMAND} -P "${copy_script}" VERBATIM)
  foreach(target IN LISTS ARGV)
    add_dependencies(${target} copy_fallback_assets)
  endforeach()
endfunction()

# ============================================================================
# 设备端可执行文件
# name: 可执行名; screen_define: 屏宏 (覆盖 config.h 的兜底默认)
# ============================================================================
function(add_epass_target name screen_define)
  add_executable(${name} ${EPASS_SOURCES} ${POSIX_ONLY_SOURCES}
    # 设备后端：libdrm atomic + cedrus V4L2 + evdev
    src/driver/drm_warpper.c
    src/driver/key_enc_evdev.c
    src/driver/input_gestures.c
    src/render/mediaplayer.c
  )
  if(EPASS_PLATFORM STREQUAL "d1s")
    target_sources(${name} PRIVATE src/render/video_d1s_buffers.c)
  else()
    target_sources(${name} PRIVATE src/ui_screens/screens/card_input.c)
  endif()
  epass_link_spine(${name})
  target_include_directories(${name} PRIVATE
    ${CMAKE_CURRENT_BINARY_DIR}/generated
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/lvgl
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/src/ui_screens
    ${CMAKE_CURRENT_SOURCE_DIR}/src/ui_screens/screens
    ${LIBDRM_INCLUDE_DIRS}
    ${PNG_INCLUDE_DIR}
    ${FREETYPE_INCLUDE_DIRS}
  )
  target_compile_definitions(${name} PRIVATE
    _DEFAULT_SOURCE
    ${screen_define}
    EPASS_PLATFORM_F1C=${EPASS_PLATFORM_F1C}
    EPASS_GIT_VERSION="${GIT_COMMIT}"
    EPASS_GIT_TAG="${GIT_TAG}"
    COMPILE_TIME="${COMPILE_TIME}"
  )
  # 用共享字体时把字体目录烘进二进制 (font_registry 走 FONT_REGISTRY_DIR 分支)
  if(EPASS_FONTS_DIR)
    target_compile_definitions(${name} PRIVATE FONT_REGISTRY_DIR="${EPASS_FONTS_DIR}")
    foreach(role body title display icon)
      pkg_get_variable(role_path epass-fonts font_${role})
      if(NOT IS_ABSOLUTE "${role_path}")
        message(FATAL_ERROR "Missing epass-fonts path for ${role}")
      endif()
      string(TOUPPER "${role}" role_upper)
      target_compile_definitions(${name} PRIVATE FONT_${role_upper}_PATH="${role_path}")
    endforeach()
  endif()
  target_compile_options(${name} PRIVATE
    -Wall -Wextra -Wno-unused-parameter
    -Wno-format-truncation
    -ffile-prefix-map=${CMAKE_SOURCE_DIR}/src/=/
    ${LIBEVDEV_CFLAGS_OTHER}
    $<$<BOOL:${APP_RELEASE}>:-DAPP_RELEASE>
  )
  target_link_libraries(${name}
    m
    dl
    pthread
    rt
    ${LIBEVDEV_LIBRARIES}
    ${LIBDRM_LIBRARIES}
    ${PNG_LIBRARIES}
    z
    ${FREETYPE_LIBRARIES}
    lvgl
    srgnvdec::srgnvdec
  )
  if(NOT EPASS_PLATFORM_F1C)
    pkg_check_modules(RADIO REQUIRED IMPORTED_TARGET "epnetwork>=3" epass-ime epass-app-common)
    target_compile_definitions(${name} PRIVATE EPASS_RADIO)
    target_sources(${name} PRIVATE src/ui/radio.c src/ui_screens/screens/screen_wifi.c)
    target_link_libraries(${name} PkgConfig::RADIO)
  endif()
  # 资源拷贝：按 config.h 的 res/ 结构落到可执行文件同级
  set(RES_OUT_DIR $<TARGET_FILE_DIR:${name}>/res)
  add_custom_command(TARGET ${name} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory ${RES_OUT_DIR}
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${RES_PNG}  ${RES_OUT_DIR}/
    COMMENT "Copying assets -> res/ next to ${name}"
    VERBATIM
  )
  # 仅无共享字体时才把字体自带进 res/fonts
  if(NOT EPASS_FONTS_FOUND)
    add_custom_command(TARGET ${name} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E make_directory ${RES_OUT_DIR}/fonts
      COMMAND ${CMAKE_COMMAND} -E copy_if_different ${RES_FONT} ${RES_OUT_DIR}/fonts/
      COMMENT "Bundling fonts -> res/fonts (dev fallback)"
      VERBATIM
    )
  endif()
endfunction()

# 仅 FetchContent 静态编时 lvgl 是可编译目标, 才能给它加编译选项;
# 系统共享库那条路 lvgl 是 INTERFACE 目标 (库已编好), 加 PRIVATE 属性会报错。
if(NOT LVGL_FOUND)
  target_compile_options(lvgl PRIVATE
    $<$<BOOL:${APP_RELEASE}>:-DAPP_RELEASE>
  )
endif()

if(NOT TARGET_PC)
  add_epass_target(app_720 USE_720_1280_SCREEN)
  set(device_targets app_720)
  if(EPASS_PLATFORM_F1C)
    add_epass_target(app_360 USE_360_640_SCREEN)
    list(APPEND device_targets app_360)
  endif()
  add_fallback_assets(${device_targets})
endif()

# ============================================================================
# PC Target —— 完整应用跑在 PC：drm_warpper 换 SDL 合成后端、视频换 ffmpeg
# 软解、按键换 SDL 键盘、字体走 fontconfig。数据目录见 config.h 的
# EPASS_PC_TARGET 块（缺省 ./pcdata）。仅 TARGET_PC=ON 时启用。
# ============================================================================
if(TARGET_PC)
  pkg_check_modules(SDL2 REQUIRED sdl2)
  pkg_check_modules(FFMPEG REQUIRED libavformat libavcodec libavutil libswscale)

  function(add_epass_pc_target name screen_define)
    add_executable(${name} ${EPASS_SOURCES}
      src/ui_screens/screens/card_input.c
      # PC 后端：SDL 合成 + ffmpeg 解码 + SDL 键盘
      src/driver/drm_warpper_sdl.c
      src/driver/key_sdl.c
      src/driver/input_gestures.c
      src/render/mediaplayer_ffmpeg.c
    )
    epass_link_spine(${name})
    # 平台相关：Windows 换 win32 定时器后端并剔除 IPC(unix socket)；Linux PC 同设备
    if(WIN32)
      target_sources(${name} PRIVATE src/utils/timer_backend_win32.c)
    else()
      target_sources(${name} PRIVATE ${POSIX_ONLY_SOURCES})
    endif()
    target_include_directories(${name} PRIVATE
      ${CMAKE_CURRENT_BINARY_DIR}/generated
      ${CMAKE_CURRENT_SOURCE_DIR}
      ${CMAKE_CURRENT_SOURCE_DIR}/lvgl
      ${CMAKE_CURRENT_SOURCE_DIR}/src
      ${CMAKE_CURRENT_SOURCE_DIR}/src/ui_screens
      ${CMAKE_CURRENT_SOURCE_DIR}/src/ui_screens/screens
      ${LIBDRM_INCLUDE_DIRS}   # drm_warpper.h 的结构体仍引 xf86drm 类型（仅头文件）
      ${PNG_INCLUDE_DIR}
      ${FREETYPE_INCLUDE_DIRS}
      ${SDL2_INCLUDE_DIRS}
      ${FFMPEG_INCLUDE_DIRS}
    )
    target_compile_definitions(${name} PRIVATE
      _DEFAULT_SOURCE
      ${screen_define}
      EPASS_PC_TARGET
      # SDL 后端自带 palette/视频路径，平台差异对它无影响；注入只为口径一致
      EPASS_PLATFORM_F1C=${EPASS_PLATFORM_F1C}
      EPASS_GIT_VERSION="${GIT_COMMIT}"
      EPASS_GIT_TAG="${GIT_TAG}"
      COMPILE_TIME="${COMPILE_TIME}"
    )
    target_compile_options(${name} PRIVATE
      -Wall -Wextra -Wno-unused-parameter
      -Wno-format-truncation
      -ffile-prefix-map=${CMAKE_SOURCE_DIR}/src/=/
      $<$<BOOL:${APP_RELEASE}>:-DAPP_RELEASE>
    )
    # pkg-config 的库目录（交叉环境是 /mingw64/lib，不在 ld 默认搜索路径）
    target_link_directories(${name} PRIVATE
      ${SDL2_LIBRARY_DIRS}
      ${FFMPEG_LIBRARY_DIRS}
      ${FREETYPE_LIBRARY_DIRS}
    )
    # lvgl(静态库) 在前，其依赖的 freetype 等在后（宿主 ld 不做隐式二级依赖解析）
    # Windows(mingw) 无 dl/rt：dlopen 不用，clock_gettime 在 libc、定时器走 win32。
    set(_pc_extra_libs m pthread)
    if(NOT WIN32)
      list(APPEND _pc_extra_libs dl rt)
    endif()
    target_link_libraries(${name}
      lvgl
      ${PNG_LIBRARIES}
      ${FREETYPE_LIBRARIES}
      ${SDL2_LIBRARIES}
      ${FFMPEG_LIBRARIES}
      ${_pc_extra_libs}
    )
    # 资源拷贝同设备；fonts 恒自带（PC 字体解析直接走 res/fonts）
    # pcdata 骨架与可执行同级（运行时 ./pcdata，见 config.h EPASS_PC_TARGET）
    set(RES_OUT_DIR $<TARGET_FILE_DIR:${name}>/res)
    set(PCDATA_OUT_DIR $<TARGET_FILE_DIR:${name}>/pcdata)
    add_custom_command(TARGET ${name} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E make_directory ${RES_OUT_DIR}
      COMMAND ${CMAKE_COMMAND} -E make_directory ${RES_OUT_DIR}/fonts
      COMMAND ${CMAKE_COMMAND} -E copy_if_different ${RES_PNG}  ${RES_OUT_DIR}/
      COMMAND ${CMAKE_COMMAND} -E copy_if_different ${RES_FONT} ${RES_OUT_DIR}/fonts/
      COMMAND ${CMAKE_COMMAND} -E make_directory ${PCDATA_OUT_DIR}/assets
      COMMAND ${CMAKE_COMMAND} -E make_directory ${PCDATA_OUT_DIR}/run/epass-operators
      COMMAND ${CMAKE_COMMAND} -E make_directory ${PCDATA_OUT_DIR}/app
      COMMAND ${CMAKE_COMMAND} -E make_directory ${PCDATA_OUT_DIR}/dispimg
      COMMENT "Copying assets -> res/ and ensuring pcdata/{assets,app,dispimg} next to ${name}"
      VERBATIM
    )
  endfunction()

  add_epass_pc_target(app_pc_720 USE_720_1280_SCREEN)
  set(pc_targets app_pc_720)
  if(EPASS_PLATFORM_F1C)
    add_epass_pc_target(app_pc_360 USE_360_640_SCREEN)
    list(APPEND pc_targets app_pc_360)
  endif()
  add_fallback_assets(${pc_targets})
  if(EPASS_ENABLE_SPINE AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    include(tests/foreground.cmake)
  endif()
  message(STATUS "PC targets enabled: ${pc_targets}")
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  include(tests/c8_bench.cmake)
endif()

if(NOT CMAKE_CROSSCOMPILING)
  enable_testing()
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(test_operator_index tests/test_index_watch.c src/prts/catalog_index.c src/utils/cJSON.c)
    target_include_directories(test_operator_index PRIVATE src)
    target_compile_options(test_operator_index PRIVATE -UNDEBUG)
    target_link_libraries(test_operator_index PRIVATE m)
    add_test(NAME operator_index COMMAND test_operator_index)
    add_executable(test_bg_handoff tests/test_bg_handoff.c)
    target_include_directories(test_bg_handoff PRIVATE src)
    target_compile_options(test_bg_handoff PRIVATE -UNDEBUG)
    add_test(NAME bg_handoff COMMAND test_bg_handoff)
    add_executable(test_apps_autostart tests/test_apps_autostart.c
      src/apps/apps_autostart.c src/utils/uuid.c src/utils/log.c)
    target_include_directories(test_apps_autostart PRIVATE src ${LIBDRM_INCLUDE_DIRS})
    target_compile_definitions(test_apps_autostart PRIVATE EPASS_PC_TARGET EPASS_PC_DATA_DIR="."
      APPS_AUTOSTART_MARKER="./autostart.boot")
    target_compile_options(test_apps_autostart PRIVATE -Wall -Wextra -Werror -UNDEBUG)
    target_link_libraries(test_apps_autostart PRIVATE pthread)
    add_test(NAME apps_autostart COMMAND test_apps_autostart)
    add_executable(test_battery_level tests/test_battery_level.c)
    target_include_directories(test_battery_level PRIVATE src)
    target_compile_definitions(test_battery_level PRIVATE EPASS_PLATFORM_F1C=0 USE_720_1280_SCREEN)
    target_compile_options(test_battery_level PRIVATE -UNDEBUG)
    add_test(NAME battery_level COMMAND test_battery_level)
    add_executable(test_usb_control tests/test_usb_control.c src/system/usb_control.c)
    target_include_directories(test_usb_control PRIVATE src)
    target_compile_definitions(test_usb_control PRIVATE USB_CONTROL_PATH="./usb-test.sock")
    target_compile_options(test_usb_control PRIVATE -Wall -Wextra -Werror -UNDEBUG)
    add_test(NAME usb_control COMMAND test_usb_control)
    set(USB_PLUGIN_TEST_SOURCES
      src/apps/apps.c src/apps/apps_sort.c src/apps/apps_cfg_parse.c src/apps/extmap.c
      src/utils/cJSON.c src/utils/misc.c src/utils/uuid.c src/utils/log.c src/utils/respath.c)
    add_executable(test_usb_plugins tests/test_usb_plugins.c ${USB_PLUGIN_TEST_SOURCES})
    target_include_directories(test_usb_plugins PRIVATE src ${LIBDRM_INCLUDE_DIRS})
    target_compile_definitions(test_usb_plugins PRIVATE EPASS_PC_TARGET EPASS_PC_DATA_DIR="."
      EPASS_PLATFORM_F1C=0 APP_RELEASE USE_720_1280_SCREEN APPSTART_PATH="./appstart")
    target_compile_options(test_usb_plugins PRIVATE -UNDEBUG -ffunction-sections -fdata-sections)
    target_link_options(test_usb_plugins PRIVATE -Wl,--gc-sections)
    target_link_libraries(test_usb_plugins PRIVATE m pthread)
    add_test(NAME usb_plugins COMMAND test_usb_plugins)
    add_executable(test_streetpass tests/test_streetpass.c src/system/streetpass.c src/system/badge_library.c
      src/ui_screens/screens/card_input.c src/ui_screens/screens/badge_editor.c src/utils/cJSON.c)
    target_include_directories(test_streetpass PRIVATE src)
    target_compile_definitions(test_streetpass PRIVATE EPASS_PC_TARGET STREETPASS_TEST SP_STORE_DIR="./streetpass_test")
    target_compile_options(test_streetpass PRIVATE -UNDEBUG)
    target_link_libraries(test_streetpass PRIVATE ZLIB::ZLIB m)
    add_test(NAME streetpass COMMAND test_streetpass)
    if(TARGET_PC)
      add_executable(test_displayimg tests/test_displayimg.c
        src/ui_screens/platform/ui_backend_device.c src/ui_screens/platform/ui_services_device.c
        src/utils/misc.c src/utils/log.c)
      target_include_directories(test_displayimg PRIVATE "$<TARGET_PROPERTY:app_pc_720,INCLUDE_DIRECTORIES>")
      target_compile_definitions(test_displayimg PRIVATE "$<TARGET_PROPERTY:app_pc_720,COMPILE_DEFINITIONS>"
        EPASS_PC_DATA_DIR=".")
      target_compile_options(test_displayimg PRIVATE -UNDEBUG -ffunction-sections -fdata-sections)
      target_link_options(test_displayimg PRIVATE -Wl,--gc-sections,--wrap=realloc,--wrap=strdup,--wrap=readdir,--wrap=stat)
      target_link_libraries(test_displayimg PRIVATE lvgl m)
      add_test(NAME displayimg COMMAND test_displayimg)
      add_executable(test_usbselect tests/test_usbselect.c src/ui/uix_session.c ${USB_PLUGIN_TEST_SOURCES}
        src/ui_screens/screens/screen_usbselect.c src/ui_screens/screens/screen_common.c
        src/ui_screens/styles.c src/ui_screens/handoff.c src/ui/ui_theme.c
        src/ui/font_registry.c)
      target_include_directories(test_usbselect PRIVATE src src/ui_screens src/ui_screens/screens
        ${FREETYPE_INCLUDE_DIRS} ${LIBDRM_INCLUDE_DIRS})
      target_compile_definitions(test_usbselect PRIVATE EPASS_PC_TARGET APP_RELEASE
        USE_720_1280_SCREEN EPASS_PLATFORM_F1C=0 _DEFAULT_SOURCE APP_BMC_HCI_PATH="/dev/null")
      target_compile_options(test_usbselect PRIVATE -UNDEBUG -ffunction-sections -fdata-sections)
      target_link_options(test_usbselect PRIVATE -Wl,--gc-sections -Wl,--wrap=get_mono_us)
      target_link_libraries(test_usbselect PRIVATE lvgl ${PNG_LIBRARIES} ${FREETYPE_LIBRARIES} ZLIB::ZLIB m pthread)
      add_dependencies(test_usbselect app_pc_720)
      add_test(NAME usbselect COMMAND test_usbselect)
      add_executable(test_streetpass_notice tests/test_streetpass_notice.c
        src/system/streetpass.c src/system/badge_library.c src/ui_screens/screens/screen_streetpass.c
        src/ui_screens/screens/card_input.c src/ui_screens/screens/badge_editor.c
        src/ui_screens/screens/screen_common.c src/ui_screens/styles.c src/ui_screens/handoff.c
        src/ui/ui_theme.c src/ui/font_registry.c src/utils/respath.c src/utils/log.c src/utils/cJSON.c)
      target_include_directories(test_streetpass_notice PRIVATE src src/ui_screens src/ui_screens/screens
        ${FREETYPE_INCLUDE_DIRS})
      target_compile_definitions(test_streetpass_notice PRIVATE EPASS_PC_TARGET APP_RELEASE
        USE_720_1280_SCREEN SP_STORE_DIR="./notice_test" _DEFAULT_SOURCE)
      target_compile_options(test_streetpass_notice PRIVATE -UNDEBUG)
      target_link_libraries(test_streetpass_notice PRIVATE lvgl ${PNG_LIBRARIES} ${FREETYPE_LIBRARIES} ZLIB::ZLIB m)
      add_dependencies(test_streetpass_notice app_pc_720)
      add_test(NAME streetpass_notice COMMAND test_streetpass_notice)
    endif()
  endif()
  if(NOT TARGET_PC AND EPASS_PLATFORM STREQUAL "d1s")
    add_executable(test_d1s_buffers tests/test_d1s_buffers.c
      src/render/video_d1s_buffers.c src/render/video_memory_budget.c)
    target_include_directories(test_d1s_buffers PRIVATE src)
    target_compile_definitions(test_d1s_buffers PRIVATE EPASS_PLATFORM_F1C=0)
    target_compile_options(test_d1s_buffers PRIVATE -UNDEBUG)
    target_link_libraries(test_d1s_buffers PRIVATE srgnvdec::srgnvdec)
    add_test(NAME video_d1s_buffers COMMAND test_d1s_buffers)
  endif()
  add_executable(test_fido_store tests/test_fido_store.c src/fido/fido_store.c)
  target_include_directories(test_fido_store PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  target_compile_options(test_fido_store PRIVATE
    -Wall -Wextra -Wpedantic -Werror -UNDEBUG)
  add_test(NAME fido_store COMMAND test_fido_store)
  add_executable(test_maintain
    tests/test_maintain.c
    src/system/boot_source.c
    src/system/factory_reset.c
    src/system/sd_format.c)
  target_include_directories(test_maintain PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  target_compile_definitions(test_maintain PRIVATE EPASS_PLATFORM_F1C=0)
  target_compile_options(test_maintain PRIVATE
    -Wall -Wextra -Wpedantic -Werror -UNDEBUG)
  add_test(NAME maintain COMMAND test_maintain)
  add_executable(test_apps_sort
    tests/test_apps_sort.c
    src/apps/apps_sort.c
    src/apps/extmap.c
    src/utils/uuid.c
    src/utils/log.c)
  target_include_directories(test_apps_sort PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${LIBDRM_INCLUDE_DIRS})
  target_compile_definitions(test_apps_sort PRIVATE EPASS_PC_TARGET EPASS_PC_DATA_DIR=".")
  target_compile_options(test_apps_sort PRIVATE
    -Wall -Wextra -Wno-unused-parameter -UNDEBUG)
  add_test(NAME apps_sort COMMAND test_apps_sort)
endif()

# ============================================================================
# 安装规则 (可选)：bin/app_* 与 bin/res/ 同级，保持运行时相对结构
# ============================================================================
if(NOT TARGET_PC)
  install(TARGETS ${device_targets} DESTINATION bin)
  install(DIRECTORY ${ASSETS_DIR}/ DESTINATION bin/res
          FILES_MATCHING PATTERN "*.png" PATTERN "*.c8")
  if(NOT EPASS_FONTS_FOUND)
    install(FILES ${RES_FONT} DESTINATION bin/res/fonts)
  endif()
  install(DIRECTORY ${ASSETS_DIR}/fallback DESTINATION bin/res)
endif()
