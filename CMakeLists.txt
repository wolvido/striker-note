cmake_minimum_required(VERSION 3.20)
project(StrikerNote VERSION 0.9.0 LANGUAGES CXX RC)

add_executable(StrikerNote WIN32 src/main.cpp src/preview.cpp src/blocks.cpp
  src/navigation.cpp src/editor_view.cpp src/editor_preview.cpp src/tabs.cpp src/ui.cpp src/vault_links.cpp
  src/note_io.cpp src/vault_search.cpp src/search_panel.cpp src/windows.rc)
set_source_files_properties(src/windows.rc PROPERTIES
  OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/striker.manifest;${CMAKE_CURRENT_SOURCE_DIR}/src/striker.ico")
target_compile_features(StrikerNote PRIVATE cxx_std_20)
target_compile_definitions(StrikerNote PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
target_include_directories(StrikerNote PRIVATE src)
target_link_libraries(StrikerNote PRIVATE comctl32 ole32 shell32 uuid gdi32 advapi32 uxtheme imm32 d2d1 dwrite dwmapi)
if(MSVC)
  target_compile_options(StrikerNote PRIVATE /W4 /EHsc /utf-8)
  target_link_options(StrikerNote PRIVATE /MANIFEST:NO)
else()
  target_compile_options(StrikerNote PRIVATE -Wall -Wextra -Wpedantic)
  target_link_options(StrikerNote PRIVATE -municode -static)
endif()
