cmake_minimum_required(VERSION 3.24)
file(READ "${IDENTITY}" identity)
string(JSON version GET "${identity}" version)
string(JSON build GET "${identity}" build)
string(JSON commit GET "${identity}" commit)
string(JSON api GET "${identity}" api)
set(directory "${DIST}/FactoryCC-${version}")
file(MAKE_DIRECTORY "${directory}")
foreach(kind IN ITEMS APP MOD)
  if(kind STREQUAL "APP" AND BUNDLE)
    get_filename_component(parent "${BUNDLE}" DIRECTORY)
    file(RELATIVE_PATH APP_NAME "${parent}" "${APP}")
    file(COPY "${BUNDLE}" DESTINATION "${directory}")
  else()
    get_filename_component(${kind}_NAME "${${kind}}" NAME)
    file(COPY_FILE "${${kind}}" "${directory}/${${kind}_NAME}" ONLY_IF_DIFFERENT)
  endif()
  file(SHA256 "${directory}/${${kind}_NAME}" ${kind}_HASH)
endforeach()
set(cuda false)
if(GPU)
  set(cuda true)
endif()
file(CONFIGURE OUTPUT "${directory}/manifest.json" CONTENT [=[
{
  "api":@api@, "version":"@version@", "build":"@build@", "commit":"@commit@",
  "platform":"@OS@", "architecture":"@ARCH@", "cuda_compiled":@cuda@,
  "backend":{"name":"@APP_NAME@", "sha256":"@APP_HASH@"},
  "mod":{"name":"@MOD_NAME@", "sha256":"@MOD_HASH@"}
}
]=] @ONLY NEWLINE_STYLE LF)
message(STATUS "FactoryCC -> ${directory}")
