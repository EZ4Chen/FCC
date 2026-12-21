cmake_minimum_required(VERSION 3.24)

function(git_value out)
  execute_process(COMMAND "${git}" --no-optional-locks -C "${ROOT}" ${ARGN}
    OUTPUT_VARIABLE value OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
  set(${out} "${value}" PARENT_SCOPE)
endfunction()

file(READ "${ROOT}/mods/factorycc/info.json" info)
string(JSON RELEASE GET "${info}" version)
if(DEFINED EXPECT_RELEASE AND NOT RELEASE STREQUAL EXPECT_RELEASE)
  message(FATAL_ERROR "The release changed after configuration. Reconfigure the build tree.")
endif()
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
set(identity "{\"version\":\"${display}\",\"release\":\"${RELEASE}\",\"build\":\"${build}\",\"commit\":\"${commit}\"}")
if(DEFINED VERIFY)
  file(READ "${VERIFY}" existing)
  string(JSON actual EQUAL "${existing}" "${identity}")
  if(NOT actual)
    message(FATAL_ERROR "The source changed after the build. Rebuild before packaging or publishing.")
  endif()
  return()
endif()
file(MAKE_DIRECTORY "${OUT}")
file(CONFIGURE OUTPUT "${OUT}/build.json" CONTENT "${identity}\n" @ONLY NEWLINE_STYLE LF)
if(IDENTITY_ONLY)
  return()
endif()
string(REPLACE "." "," numbers "${RELEASE}")
file(CONFIGURE OUTPUT "${OUT}/fcc_version.h" CONTENT [=[
#pragma once
#define FCC_VERSION "@display@"
#define FCC_RELEASE "@RELEASE@"
#define FCC_BUILD "@build@"
#define FCC_COMMIT "@commit@"
#define FCC_FILE_VERSION @numbers@,0
]=] @ONLY NEWLINE_STYLE LF)
configure_file("${ROOT}/web/app.js" "${OUT}/app.js" @ONLY NEWLINE_STYLE LF)
