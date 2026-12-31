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
set(fingerprint "")
set(public FALSE)
# One contract for the Mod, browser and backend. Bump only for incompatible
# payloads or changes to the meaning of measurements, settings or results.
# Wire framing and on-disk document schemas have their own versions.
set(api 1)
if(EXISTS "${ROOT}/.git")
  find_program(git git REQUIRED)
  git_value(commit rev-parse HEAD)
  git_value(changes status --porcelain --untracked-files=normal)
  if(NOT changes)
    git_value(tag tag --points-at HEAD --list "v${RELEASE}")
    if(tag STREQUAL "v${RELEASE}")
      set(public TRUE)
    endif()
  endif()
endif()

# Two edits to one checkout have the same HEAD. Fingerprint source inputs
# (including new files), never the build directory or the user's test data.
if(changes OR NOT commit)
  file(GLOB_RECURSE inputs RELATIVE "${ROOT}" "${ROOT}/app/*" "${ROOT}/cmake/*"
    "${ROOT}/include/*" "${ROOT}/mods/factorycc/*" "${ROOT}/resources/*"
    "${ROOT}/src/*" "${ROOT}/tests/*" "${ROOT}/web/*" "${ROOT}/docs/*")
  list(FILTER inputs EXCLUDE REGEX "/__pycache__/|[.]py[co]$")
  include("${CMAKE_CURRENT_LIST_DIR}/SourceHash.cmake")
  set(manifest "")
  foreach(path IN ITEMS CMakeLists.txt CMakePresets.json LICENSE ${inputs})
    fcc_source_hash("${ROOT}/${path}" hash)
    string(APPEND manifest "${hash}  ${path}\n")
  endforeach()
  string(SHA256 fingerprint "${manifest}")
endif()

# Build IDs identify a distribution for diagnostics and packaging only.
if(public)
  set(key "${commit}")
  set(display "${RELEASE}")
else()
  string(SHA256 key "development:${RELEASE}:${commit}:${fingerprint}")
  string(SUBSTRING "${key}" 0 6 code)
  set(display "${RELEASE}-${code}")
endif()
string(SUBSTRING "${key}" 0 16 token)
set(build "${RELEASE}-${token}")
message(STATUS "FactoryCC ${display} (build ${build})")
set(identity "{\"api\":${api},\"version\":\"${display}\",\"release\":\"${RELEASE}\",\"build\":\"${build}\",\"commit\":\"${commit}\"}")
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
#define FCC_API @api@
#define FCC_VERSION "@display@"
#define FCC_RELEASE "@RELEASE@"
#define FCC_BUILD "@build@"
#define FCC_COMMIT "@commit@"
#define FCC_FILE_VERSION @numbers@,0
]=] @ONLY NEWLINE_STYLE LF)
configure_file("${ROOT}/web/app.js" "${OUT}/app.js" @ONLY NEWLINE_STYLE LF)
