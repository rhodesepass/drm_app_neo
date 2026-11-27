include(FetchContent)
if(POLICY CMP0135)
  cmake_policy(SET CMP0135 NEW)
endif()
FetchContent_Declare(spine38
  URL https://codeload.github.com/EsotericSoftware/spine-runtimes/tar.gz/8b4844bd4b193ba9e54487ed397a777993cbad56
  SOURCE_SUBDIR spine-c-unused)
FetchContent_MakeAvailable(spine38)
file(GLOB SPINE38_SOURCES CONFIGURE_DEPENDS "${spine38_SOURCE_DIR}/spine-c/spine-c/src/spine/*.c")
add_library(epass_spine_runtime STATIC ${SPINE38_SOURCES})
target_include_directories(epass_spine_runtime PUBLIC "${spine38_SOURCE_DIR}/spine-c/spine-c/include")
target_link_libraries(epass_spine_runtime PUBLIC m)
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
  # 3.8 的二进制读取器通过有符号左移拼接浮点位模式；仅屏蔽第三方此项 UBSan。
  target_compile_options(epass_spine_runtime PRIVATE -fno-sanitize=shift)
endif()
find_package(ZLIB REQUIRED)
add_library(epass_spine STATIC "${CMAKE_CURRENT_LIST_DIR}/../src/spine/spine_c8.c"
  "${CMAKE_CURRENT_LIST_DIR}/../src/spine/spine_playback.c"
  "${CMAKE_CURRENT_LIST_DIR}/../src/spine/spine_raster.c")
target_include_directories(epass_spine PUBLIC "${CMAKE_CURRENT_LIST_DIR}/../src")
target_link_libraries(epass_spine PUBLIC epass_spine_runtime ZLIB::ZLIB)
target_compile_options(epass_spine PRIVATE -Wall -Wextra)
option(EPASS_SPINE_RVV "Build the C906 XTheadVector span kernel" OFF)
if(EPASS_SPINE_RVV)
  if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "riscv64")
    message(FATAL_ERROR "EPASS_SPINE_RVV requires the RISC-V 64-bit toolchain")
  endif()
  target_sources(epass_spine PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../src/spine/spine_span_rvv.c")
  set_source_files_properties("${CMAKE_CURRENT_LIST_DIR}/../src/spine/spine_span_rvv.c"
    PROPERTIES COMPILE_OPTIONS "-march=rv64gc_xtheadvector;-mabi=lp64d;-fno-tree-vectorize")
  target_compile_definitions(epass_spine PRIVATE EPASS_SPINE_USE_RVV=1)
endif()
