install(TARGETS FactoryCC fcc_engine RUNTIME DESTINATION . COMPONENT Backend)

# Stage only the distributable mod. No build scripts or test hooks are included.
set(mod_source "${CMAKE_CURRENT_SOURCE_DIR}/mods/factorycc")
set(mod_name "factorycc_${PROJECT_VERSION}")
set(mod_root "${CMAKE_CURRENT_BINARY_DIR}/mod")
set(mod_zip "${CMAKE_CURRENT_BINARY_DIR}/${mod_name}.zip")
file(READ "${mod_source}/info.json" info)
string(JSON mod_version GET "${info}" version)
if(NOT mod_version VERSION_EQUAL PROJECT_VERSION)
  message(FATAL_ERROR "The Mod and companion must have the same version")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${mod_source}/info.json")
file(GLOB_RECURSE files CONFIGURE_DEPENDS RELATIVE "${mod_source}"
  "${mod_source}/*.lua" "${mod_source}/*.cfg" "${mod_source}/*.png"
  "${mod_source}/info.json" "${mod_source}/changelog.txt")
file(MAKE_DIRECTORY "${mod_root}")
set(staged_files)
set(archive_files)
foreach(name IN LISTS files)
  configure_file("${mod_source}/${name}" "${mod_root}/${mod_name}/${name}" COPYONLY)
  list(APPEND staged_files "${mod_root}/${mod_name}/${name}")
  list(APPEND archive_files "${mod_name}/${name}")
endforeach()
add_custom_command(OUTPUT "${mod_zip}"
  COMMAND "${CMAKE_COMMAND}" -E tar cf "${mod_zip}" --format=zip -- ${archive_files}
  WORKING_DIRECTORY "${mod_root}"
  DEPENDS ${staged_files} "${CMAKE_CURRENT_LIST_FILE}" VERBATIM)
add_custom_target(factorio_mod ALL DEPENDS "${mod_zip}")

if(FCC_CUDA)
  set(CPACK_GENERATOR ZIP)
  # Keep a stable folder name inside the versioned download.
  set(CPACK_PACKAGE_FILE_NAME "FactoryCC")
  set(CPACK_ARCHIVE_FILE_NAME "FactoryCC-Backend-${PROJECT_VERSION}-win-x64")
  set(CPACK_ARCHIVE_COMPONENT_INSTALL ON)
  set(CPACK_COMPONENTS_ALL Backend)
  set(CPACK_COMPONENTS_GROUPING ALL_COMPONENTS_IN_ONE)
  set(CPACK_COMPONENT_INCLUDE_TOPLEVEL_DIRECTORY ON)
  include(CPack)
endif()
