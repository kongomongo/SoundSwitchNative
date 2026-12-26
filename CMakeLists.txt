cmake_minimum_required(VERSION 3.20)
project(SoundSwitchNative VERSION 0.5.0 LANGUAGES CXX RC)

configure_file(
    "version.rc.in"
    "${CMAKE_CURRENT_BINARY_DIR}/version.rc"
    @ONLY
)

add_executable(SoundSwitchNative WIN32
  src/main.cpp
  src/toast.cpp
  app.rc
  version.rc
)

target_compile_features(SoundSwitchNative PRIVATE cxx_std_20)
target_compile_definitions(SoundSwitchNative PRIVATE
  UNICODE
  _UNICODE
  WIN32_LEAN_AND_MEAN
  NOMINMAX
)

target_link_libraries(SoundSwitchNative PRIVATE
  ole32
  uuid
  user32
  shell32
  advapi32
  comctl32
  shlwapi
  gdi32
  gdiplus
)

if(MSVC)
  target_compile_options(SoundSwitchNative PRIVATE /W4 /O2 /EHsc /permissive-)
  target_link_options(SoundSwitchNative PRIVATE /OPT:REF /OPT:ICF)
endif()
