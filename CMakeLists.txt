cmake_minimum_required(VERSION 3.20)
project(StrikerNote VERSION 1.3.2 LANGUAGES CXX RC)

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

# Pinned native x64 helper. Only used for local, offline Mermaid rendering.
FetchContent_Declare(mmdr
  URL https://github.com/1jehuang/mermaid-rs-renderer/releases/download/v0.3.1/mmdr-x86_64-pc-windows-msvc.zip
  URL_HASH SHA256=11df20c6a2b22c6dad95a8f0176c5530d4dc9de36ef289653ee9fea13027b14c)
FetchContent_MakeAvailable(mmdr)
function(bundle_mermaid target)
  add_custom_command(TARGET ${target} POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${mmdr_SOURCE_DIR}/mmdr.exe"
      "$<TARGET_FILE_DIR:${target}>/mmdr.exe" VERBATIM)
endfunction()

configure_file(src/version.h.in generated/version.h @ONLY)
configure_file(src/striker.manifest.in generated/striker.manifest @ONLY)

add_library(StrikerCore STATIC core/flowchart.cpp src/text_buffer.cpp src/preview.cpp src/blocks.cpp src/table_edit.cpp src/note_io.cpp src/document_session.cpp src/vault_paths.cpp
  src/sidebar_layout.cpp src/vault_catalog.cpp src/vault_links.cpp src/link_edit.cpp src/metadata.cpp src/embeds.cpp src/code_syntax.cpp src/lexilla_syntax.cpp
  "${CMAKE_CURRENT_BINARY_DIR}/generated/lexer_catalog.h")
target_compile_features(StrikerCore PUBLIC cxx_std_20)
target_compile_definitions(StrikerCore PUBLIC UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
target_include_directories(StrikerCore PUBLIC src "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_link_libraries(StrikerCore PRIVATE StrikerLexilla ole32)

add_executable(StrikerNote WIN32 src/main.cpp src/explorer.cpp src/workspace.cpp src/navigation.cpp src/editor_view.cpp
  src/editor_images.cpp src/mermaid.cpp src/flow_drawing.cpp src/attachments.cpp src/vector_images.cpp src/graphic.cpp src/editor_preview.cpp src/tabs.cpp src/dialog.cpp src/menu.cpp src/ui.cpp src/vault_search.cpp src/search_store.cpp
  src/search_panel.cpp src/glass_panel.cpp src/updater.cpp src/vault_tree.cpp src/glass.cpp src/appearance.cpp src/sidebar_drag.cpp src/sidebar_view.cpp src/panel_list.cpp src/windows.rc)
bundle_mermaid(StrikerNote)
set_source_files_properties(src/windows.rc PROPERTIES
  OBJECT_DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/generated/striker.manifest;${CMAKE_CURRENT_SOURCE_DIR}/src/striker.ico")
target_link_libraries(StrikerNote PRIVATE StrikerCore comctl32 ole32 shell32 uuid gdi32 advapi32 uxtheme imm32 windowscodecs d2d1 dwrite d3d11 shlwapi $<$<BOOL:${MSVC}>:windowsapp> msimg32 dwmapi winhttp bcrypt)
if(MSVC)
  set_property(TARGET StrikerNote StrikerCore StrikerLexilla PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  target_compile_options(StrikerLexilla PRIVATE /utf-8)
  target_compile_options(StrikerCore PRIVATE /W4 /EHsc /utf-8)
  target_compile_options(StrikerNote PRIVATE /W4 /EHsc /utf-8)
  target_link_options(StrikerNote PRIVATE /MANIFEST:NO)
else()
  target_compile_options(StrikerCore PRIVATE -Wall -Wextra -Wpedantic)
  target_compile_options(StrikerNote PRIVATE -Wall -Wextra -Wpedantic)
  target_link_options(StrikerNote PRIVATE -municode -static)
endif()

include(CTest)
if(BUILD_TESTING)
  function(striker_test name source)
    add_executable(${name}Tests ${source})
    target_link_libraries(${name}Tests PRIVATE StrikerCore)
    if(MSVC)
      set_property(TARGET ${name}Tests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
      target_compile_options(${name}Tests PRIVATE /utf-8)
    elseif(MINGW)
      target_link_options(${name}Tests PRIVATE -static)
    endif()
    add_test(NAME ${name} COMMAND ${name}Tests)
  endfunction()
  striker_test(Flowchart tests/flowchart_test.cpp)
  striker_test(SidebarLayout tests/sidebar_layout_test.cpp)
  striker_test(TextBuffer tests/text_buffer_test.cpp)
  striker_test(Preview tests/preview_test.cpp)
  striker_test(Links tests/link_test.cpp)
  striker_test(Table tests/table_test.cpp)
  striker_test(Document tests/document_test.cpp)
  if(MSVC)
    striker_test(Appearance tests/appearance_test.cpp)
    target_sources(AppearanceTests PRIVATE src/glass.cpp src/appearance.cpp src/ui.cpp src/dialog.cpp)
    target_link_libraries(AppearanceTests PRIVATE windowscodecs msimg32 dwmapi windowsapp comctl32 ole32 uuid gdi32)
  endif()
  striker_test(EditorLayout tests/editor_layout_test.cpp)
  bundle_mermaid(EditorLayoutTests)
  target_sources(EditorLayoutTests PRIVATE src/glass.cpp src/editor_view.cpp src/editor_images.cpp src/mermaid.cpp src/flow_drawing.cpp src/attachments.cpp src/vector_images.cpp src/graphic.cpp src/editor_preview.cpp src/dialog.cpp src/menu.cpp src/ui.cpp)
  target_link_libraries(EditorLayoutTests PRIVATE msimg32 dwmapi comctl32 shell32 gdi32 imm32 windowscodecs d2d1 dwrite d3d11 shlwapi $<$<BOOL:${MSVC}>:windowsapp>)
  add_test(NAME Workspace COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/workspace_test.py" "$<TARGET_FILE:StrikerNote>")
  set_tests_properties(Workspace PROPERTIES TIMEOUT 90)
endif()
