cmake_minimum_required(VERSION 3.24)
set(mod_source "${CMAKE_CURRENT_SOURCE_DIR}/mods/factorycc")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${mod_source}/info.json")
file(READ "${mod_source}/info.json" info)
string(JSON release GET "${info}" version)
if(NOT release MATCHES "^[0-9]+[.][0-9]+[.][0-9]+$")
  message(FATAL_ERROR "FactoryCC requires a three-part mod version")
endif()
project(FactoryCC VERSION "${release}" LANGUAGES C CXX)
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "FactoryCC requires a 64-bit toolchain.")
endif()
option(FCC_CUDA "Include optional CUDA routing" OFF)
option(FCC_VULKAN "Build Vulkan compute kernels for routing" OFF)
if(WIN32)
  include(cmake/Windows.cmake)
elseif(CMAKE_SYSTEM_NAME MATCHES "^(Linux|Darwin)$")
  include(cmake/Posix.cmake)
else()
  message(FATAL_ERROR "No native backend target for ${CMAKE_SYSTEM_NAME}/${CMAKE_SYSTEM_PROCESSOR} yet. Build the portable Mod with cmake -P cmake/BuildMod.cmake.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
include(cmake/Dependencies.cmake)

# A commit, tag or edit does not necessarily reconfigure a VS solution.
# Resolve the identity once per build, before compiling the program or building the Mod.
set(generated "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(mod_name "factorycc_${PROJECT_VERSION}")
set(mod_root "${CMAKE_CURRENT_BINARY_DIR}/mod")
set(FCC_MOD_BUNDLE "" CACHE PATH "Directory containing an already built Mod and its build.json and SHA256SUMS.txt")
add_custom_target(fcc_identity
  COMMAND "${CMAKE_COMMAND}" "-DROOT=${CMAKE_CURRENT_SOURCE_DIR}" "-DOUT=${generated}"
          "-DEXPECT_RELEASE=${PROJECT_VERSION}" -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/BuildIdentity.cmake"
  BYPRODUCTS "${generated}/fcc_version.h" "${generated}/app.js" "${generated}/build.json"
  VERBATIM)
add_library(fcc_options INTERFACE)
target_include_directories(fcc_options INTERFACE include "${generated}")
target_include_directories(fcc_options SYSTEM INTERFACE "${deps}")
target_compile_definitions(fcc_options INTERFACE $<$<BOOL:${FCC_CUDA}>:FCC_CUDA>)

add_library(fcc_economy STATIC src/model/economy.cpp)
target_link_libraries(fcc_economy PUBLIC fcc_options PRIVATE highs)
add_library(fcc_assessment STATIC src/compiler/assessment/variability.cpp src/compiler/assessment/events.cpp
  src/compiler/assessment/timing.cpp src/compiler/assessment/dispatch.cpp src/compiler/assessment/natural.cpp
  src/compiler/assessment/signals.cpp src/compiler/assessment/feedback.cpp)
target_include_directories(fcc_assessment PRIVATE src/compiler)
target_link_libraries(fcc_assessment PUBLIC fcc_options)
# A single executable owns the engine and its matching resources.
add_library(fcc_engine STATIC src/compiler/engine.cpp src/compiler/routing/channel.cpp
  src/compiler/routing/flow_projection.cpp src/compiler/compute/device.cpp)
if(FCC_VULKAN)
  find_package(Vulkan REQUIRED COMPONENTS glslangValidator)
  target_link_libraries(fcc_engine PRIVATE Vulkan::Vulkan)
  set_source_files_properties(src/compiler/compute/device.cpp PROPERTIES COMPILE_DEFINITIONS FCC_VULKAN)
  target_include_directories(fcc_engine PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/vk")
  file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/vk")
  foreach(kernel outlets reverse)
    set(shader "${CMAKE_CURRENT_SOURCE_DIR}/src/compiler/compute/${kernel}.comp")
    set(header "${CMAKE_CURRENT_BINARY_DIR}/vk/${kernel}.inc")
    add_custom_command(OUTPUT "${header}" COMMAND Vulkan::glslangValidator -V
      --vn "${kernel}Code" -o "${header}" "${shader}" DEPENDS "${shader}" VERBATIM)
    target_sources(fcc_engine PRIVATE "${header}")
  endforeach()
endif()
target_include_directories(fcc_engine PRIVATE src/compiler)
target_link_libraries(fcc_engine PRIVATE fcc_options fcc_economy fcc_assessment)

add_library(fcc_common STATIC src/common/codec.cpp src/common/files.cpp)
target_include_directories(fcc_common SYSTEM PRIVATE "${pico}" "${cppcodec}")
target_link_libraries(fcc_common PUBLIC fcc_options PRIVATE fcc_zlib fcc_resources)
add_library(fcc_model STATIC src/model/catalog.cpp src/model/contract.cpp)
target_link_libraries(fcc_model PUBLIC fcc_common)

add_library(fcc_bench STATIC src/bench/audit.cpp src/bench/installed.cpp src/bench/service.cpp
  src/bench/batch.cpp src/bench/startup.cpp src/bench/competition.cpp src/bench/outlets.cpp)
target_link_libraries(fcc_bench PUBLIC fcc_model)
add_library(fcc_factorio STATIC src/factorio/evaluation.cpp)
target_link_libraries(fcc_factorio PUBLIC fcc_model PRIVATE fcc_bench)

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
  "${web}/index.html" "${generated}/app.js" "${web}/drawing.js" "${web}/locale.js" "${web}/history.js"
  "${web}/style.css" "${web}/example.json"
  "${data}/hardware-base.json" "${data}/hardware-space-age.json"
  "${CMAKE_CURRENT_SOURCE_DIR}/docs/guide.md" "${CMAKE_CURRENT_SOURCE_DIR}/docs/guide-en.md"
  "${CMAKE_CURRENT_BINARY_DIR}/COPYING"
  "${font_dir}/LICENSE-pixel" "${font_dir}/pixel.gz"
  "${deps}/LICENSE-httplib" "${deps}/LICENSE-json" "${deps}/LICENSE-picosha2"
  "${deps}/LICENSE-cppcodec" "${deps}/LICENSE-ftxui" "${deps}/LICENSE-highs" "${z}/LICENSE")
if(FCC_CUDA)
  include(cmake/Cuda.cmake)
endif()
set(resources "${CMAKE_CURRENT_BINARY_DIR}/assets-$<CONFIG>.cpp")
add_custom_command(OUTPUT "${resources}"
  COMMAND "${CMAKE_COMMAND}" "-DOUTPUT=${resources}"
          "-DASSETS=${assets}" "-DZLIB=${z}" -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/Resources.cmake"
  DEPENDS ${assets} cmake/Resources.cmake VERBATIM)
add_library(fcc_resources STATIC "${resources}")
add_dependencies(fcc_resources fcc_identity)
target_link_libraries(fcc_resources PRIVATE fcc_options)
add_executable(FactoryCC
  app/main.cpp
  app/service/diagnostic.cpp app/service/jobs.cpp app/service/transport.cpp
  app/service/history.cpp app/service/preferences.cpp app/service/updates.cpp app/tui/font.cpp app/tui/terminal.cpp)
add_dependencies(FactoryCC fcc_identity)
target_include_directories(FactoryCC PRIVATE app)
target_compile_definitions(FactoryCC PRIVATE FCC_PLATFORM="${fcc_os}" FCC_TARGET="${fcc_target}")
target_precompile_headers(FactoryCC PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:<nlohmann/json.hpp$<ANGLE-R>>")
target_link_libraries(FactoryCC PRIVATE fcc_compiler fcc_zlib ftxui::component)
fcc_link_platform()

if(FCC_CUDA)
  find_program(FCC_CUOBJDUMP cuobjdump HINTS "${CUDAToolkit_BIN_DIR}" REQUIRED)
  add_custom_command(TARGET FactoryCC POST_BUILD
    COMMAND "${CMAKE_COMMAND}" "-DTOOL=${FCC_CUOBJDUMP}" "-DENGINE=$<TARGET_FILE:FactoryCC>"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckCuda.cmake" VERBATIM)
endif()

include(cmake/Packaging.cmake)
include(CTest)
if(BUILD_TESTING)
  add_subdirectory(tests)
endif()
