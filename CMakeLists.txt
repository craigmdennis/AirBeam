cmake_minimum_required(VERSION 3.22 FATAL_ERROR)

# libASPL 3.1.1 declares cmake_minimum_required below CMake 4's floor.
# Pin a policy floor here so CPM-fetched deps configure on CMake 4.x.
if(NOT DEFINED CMAKE_POLICY_VERSION_MINIMUM)
  set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
endif()

# Oldest macOS the release build runs on. Only macOS 26 is tested.
set(CMAKE_OSX_DEPLOYMENT_TARGET "13.0" CACHE STRING "Minimum macOS version")

project(
  AirBeam
  LANGUAGES CXX
  VERSION 0.2.2
)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/CPM.cmake)

add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/source/AirBeamCore")
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/source/AirBeamCoreTest")
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/source/AirBeamDoctor")
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/source/AirBeamLatency")
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/source/AirBeamASP")
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/source/AirBeam")


# For generate compile_commands.json
add_custom_target(
  link-compile-commands ALL
  ${CMAKE_COMMAND} -E create_symlink
  ${CMAKE_BINARY_DIR}/compile_commands.json
  ${CMAKE_CURRENT_LIST_DIR}/compile_commands.json
)
