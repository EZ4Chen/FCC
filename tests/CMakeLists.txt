add_test(NAME app.version COMMAND FactoryCC --help)
set_tests_properties(app.version PROPERTIES PASS_REGULAR_EXPRESSION "FactoryCC ${PROJECT_VERSION}")
add_test(NAME app.resources COMMAND "${CMAKE_COMMAND}"
  "-DAPP=$<TARGET_FILE:FactoryCC>" "-DROOT=${PROJECT_SOURCE_DIR}" "-DGPU=${FCC_CUDA}"
  -P "${CMAKE_CURRENT_SOURCE_DIR}/resources.cmake")
add_test(NAME mod.package COMMAND "${CMAKE_COMMAND}"
  "-DARCHIVE=${mod_zip}" "-DNAME=${mod_name}" "-DROOT=${mod_source}"
  -P "${CMAKE_CURRENT_SOURCE_DIR}/mod.cmake")
