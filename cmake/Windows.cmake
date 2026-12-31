if(NOT MSVC OR NOT CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
  message(FATAL_ERROR "The Windows backend requires MSVC x64.")
endif()
enable_language(RC)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(fcc_os "windows")
set(fcc_arch "x86_64")
set(fcc_target "win-x64")
if(NOT FCC_CUDA)
  string(APPEND fcc_target "-cpu")
endif()

function(fcc_link_platform)
  target_compile_definitions(fcc_options INTERFACE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
  target_compile_options(fcc_options INTERFACE
    "$<$<COMPILE_LANGUAGE:CXX>:/utf-8;/W4;/permissive-;/bigobj;/MP3;/EHsc>")
  target_sources(fcc_common PRIVATE src/platform/windows/random.cpp)
  target_link_libraries(fcc_common PRIVATE bcrypt)
  target_sources(fcc_factorio PRIVATE src/platform/windows/measurement.cpp)
  target_sources(FactoryCC PRIVATE app/windows/setup.cpp app/windows/desktop.cpp app/windows/pixel.cpp
    src/platform/windows/loopback.cpp cmake/Version.rc)
  # Interactive shells wait for a console executable. A GUI subsystem
  # returns the prompt while --tui is still reading from the same console.
  target_compile_definitions(FactoryCC PRIVATE FCC_INSTALL)
  target_link_libraries(FactoryCC PRIVATE ws2_32 shell32 user32 gdi32)
endfunction()
