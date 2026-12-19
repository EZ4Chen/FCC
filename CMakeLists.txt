cmake_minimum_required(VERSION 3.24)
set(mod_source "${CMAKE_CURRENT_SOURCE_DIR}/mods/factorycc")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${mod_source}/info.json")
file(READ "${mod_source}/info.json" info)
string(JSON release GET "${info}" version)
if(NOT release MATCHES "^[0-9]+[.][0-9]+[.][0-9]+$")
  message(FATAL_ERROR "FactoryCC requires a three-part mod version")
endif()
project(FactoryCC VERSION "${release}" LANGUAGES C CXX RC)
if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "FactoryCC requires the Windows x64 MSVC toolchain.")
endif()

option(FCC_CUDA "Include optional CUDA routing in the Windows distribution" OFF)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
include(cmake/Dependencies.cmake)

# A commit, tag or edit does not necessarily reconfigure a VS solution.
# Resolve the identity once per build, before compiling either binary or the Mod.
set(generated "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(mod_name "factorycc_${PROJECT_VERSION}")
set(mod_root "${CMAKE_CURRENT_BINARY_DIR}/mod")
set(mod_stage "${mod_root}/${mod_name}")
add_custom_target(fcc_identity
  COMMAND "${CMAKE_COMMAND}" "-DROOT=${CMAKE_CURRENT_SOURCE_DIR}" "-DOUT=${generated}"
          "-DRELEASE=${PROJECT_VERSION}" "-DMOD_STAGE=${mod_stage}"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/BuildIdentity.cmake"
  BYPRODUCTS "${generated}/fcc_version.h" "${generated}/app.js" "${generated}/build.json"
             "${generated}/package.cmake" "${mod_stage}/scripts/build.lua" "${mod_stage}/info.json"
  VERBATIM)
add_library(fcc_options INTERFACE)
target_include_directories(fcc_options INTERFACE include "${generated}")
target_include_directories(fcc_options SYSTEM INTERFACE "${deps}")
target_compile_definitions(fcc_options INTERFACE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE
  $<$<BOOL:${FCC_CUDA}>:FCC_CUDA>)
target_compile_options(fcc_options INTERFACE
  "$<$<COMPILE_LANGUAGE:CXX>:/utf-8;/W4;/permissive-;/bigobj;/MP3;/EHsc>")

# The physical engine owns the state of each layout search. The service
# delay-loads the exact DLL whose digest is embedded in its resources.
add_library(fcc_economy STATIC src/model/economy.cpp)
target_link_libraries(fcc_economy PUBLIC fcc_options)
add_library(fcc_assessment STATIC src/compiler/assessment/variability.cpp src/compiler/assessment/events.cpp)
target_include_directories(fcc_assessment PRIVATE src/compiler)
target_link_libraries(fcc_assessment PUBLIC fcc_options)
add_library(fcc_engine SHARED src/compiler/engine.cpp src/compiler/routing/channel.cpp cmake/Version.rc)
add_dependencies(fcc_engine fcc_identity)
set_target_properties(fcc_engine PROPERTIES OUTPUT_NAME factorycc)
target_include_directories(fcc_engine PRIVATE src/compiler)
target_link_libraries(fcc_engine PRIVATE fcc_options fcc_economy fcc_assessment)

add_library(fcc_model STATIC src/model/catalog.cpp src/model/contract.cpp src/model/codec.cpp)
target_link_libraries(fcc_model PUBLIC fcc_options PRIVATE fcc_zlib bcrypt crypt32)

add_library(fcc_bench STATIC src/bench/audit.cpp)
target_link_libraries(fcc_bench PUBLIC fcc_model)
add_library(fcc_factorio STATIC src/factorio/evaluation.cpp)
target_link_libraries(fcc_factorio PUBLIC fcc_model)

add_library(fcc_compiler STATIC
  src/compiler/planner/planner.cpp
  src/compiler/emit/blueprint.cpp
  src/compiler/pipeline.cpp)
target_include_directories(fcc_compiler PRIVATE src/compiler)
add_dependencies(fcc_compiler fcc_identity)
target_link_libraries(fcc_compiler PUBLIC fcc_model fcc_factorio PRIVATE fcc_engine fcc_bench fcc_economy fcc_assessment)

set(web "${CMAKE_CURRENT_SOURCE_DIR}/web")
set(data "${CMAKE_CURRENT_SOURCE_DIR}/resources/prototypes")
configure_file(LICENSE "${CMAKE_CURRENT_BINARY_DIR}/COPYING" COPYONLY)
set(assets
  "${web}/index.html" "${generated}/app.js" "${web}/drawing.js" "${web}/locale.js"
  "${web}/style.css" "${web}/example.json"
  "${data}/hardware-base.json" "${data}/hardware-space-age.json"
  "${CMAKE_CURRENT_SOURCE_DIR}/docs/guide.md" "${CMAKE_CURRENT_SOURCE_DIR}/docs/guide-en.md"
  "${CMAKE_CURRENT_BINARY_DIR}/COPYING"
  "${deps}/LICENSE-httplib" "${deps}/LICENSE-json" "${z}/LICENSE")
if(FCC_CUDA)
  include(cmake/Cuda.cmake)
endif()
set(resources "${CMAKE_CURRENT_BINARY_DIR}/assets-$<CONFIG>.rc")
add_custom_command(OUTPUT "${resources}"
  COMMAND "${CMAKE_COMMAND}" "-DOUTPUT=${resources}" "-DENGINE=$<TARGET_FILE:fcc_engine>"
          "-DASSETS=${assets}" "-DZLIB=${z}" -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/Resources.cmake"
  DEPENDS fcc_engine ${assets} cmake/Resources.cmake VERBATIM)
add_executable(FactoryCC WIN32
  app/main.cpp app/windows/setup.cpp cmake/Version.rc
  app/service/diagnostic.cpp app/service/jobs.cpp app/service/transport.cpp
  "${resources}")
add_dependencies(FactoryCC fcc_identity)
target_include_directories(FactoryCC PRIVATE app)
target_precompile_headers(FactoryCC PRIVATE <nlohmann/json.hpp>)
target_link_libraries(FactoryCC PRIVATE fcc_compiler delayimp ws2_32 shell32 user32)
target_link_options(FactoryCC PRIVATE /ENTRY:wmainCRTStartup /DELAYLOAD:factorycc.dll)

include(cmake/Packaging.cmake)
include(CTest)
if(BUILD_TESTING)
  add_subdirectory(tests)
endif()
