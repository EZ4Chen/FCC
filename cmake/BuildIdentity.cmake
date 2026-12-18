cmake_minimum_required(VERSION 3.24)

function(git_value out)
  execute_process(COMMAND "${git}" --no-optional-locks -C "${ROOT}" ${ARGN}
    OUTPUT_VARIABLE value OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
  set(${out} "${value}" PARENT_SCOPE)
endfunction()

set(commit "")
set(public FALSE)
if(EXISTS "${ROOT}/.git")
  find_program(git git REQUIRED)
  git_value(commit rev-parse HEAD)
  git_value(revision describe --tags --long --always --abbrev=7 --match "v[0-9]*")
  git_value(changes status --porcelain --untracked-files=normal)
  if(revision MATCHES "^v([0-9.]+)-([0-9]+)-(g[0-9a-f]+)$")
    set(build "${RELEASE}-${CMAKE_MATCH_2}-${CMAKE_MATCH_3}")
    if(NOT changes AND revision STREQUAL "v${RELEASE}-0-${CMAKE_MATCH_3}")
      set(public TRUE)
    endif()
  else()
    # A shallow checkout need not contain a release tag.
    string(SUBSTRING "${commit}" 0 7 short)
    set(build "${RELEASE}-g${short}")
  endif()
  if(changes)
    string(APPEND build "-dirty")
  endif()
else()
  set(build "${RELEASE}-src")
endif()

# Two edits to one checkout have the same HEAD. Fingerprint source inputs
# (including new files), never the build directory or the user's test data.
if(changes OR NOT commit)
  file(GLOB_RECURSE inputs RELATIVE "${ROOT}" "${ROOT}/app/*" "${ROOT}/cmake/*"
    "${ROOT}/include/*" "${ROOT}/mods/factorycc/*" "${ROOT}/resources/*"
    "${ROOT}/src/*" "${ROOT}/tests/*" "${ROOT}/web/*" "${ROOT}/docs/*")
  set(manifest "")
  foreach(path IN ITEMS CMakeLists.txt CMakePresets.json LICENSE ${inputs})
    file(SHA256 "${ROOT}/${path}" hash)
    string(APPEND manifest "${hash}  ${path}\n")
  endforeach()
  string(SHA256 fingerprint "${manifest}")
  string(SUBSTRING "${fingerprint}" 0 12 short)
  string(APPEND build "-${short}")
endif()

set(display "${build}")
if(public)
  set(display "${RELEASE}")
endif()
message(STATUS "FactoryCC ${display} (build ${build})")
string(REPLACE "." "," numbers "${RELEASE}")
file(MAKE_DIRECTORY "${OUT}")
file(CONFIGURE OUTPUT "${OUT}/fcc_version.h" CONTENT [=[
#pragma once
#define FCC_VERSION "@display@"
#define FCC_RELEASE "@RELEASE@"
#define FCC_BUILD "@build@"
#define FCC_COMMIT "@commit@"
#define FCC_FILE_VERSION @numbers@,0
]=] @ONLY NEWLINE_STYLE LF)
file(CONFIGURE OUTPUT "${OUT}/build.json" CONTENT [=[
{"version":"@display@","release":"@RELEASE@","build":"@build@","commit":"@commit@"}
]=] @ONLY NEWLINE_STYLE LF)
file(MAKE_DIRECTORY "${MOD_STAGE}/scripts")
file(CONFIGURE OUTPUT "${MOD_STAGE}/scripts/build.lua" CONTENT [=[
return {version="@display@",release="@RELEASE@",build="@build@",commit="@commit@"}
]=] @ONLY NEWLINE_STYLE LF)
set(info "${ROOT}/mods/factorycc/info.json")
if(public)
  configure_file("${info}" "${MOD_STAGE}/info.json" COPYONLY)
  set(components "Backend")
  set(package "FactoryCC")
  set(archive "FactoryCC-Backend-${display}-win-x64")
else()
  file(READ "${info}" mod)
  string(JSON title GET "${mod}" title)
  string(JSON mod SET "${mod}" title "\"${title} · ${build}\"")
  file(CONFIGURE OUTPUT "${MOD_STAGE}/info.json" CONTENT "${mod}\n" @ONLY NEWLINE_STYLE LF)
  set(components "Backend;Mod")
  set(package "FactoryCC-${display}")
  set(archive "${package}-win-x64")
endif()
configure_file("${ROOT}/web/app.js" "${OUT}/app.js" @ONLY NEWLINE_STYLE LF)
file(CONFIGURE OUTPUT "${OUT}/package.cmake" CONTENT [=[
set(CPACK_COMPONENTS_ALL "@components@")
set(CPACK_PACKAGE_FILE_NAME "@package@")
set(CPACK_ARCHIVE_FILE_NAME "@archive@")
]=] @ONLY)
