add_executable(bench_c8 EXCLUDE_FROM_ALL tests/bench_c8.c src/render/ui_palette.c)
target_include_directories(bench_c8 PRIVATE src ${FREETYPE_INCLUDE_DIRS})
target_link_libraries(bench_c8 PRIVATE lvgl ${PNG_LIBRARIES} ${FREETYPE_LIBRARIES} ZLIB::ZLIB m)

set(menu_bench_targets bench_menu)
if(TARGET_PC)
  list(APPEND menu_bench_targets capture_menu_c8 test_menu_rows_360 test_menu_rows_720)
endif()

foreach(width 360 720)
  set(target test_catalog_${width})
  add_executable(${target} EXCLUDE_FROM_ALL tests/test_catalog.c
    src/ui_screens/screens/screen_applist.c src/ui_screens/screens/screen_oplist.c
    src/ui_screens/screens/screen_common.c src/ui_screens/styles.c src/ui_screens/handoff.c
    src/ui/ui_theme.c src/ui/font_registry.c src/render/ui_palette.c src/utils/respath.c src/utils/log.c)
  if(width EQUAL 360)
    set(screen USE_360_640_SCREEN)
  else()
    set(screen USE_720_1280_SCREEN)
  endif()
  target_compile_definitions(${target} PRIVATE _DEFAULT_SOURCE APP_RELEASE ${screen})
  target_compile_options(${target} PRIVATE -UNDEBUG)
  target_include_directories(${target} PRIVATE src src/ui_screens src/ui_screens/screens
    ${FREETYPE_INCLUDE_DIRS})
  target_link_libraries(${target} PRIVATE lvgl ${PNG_LIBRARIES} ${FREETYPE_LIBRARIES} m)
  if(TARGET app_pc_${width})
    add_dependencies(${target} app_pc_${width})
  elseif(TARGET_PC)
    add_dependencies(${target} app_pc_720)
  elseif(EPASS_FONTS_DIR)
    target_compile_definitions(${target} PRIVATE FONT_REGISTRY_DIR="${EPASS_FONTS_DIR}")
  endif()
endforeach()
if(TARGET_PC)
  add_custom_target(check_catalog
    COMMAND $<TARGET_FILE:test_catalog_360>
    COMMAND $<TARGET_FILE:test_catalog_720>
    DEPENDS test_catalog_360 test_catalog_720 VERBATIM USES_TERMINAL)
endif()
foreach(target IN LISTS menu_bench_targets)
  if(target MATCHES "^test_menu_rows_")
    set(main_source tests/test_menu_rows.c)
  else()
    set(main_source tests/bench_menu.c)
  endif()
  add_executable(${target} EXCLUDE_FROM_ALL ${main_source}
    src/render/ui_palette.c src/ui/font_registry.c src/ui/ui_theme.c
    src/ui_screens/handoff.c src/ui_screens/styles.c src/ui_screens/row_cache.c
    src/ui_screens/screens/screen_common.c src/ui_screens/screens/screen_mainmenu.c
    src/utils/log.c src/utils/respath.c)
  if(target STREQUAL "test_menu_rows_360")
    set(screen USE_360_640_SCREEN)
  else()
    set(screen USE_720_1280_SCREEN)
    target_compile_definitions(${target} PRIVATE EPASS_PLATFORM_F1C=${EPASS_PLATFORM_F1C})
  endif()
  target_compile_definitions(${target} PRIVATE _DEFAULT_SOURCE ${screen} APP_RELEASE)
  target_include_directories(${target} PRIVATE src src/ui_screens src/ui_screens/screens
    ${FREETYPE_INCLUDE_DIRS})
  target_link_libraries(${target} PRIVATE lvgl ${PNG_LIBRARIES} ${FREETYPE_LIBRARIES} ZLIB::ZLIB m)
  if(TARGET_PC)
    add_dependencies(${target} app_pc_720)
  else()
    add_dependencies(${target} app_720)
    if(EPASS_FONTS_DIR)
      target_compile_definitions(${target} PRIVATE FONT_REGISTRY_DIR="${EPASS_FONTS_DIR}")
    endif()
  endif()
endforeach()
if(TARGET_PC)
  target_sources(capture_menu_c8 PRIVATE tests/c8_capture.c)
  target_link_options(capture_menu_c8 PRIVATE -Wl,--wrap=lv_display_set_flush_cb,--wrap=lv_refr_now)
  foreach(target test_menu_rows_360 test_menu_rows_720)
    target_link_options(${target} PRIVATE -Wl,--wrap=malloc)
  endforeach()
  add_custom_target(check_menu_rows
    COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/tests/compare_menu_rows.py"
            $<TARGET_FILE:test_menu_rows_360> $<TARGET_FILE:test_menu_rows_720>
    DEPENDS test_menu_rows_360 test_menu_rows_720 VERBATIM USES_TERMINAL)
endif()
