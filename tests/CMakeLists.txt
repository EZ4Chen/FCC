add_test(NAME app.version COMMAND FactoryCC --help)
add_executable(economy_test economy.cpp)
target_link_libraries(economy_test PRIVATE fcc_economy)
add_test(NAME compiler.economy COMMAND economy_test)
add_executable(startup_test startup.cpp)
target_link_libraries(startup_test PRIVATE fcc_compiler)
add_test(NAME compiler.startup COMMAND startup_test)
add_executable(placement_test placement.cpp "${resources}")
add_dependencies(placement_test FactoryCC)
target_link_libraries(placement_test PRIVATE fcc_compiler)
add_test(NAME compiler.placement COMMAND placement_test)
set_tests_properties(app.version PROPERTIES PASS_REGULAR_EXPRESSION "FactoryCC ${PROJECT_VERSION}")
add_test(NAME app.resources COMMAND "${CMAKE_COMMAND}"
  "-DAPP=$<TARGET_FILE:FactoryCC>" "-DROOT=${PROJECT_SOURCE_DIR}" "-DGPU=${FCC_CUDA}"
  -P "${CMAKE_CURRENT_SOURCE_DIR}/resources.cmake")
add_test(NAME mod.package COMMAND "${CMAKE_COMMAND}"
  "-DARCHIVE=${mod_zip}" "-DNAME=${mod_name}" "-DROOT=${mod_source}"
  -P "${CMAKE_CURRENT_SOURCE_DIR}/mod.cmake")
