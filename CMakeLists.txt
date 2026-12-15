cmake_minimum_required(VERSION 3.20)
project(StrikerNote VERSION 0.12.1 LANGUAGES CXX RC)

include(FetchContent)
if(POLICY CMP0135)
  cmake_policy(SET CMP0135 NEW)
endif()
FetchContent_Declare(scite
  URL https://www.scintilla.org/scite570.zip
  URL_HASH SHA256=ada5f87a6721b51f162709b339a8d15e11a566e14a6ee80ab7eafbba5a0dbd88)
FetchContent_MakeAvailable(scite)
set(lexilla_dir "${scite_SOURCE_DIR}/lexilla")
file(GLOB lexilla_sources "${lexilla_dir}/lexers/Lex*.cxx" "${lexilla_dir}/lexlib/*.cxx")
add_library(StrikerLexilla STATIC "${lexilla_dir}/src/Lexilla.cxx" ${lexilla_sources})
target_compile_features(StrikerLexilla PRIVATE cxx_std_20)
target_include_directories(StrikerLexilla PUBLIC "${lexilla_dir}/include"
  "${scite_SOURCE_DIR}/scintilla/include" PRIVATE "${lexilla_dir}/lexlib")
target_compile_definitions(StrikerLexilla PRIVATE NOMINMAX _CRT_SECURE_NO_WARNINGS)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
file(GLOB scite_properties "${scite_SOURCE_DIR}/scite/src/*.properties")
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/lexer_catalog.h"
  COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/lexer_catalog.py"
    "${scite_SOURCE_DIR}/scite/src" "${lexilla_dir}/include/SciLexer.h"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/lexer_catalog.h"
  DEPENDS tools/lexer_catalog.py "${lexilla_dir}/include/SciLexer.h" ${scite_properties}
  VERBATIM)

configure_file(src/version.h.in generated/version.h @ONLY)
configure_file(src/striker.manifest.in generated/striker.manifest @ONLY)

add_executable(StrikerNote WIN32 src/main.cpp src/preview.cpp src/blocks.cpp
  src/navigation.cpp src/editor_view.cpp src/editor_preview.cpp src/tabs.cpp src/ui.cpp src/vault_links.cpp
  src/note_io.cpp src/vault_search.cpp src/search_panel.cpp src/updater.cpp src/vault_tree_view.cpp
  src/code_syntax.cpp src/lexilla_syntax.cpp src/windows.rc
  "${CMAKE_CURRENT_BINARY_DIR}/generated/lexer_catalog.h")
set_source_files_properties(src/windows.rc PROPERTIES
  OBJECT_DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/generated/striker.manifest;${CMAKE_CURRENT_SOURCE_DIR}/src/striker.ico")
target_compile_features(StrikerNote PRIVATE cxx_std_20)
target_compile_definitions(StrikerNote PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
target_include_directories(StrikerNote PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_link_libraries(StrikerNote PRIVATE StrikerLexilla comctl32 ole32 shell32 uuid gdi32 advapi32 uxtheme imm32 d2d1 dwrite dwmapi winhttp bcrypt)
if(MSVC)
  set_property(TARGET StrikerNote StrikerLexilla PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  target_compile_options(StrikerLexilla PRIVATE /utf-8)
  target_compile_options(StrikerNote PRIVATE /W4 /EHsc /utf-8)
  target_link_options(StrikerNote PRIVATE /MANIFEST:NO)
else()
  target_compile_options(StrikerNote PRIVATE -Wall -Wextra -Wpedantic)
  target_link_options(StrikerNote PRIVATE -municode -static)
endif()
