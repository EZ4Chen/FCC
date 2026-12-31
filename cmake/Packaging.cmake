# Both the compiler and the Mod consume a single source identity. Platform
# and optional features describe the backend package, never the Mod.
set(mod_zip "${mod_root}/${mod_name}.zip")
add_custom_target(factorio_mod ALL
  COMMAND "${CMAKE_COMMAND}" "-DIDENTITY=${generated}/build.json"
          "-DBUNDLE=${FCC_MOD_BUNDLE}" "-DDESTINATION=${mod_root}"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/BuildMod.cmake"
  BYPRODUCTS "${mod_zip}" VERBATIM)
add_dependencies(factorio_mod fcc_identity)

set(dist "${CMAKE_CURRENT_BINARY_DIR}/dist/$<CONFIG>")
if(APPLE)
  set(app_bundle "$<TARGET_BUNDLE_DIR:FactoryCC>")
endif()
add_custom_target(fcc_distribution ALL
  COMMAND "${CMAKE_COMMAND}" "-DIDENTITY=${generated}/build.json" "-DDIST=${dist}"
          "-DAPP=$<TARGET_FILE:FactoryCC>" "-DBUNDLE=${app_bundle}" "-DMOD=${mod_zip}" "-DOS=${fcc_os}"
          "-DARCH=${fcc_arch}" "-DGPU=${FCC_CUDA}" -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/Stage.cmake"
  DEPENDS FactoryCC factorio_mod VERBATIM)

# CTest and CPack check the very same files, even after an incremental build.
set(check_distribution "${generated}/distribution-$<CONFIG>.cmake")
file(GENERATE OUTPUT "${check_distribution}" CONTENT
"set(backend [==[$<TARGET_FILE:FactoryCC>]==])
set(BUNDLE [==[${app_bundle}]==])
set(mod [==[${mod_zip}]==])
set(DIST [==[${dist}]==])
set(IDENTITY [==[${generated}/build.json]==])
set(OS [==[${fcc_os}]==])
set(ARCH [==[${fcc_arch}]==])
set(GPU [==[${FCC_CUDA}]==])
include([==[${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckDistribution.cmake]==])
")
install(TARGETS FactoryCC
  RUNTIME DESTINATION . COMPONENT Backend
  BUNDLE DESTINATION . COMPONENT Backend)
install(FILES "${mod_zip}" DESTINATION . COMPONENT Mod)
if(UNIX)
  set(CPACK_GENERATOR External)
  set(CPACK_FCC_EXTENSION ".sh")
  set(CPACK_EXTERNAL_PACKAGE_SCRIPT "${CMAKE_CURRENT_LIST_DIR}/ShellPackage.cmake")
else()
  set(CPACK_GENERATOR ZIP)
  set(CPACK_FCC_EXTENSION ".zip")
endif()
set(fcc_update_definitions FCC_PLATFORM="${fcc_os}" FCC_GAME_VERSION="${fcc_game_version}"
    FCC_PACKAGE_SUFFIX="${fcc_target}${CPACK_FCC_EXTENSION}")
target_compile_definitions(FactoryCC PRIVATE ${fcc_update_definitions})
set(CPACK_PACKAGE_CHECKSUM SHA256)
set(CPACK_ARCHIVE_COMPONENT_INSTALL ON)
set(CPACK_COMPONENTS_GROUPING ALL_COMPONENTS_IN_ONE)
set(CPACK_COMPONENT_INCLUDE_TOPLEVEL_DIRECTORY ON)
set(CPACK_PROJECT_CONFIG_FILE "${generated}/package.cmake")
configure_file("${CMAKE_CURRENT_LIST_DIR}/Archive.cmake.in" "${CPACK_PROJECT_CONFIG_FILE}" @ONLY)
include(CPack)
