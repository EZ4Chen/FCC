# nvcc can be available with MSVC Build Tools and no Visual Studio CUDA extension.
find_package(CUDAToolkit REQUIRED)
set(guide "${CMAKE_CURRENT_BINARY_DIR}/guide-$<CONFIG>.obj")
set(core "${CMAKE_CURRENT_SOURCE_DIR}/src/compiler")
add_custom_command(OUTPUT "${guide}"
  COMMAND "${CUDAToolkit_NVCC_EXECUTABLE}" --std=c++17 -arch=all -O3 -DFCC_CUDA
          -ccbin "${CMAKE_CXX_COMPILER}" "-I${core}" -c "${core}/cuda/guide.cu" -o "${guide}"
          "-Xcompiler=/MT$<$<CONFIG:Debug>:d>"
  DEPENDS "${core}/cuda/guide.cu" "${core}/cuda/guide.hpp" "${core}/routing/channel.hpp"
  VERBATIM)
target_sources(fcc_engine PRIVATE "${guide}")
target_link_libraries(fcc_engine PRIVATE CUDA::cudart_static)
list(APPEND assets "${CUDAToolkit_LIBRARY_ROOT}/EULA.txt" "${CUDAToolkit_LIBRARY_ROOT}/LICENSE")
find_program(FCC_CUOBJDUMP cuobjdump HINTS "${CUDAToolkit_BIN_DIR}" REQUIRED)
add_custom_command(TARGET fcc_engine POST_BUILD
  COMMAND "${CMAKE_COMMAND}" "-DTOOL=${FCC_CUOBJDUMP}" "-DENGINE=$<TARGET_FILE:fcc_engine>"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckCuda.cmake" VERBATIM)
