add_test(NAME app.version COMMAND powershell.exe -NoProfile -NonInteractive -File
  "${CMAKE_CURRENT_SOURCE_DIR}/version.ps1" -App "$<TARGET_FILE:FactoryCC>"
  -Identity "${generated}/build.json" -Distribution "${dist}")
set_tests_properties(app.version PROPERTIES TIMEOUT 45)
add_test(NAME mod.upload_contract COMMAND powershell.exe -NoProfile -NonInteractive -File
  "${CMAKE_CURRENT_SOURCE_DIR}/publish.ps1")
add_executable(economy_test economy.cpp)
target_link_libraries(economy_test PRIVATE fcc_economy)
add_test(NAME compiler.economy COMMAND economy_test)
add_executable(startup_test startup.cpp)
target_link_libraries(startup_test PRIVATE fcc_compiler)
add_test(NAME compiler.startup COMMAND startup_test)
add_executable(events_test events.cpp)
target_include_directories(events_test PRIVATE ../src/compiler)
target_link_libraries(events_test PRIVATE fcc_compiler)
add_test(NAME compiler.events COMMAND events_test)
add_executable(placement_test placement.cpp "${resources}")
add_dependencies(placement_test FactoryCC)
target_link_libraries(placement_test PRIVATE fcc_compiler)
add_test(NAME compiler.placement COMMAND placement_test)
add_executable(search_test search.cpp "${resources}")
target_include_directories(search_test PRIVATE ../src/compiler)
add_dependencies(search_test FactoryCC)
target_link_libraries(search_test PRIVATE fcc_compiler)
add_test(NAME compiler.search COMMAND search_test)
add_executable(mixture_test mixture.cpp)
target_include_directories(mixture_test PRIVATE ../src/compiler)
add_test(NAME compiler.mixture COMMAND mixture_test)
add_executable(channel_test channel.cpp ../src/compiler/routing/channel.cpp)
target_include_directories(channel_test PRIVATE ../src/compiler)
target_link_libraries(channel_test PRIVATE fcc_economy)
add_test(NAME compiler.channels COMMAND channel_test)
add_test(NAME app.resources COMMAND "${CMAKE_COMMAND}"
  "-DAPP=$<TARGET_FILE:FactoryCC>" "-DROOT=${PROJECT_SOURCE_DIR}" "-DGPU=${FCC_CUDA}"
  -P "${CMAKE_CURRENT_SOURCE_DIR}/resources.cmake")
add_test(NAME mod.package COMMAND "${CMAKE_COMMAND}"
  "-DARCHIVE=${mod_zip}" "-DNAME=${mod_name}" "-DROOT=${mod_source}" "-DIDENTITY=${generated}/build.json"
  -P "${CMAKE_CURRENT_SOURCE_DIR}/mod.cmake")
