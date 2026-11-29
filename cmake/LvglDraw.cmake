# Patch private copies so an external LVGL checkout can be shared by other builds.
function(epass_patch_lvgl_draw)
  find_program(EPASS_PATCH_EXECUTABLE patch REQUIRED)
  set(patch_file "${CMAKE_CURRENT_SOURCE_DIR}/cmake/lvgl-sw-thread-mode.patch")
  set(work "${CMAKE_CURRENT_BINARY_DIR}/_epass_lvgl/patch")
  set(inc "${CMAKE_CURRENT_BINARY_DIR}/_epass_lvgl/patched")
  set(sw "src/draw/sw")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${patch_file}")

  foreach(ext c h)
    configure_file("${lvgl_SOURCE_DIR}/${sw}/lv_draw_sw.${ext}"
                   "${work}/${sw}/lv_draw_sw.${ext}" COPYONLY)
  endforeach()
  execute_process(COMMAND "${EPASS_PATCH_EXECUTABLE}" -f -s -F 0 -p1 --dry-run -i "${patch_file}"
                  WORKING_DIRECTORY "${work}" RESULT_VARIABLE apply ERROR_QUIET OUTPUT_QUIET)
  if(apply EQUAL 0)
    execute_process(COMMAND "${EPASS_PATCH_EXECUTABLE}" -f -s -F 0 -p1 -i "${patch_file}"
                    WORKING_DIRECTORY "${work}" RESULT_VARIABLE result)
  else()
    execute_process(COMMAND "${EPASS_PATCH_EXECUTABLE}" -f -s -F 0 -p1 -R --dry-run -i "${patch_file}"
                    WORKING_DIRECTORY "${work}" RESULT_VARIABLE result)
  endif()
  if(NOT result EQUAL 0)
    message(FATAL_ERROR "Cannot apply ${patch_file} to ${lvgl_SOURCE_DIR}")
  endif()

  foreach(ext c h)
    configure_file("${work}/${sw}/lv_draw_sw.${ext}"
                   "${inc}/lvgl/${sw}/lv_draw_sw.${ext}" COPYONLY)
  endforeach()
  # This header includes lv_draw_sw.h relative to itself.
  configure_file("${lvgl_SOURCE_DIR}/${sw}/lv_draw_sw_private.h"
                 "${inc}/lvgl/${sw}/lv_draw_sw_private.h" COPYONLY)

  get_filename_component(dirname "${lvgl_SOURCE_DIR}" NAME)
  get_filename_component(prefix "${lvgl_SOURCE_DIR}" DIRECTORY)
  if(NOT dirname STREQUAL "lvgl")
    # ePass uses <lvgl/...> also when FETCHCONTENT_SOURCE_DIR_LVGL has a different name.
    set(prefix "${CMAKE_CURRENT_BINARY_DIR}/_epass_lvgl/upstream")
    file(MAKE_DIRECTORY "${prefix}")
    file(CREATE_LINK "${lvgl_SOURCE_DIR}" "${prefix}/lvgl" SYMBOLIC RESULT link_error)
    if(link_error)
      # Keep the fallback independent of any pre-existing symlink in upstream/.
      set(prefix "${CMAKE_CURRENT_BINARY_DIR}/_epass_lvgl/headers")
      file(GLOB root_headers CONFIGURE_DEPENDS RELATIVE "${lvgl_SOURCE_DIR}" "${lvgl_SOURCE_DIR}/*.h")
      file(GLOB_RECURSE headers CONFIGURE_DEPENDS RELATIVE "${lvgl_SOURCE_DIR}"
           "${lvgl_SOURCE_DIR}/src/*.h" "${lvgl_SOURCE_DIR}/src/*.hpp" "${lvgl_SOURCE_DIR}/src/*.inc")
      foreach(header IN LISTS root_headers headers)
        configure_file("${lvgl_SOURCE_DIR}/${header}" "${prefix}/lvgl/${header}" COPYONLY)
      endforeach()
    endif()
  endif()
  get_target_property(sources lvgl SOURCES)
  list(REMOVE_ITEM sources "${lvgl_SOURCE_DIR}/${sw}/lv_draw_sw.c")
  list(APPEND sources "${inc}/lvgl/${sw}/lv_draw_sw.c")
  set_property(TARGET lvgl PROPERTY SOURCES "${sources}")
  target_include_directories(lvgl BEFORE PUBLIC "${inc}" "${inc}/lvgl" "${prefix}" "${lvgl_SOURCE_DIR}/${sw}")
endfunction()
