add_executable(test_foreground EXCLUDE_FROM_ALL
  tests/test_foreground.c
  src/overlay/overlay.c src/overlay/transitions.c src/overlay/opinfo.c ${EPASS_PASS_SOURCES} src/overlay/spine.c
  src/render/layer_animation.c src/render/c8pal.c src/render/fbdraw.c
  src/utils/timer.c src/utils/timer_backend_posix.c src/utils/log.c src/utils/misc.c
  src/utils/cJSON.c src/utils/cacheassets.c src/utils/code128.c src/utils/imgscale.c
  src/utils/respath.c src/ui/font_registry.c)
target_compile_definitions(test_foreground PRIVATE _DEFAULT_SOURCE EPASS_PC_TARGET
  EPASS_ENABLE_SPINE=1 USE_360_640_SCREEN APP_RELEASE)
target_compile_options(test_foreground PRIVATE -UNDEBUG)
target_include_directories(test_foreground PRIVATE ${LIBDRM_INCLUDE_DIRS} ${FREETYPE_INCLUDE_DIRS})
target_link_libraries(test_foreground PRIVATE epass_spine lvgl ${PNG_LIBRARIES} ${FREETYPE_LIBRARIES} m pthread rt)

add_executable(test_touch_feedback EXCLUDE_FROM_ALL
  tests/test_touch_feedback.c src/ui_screens/screen_manager.c src/utils/log.c)
target_compile_definitions(test_touch_feedback PRIVATE USE_360_640_SCREEN APP_RELEASE)
target_compile_options(test_touch_feedback PRIVATE -UNDEBUG)
target_include_directories(test_touch_feedback PRIVATE src)
target_link_libraries(test_touch_feedback PRIVATE lvgl ${PNG_LIBRARIES} ${FREETYPE_LIBRARIES} m)

add_executable(test_ui_palette EXCLUDE_FROM_ALL tests/test_ui_palette.c src/render/ui_palette.c)
target_compile_options(test_ui_palette PRIVATE -UNDEBUG)
target_include_directories(test_ui_palette PRIVATE src)
target_link_libraries(test_ui_palette PRIVATE lvgl ${PNG_LIBRARIES} ${FREETYPE_LIBRARIES} m)

function(add_opinfo_scan_test name screen)
  add_executable(${name} EXCLUDE_FROM_ALL tests/test_opinfo_scan.c tests/test_pass_config.c
    ${EPASS_PASS_SOURCES} src/utils/cJSON.c src/utils/uuid.c src/utils/respath.c
    src/render/c8pal.c src/render/fbdraw.c src/utils/cacheassets.c src/utils/code128.c
    src/utils/log.c src/utils/misc.c src/ui/font_registry.c)
  target_compile_definitions(${name} PRIVATE APP_RELEASE EPASS_PC_TARGET ${screen}
    FONT_REGISTRY_DIR="${FONT_DIR}" ASSET_DIR="${ASSETS_DIR}")
  target_compile_options(${name} PRIVATE -UNDEBUG -ffunction-sections -fdata-sections)
  target_link_options(${name} PRIVATE -Wl,--gc-sections)
  target_include_directories(${name} PRIVATE ${LIBDRM_INCLUDE_DIRS} ${FREETYPE_INCLUDE_DIRS} ${CMAKE_BINARY_DIR}/generated)
  target_link_libraries(${name} PRIVATE lvgl ${PNG_LIBRARIES} ${FREETYPE_LIBRARIES} m)
endfunction()

add_opinfo_scan_test(test_opinfo_360 USE_360_640_SCREEN)
add_opinfo_scan_test(test_opinfo_720 USE_720_1280_SCREEN)

add_custom_target(check_foreground
  COMMAND $<TARGET_FILE:test_opinfo_360>
  COMMAND $<TARGET_FILE:test_opinfo_720>
  COMMAND $<TARGET_FILE:test_ui_palette>
  COMMAND $<TARGET_FILE:test_touch_feedback>
  COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_foreground.py"
          "$<TARGET_FILE:test_foreground>" "${spine38_SOURCE_DIR}/examples/vine/export"
  DEPENDS test_ui_palette test_touch_feedback test_foreground test_opinfo_360 test_opinfo_720
  VERBATIM USES_TERMINAL)
