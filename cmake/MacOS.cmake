enable_language(OBJCXX)
set(fcc_os "macos")
set(fcc_arch "arm64")
set(fcc_target "macos-arm64")
if(NOT CMAKE_OSX_ARCHITECTURES STREQUAL "arm64")
  message(FATAL_ERROR "Use the macos-arm64 preset for Apple silicon.")
endif()
find_library(FCC_APPKIT AppKit REQUIRED)

function(fcc_macos_bundle)
  target_sources(FactoryCC PRIVATE app/macos/status.mm)
  target_link_libraries(FactoryCC PRIVATE "${FCC_APPKIT}")
  target_compile_options(FactoryCC PRIVATE "$<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>")
  set_target_properties(FactoryCC PROPERTIES
    MACOSX_BUNDLE TRUE
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/app/macos/Info.plist.in"
    OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED YES OBJCXX_EXTENSIONS NO)
  # Local and CI bundles are ad-hoc signed. No distribution credentials are used.
  add_custom_command(TARGET FactoryCC POST_BUILD
    COMMAND /usr/bin/lipo "$<TARGET_FILE:FactoryCC>" -verify_arch arm64
    COMMAND /usr/bin/codesign --force --sign - --timestamp=none "$<TARGET_BUNDLE_DIR:FactoryCC>"
    COMMAND /usr/bin/codesign --verify --strict --all-architectures "$<TARGET_BUNDLE_DIR:FactoryCC>"
    VERBATIM)
endfunction()
