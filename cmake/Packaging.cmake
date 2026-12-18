install(TARGETS FactoryCC fcc_engine RUNTIME DESTINATION . COMPONENT Backend)

# Stage only the distributable mod. No build scripts or test hooks are included.
set(mod_zip "${mod_root}/${mod_name}.zip")
file(GLOB_RECURSE files CONFIGURE_DEPENDS RELATIVE "${mod_source}"
  "${mod_source}/*.lua" "${mod_source}/*.cfg" "${mod_source}/*.png"
  "${mod_source}/changelog.txt")
file(MAKE_DIRECTORY "${mod_root}")
set(staged_files "${mod_stage}/scripts/build.lua" "${mod_stage}/info.json")
set(archive_files "${mod_name}/scripts/build.lua" "${mod_name}/info.json")
foreach(name IN LISTS files)
  configure_file("${mod_source}/${name}" "${mod_stage}/${name}" COPYONLY)
  list(APPEND staged_files "${mod_stage}/${name}")
  list(APPEND archive_files "${mod_name}/${name}")
endforeach()
add_custom_command(OUTPUT "${mod_zip}"
  COMMAND "${CMAKE_COMMAND}" -E tar cf "${mod_zip}" --format=zip -- ${archive_files}
  WORKING_DIRECTORY "${mod_root}"
  DEPENDS ${staged_files} "${CMAKE_CURRENT_LIST_FILE}" VERBATIM)
add_custom_target(factorio_mod ALL DEPENDS "${mod_zip}")
add_dependencies(factorio_mod fcc_identity)

# Keep the exact pair and its Factorio-compatible zip together even when
# two revisions share the same public version.
set(dist "${CMAKE_CURRENT_BINARY_DIR}/dist/$<CONFIG>")
add_custom_target(fcc_distribution ALL
  COMMAND "${CMAKE_COMMAND}" "-DIDENTITY=${generated}/build.json" "-DDIST=${dist}"
          "-DAPP=$<TARGET_FILE:FactoryCC>" "-DENGINE=$<TARGET_FILE:fcc_engine>"
          "-DMOD=${mod_zip}" -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/Stage.cmake"
  DEPENDS FactoryCC factorio_mod VERBATIM)

if(FCC_CUDA)
  install(FILES "${mod_zip}" DESTINATION . COMPONENT Mod)
  set(CPACK_GENERATOR ZIP)
  # Release artifacts use separate channels. An internal test zip travels
  # with its Mod and keeps the build name when extracted.
  set(CPACK_PROJECT_CONFIG_FILE "${generated}/package.cmake")
  set(CPACK_ARCHIVE_COMPONENT_INSTALL ON)
  set(CPACK_COMPONENTS_GROUPING ALL_COMPONENTS_IN_ONE)
  set(CPACK_COMPONENT_INCLUDE_TOPLEVEL_DIRECTORY ON)
  include(CPack)
endif()
