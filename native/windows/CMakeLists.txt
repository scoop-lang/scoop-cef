cmake_minimum_required(VERSION 3.21)
project(scoop_cef_windows LANGUAGES C CXX)

list(APPEND CMAKE_MODULE_PATH "${CEF_ROOT}/cmake")
find_package(CEF REQUIRED)
if(SC_CEF_DEFERRED)
  # With bootstrap enabled CEF defaults to the last stable API. Both the
  # regenerated wrapper and the bridge need the experimental version instead.
  list(FILTER CEF_COMPILER_DEFINES EXCLUDE REGEX "^CEF_API_VERSION=")
endif()
add_subdirectory("${CEF_LIBCEF_DLL_WRAPPER_PATH}" libcef_dll_wrapper)

# CEF lists every optional OS import, including DLLs this app never references.
add_link_options(/IGNORE:4199)

# Export only the bridge ABI and the bootstrap's explicitly exported function.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ../cef_bridge.h)
file(READ ../cef_bridge.h API)
string(REGEX MATCHALL "sc_[a-z_0-9]+\\(" FUNCTIONS "${API}")
string(REPLACE "(" "" FUNCTIONS "${FUNCTIONS}")
list(JOIN FUNCTIONS "\n" EXPORTS)
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/scoop_cef.def"
     CONTENT "EXPORTS\n${EXPORTS}\n")

add_library(scoop_cef SHARED ../page.cpp ../input.cpp ../context_menu.cpp
  ../runtime.cpp ../surface.cpp
  platform.cpp surface.cpp "${CMAKE_CURRENT_BINARY_DIR}/scoop_cef.def")
SET_LIBRARY_TARGET_PROPERTIES(scoop_cef)
target_include_directories(scoop_cef PRIVATE ..)
target_link_libraries(scoop_cef PRIVATE libcef_dll_wrapper
  "${CEF_ROOT}/Release/libcef.lib" ${CEF_STANDARD_LIBS} d3d12 dxgi user32)
if(SC_CEF_DEFERRED)
  target_compile_definitions(scoop_cef PRIVATE SC_CEF_DEFERRED)
endif()

add_library(cef_host SHARED helper.cc)
SET_LIBRARY_TARGET_PROPERTIES(cef_host)
target_include_directories(cef_host PRIVATE "${SCOOP_INCLUDE}")
target_link_libraries(cef_host PRIVATE scoop_cef ${CEF_STANDARD_LIBS} shell32)

option(SC_CEF_FRAME_TEST "Build the synthetic producer from the workspace tests" OFF)
if(SC_CEF_DEFERRED AND SC_CEF_FRAME_TEST)
  file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/cef_frame_test.def"
       CONTENT "EXPORTS\ntest_setup\ntest_block\ntest_take\ntest_progress\nsc_frame_visible\nsc_frame_release\n")
  add_library(cef_frame_test SHARED EXCLUDE_FROM_ALL ../surface.cpp surface.cpp
    ../../tests/deferred/platform/windows/producer.cpp
    "${CMAKE_CURRENT_BINARY_DIR}/cef_frame_test.def")
  SET_LIBRARY_TARGET_PROPERTIES(cef_frame_test)
  target_include_directories(cef_frame_test PRIVATE ..)
  target_compile_definitions(cef_frame_test PRIVATE SC_CEF_DEFERRED)
  target_link_libraries(cef_frame_test PRIVATE ${CEF_STANDARD_LIBS} d3d11 d3d12 dxgi)
endif()
