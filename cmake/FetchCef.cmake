include("${CMAKE_CURRENT_LIST_DIR}/FetchCefDownload.cmake")

# CEF's find module rewrites CMAKE_CXX_FLAGS. Keep the wrapper in its own scope.
function(vcam_configure_cef)
  if(VCAM_CEF_ROOT)
    get_filename_component(CEF_ROOT "${VCAM_CEF_ROOT}" ABSOLUTE)
  else()
    set(VCAM_CEF_URL "https://cef-builds.spotifycdn.com/cef_binary_156.0.34+g69a489b+chromium-156.0.8078.129_windows64_minimal.tar.xz")
    set(VCAM_CEF_SHA1 "e349d652bb2762df551f9b67535475ec89947841")
    vcam_ensure_cef_archive("${VCAM_CEF_URL}" "${VCAM_CEF_SHA1}" "${FETCHCONTENT_BASE_DIR}" "cef_minimal.tar.xz")
    FetchContent_Declare(vcam_cef
      URL "${VCAM_CEF_URL}"
      URL_HASH "SHA1=${VCAM_CEF_SHA1}"
      DOWNLOAD_DIR "${FETCHCONTENT_BASE_DIR}"
      DOWNLOAD_NAME cef_minimal.tar.xz
      DOWNLOAD_EXTRACT_TIMESTAMP TRUE
      SOURCE_SUBDIR unused-cef-examples)
    FetchContent_MakeAvailable(vcam_cef)
    set(CEF_ROOT "${vcam_cef_SOURCE_DIR}")
    message(STATUS "CEF runtime ready: ${CEF_ROOT}")
  endif()
  # The Windows packager reads the notices from the dependencies used by this build.
  configure_file("${CMAKE_CURRENT_LIST_DIR}/release-licenses.txt.in"
    "${CMAKE_BINARY_DIR}/release-licenses.txt" @ONLY)
  set(USE_SANDBOX OFF)
  set(USE_ATL OFF)
  set(CEF_RUNTIME_LIBRARY_FLAG "/MD" CACHE INTERNAL "CRT used only by the CEF wrapper" FORCE)
  list(PREPEND CMAKE_MODULE_PATH "${CEF_ROOT}/cmake")
  find_package(CEF REQUIRED)
  add_subdirectory("${CEF_LIBCEF_DLL_WRAPPER_PATH}" "${CMAKE_BINARY_DIR}/cef-wrapper" EXCLUDE_FROM_ALL)
  set_target_properties(libcef_dll_wrapper PROPERTIES
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
  add_library(vcam_cef INTERFACE)
  target_include_directories(vcam_cef SYSTEM INTERFACE "${CEF_ROOT}")
  target_link_libraries(vcam_cef INTERFACE libcef_dll_wrapper "${CEF_ROOT}/Release/libcef.lib" ${CEF_STANDARD_LIBS})
  target_compile_definitions(vcam_cef INTERFACE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
  target_link_options(vcam_cef INTERFACE /STACK:0x800000 /DELAYLOAD:libcef.dll)

  # One copy shared by helper, gateway and CEF smoke test. Track every output so
  # deleting an individual locale or DLL also repairs the runtime on rebuild.
  file(GLOB binaries "${CEF_ROOT}/Release/*.dll" "${CEF_ROOT}/Release/*.bin" "${CEF_ROOT}/Release/*.json")
  file(GLOB_RECURSE resources LIST_DIRECTORIES false "${CEF_ROOT}/Resources/*")
  set(staged)
  foreach(src IN LISTS binaries resources)
    if(src IN_LIST binaries)
      get_filename_component(rel "${src}" NAME)
    else()
      file(RELATIVE_PATH rel "${CEF_ROOT}/Resources" "${src}")
    endif()
    set(dst "${CMAKE_BINARY_DIR}/gateway/${rel}")
    get_filename_component(dir "${dst}" DIRECTORY)
    add_custom_command(OUTPUT "${dst}"
      COMMAND ${CMAKE_COMMAND} -E make_directory "${dir}"
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${src}" "${dst}"
      DEPENDS "${src}" VERBATIM)
    list(APPEND staged "${dst}")
  endforeach()
  add_custom_target(vcam_cef_runtime DEPENDS ${staged})
endfunction()
vcam_configure_cef()
