SET(AIRBEAM_DOCTOR_TARGET AirBeamDoctor)

file(
  GLOB_RECURSE
  AIRBEAM_DOCTOR_FILES
  ${CMAKE_CURRENT_SOURCE_DIR}/*
)

add_executable(
  ${AIRBEAM_DOCTOR_TARGET}
  ${AIRBEAM_DOCTOR_FILES}
)

target_include_directories(
  ${AIRBEAM_DOCTOR_TARGET} PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}
)

set(ABSL_PROPAGATE_CXX_STD ON)
CPMAddPackage("gh:abseil/abseil-cpp#20250512.0")
CPMAddPackage(
  NAME nlohmann_json
  GIT_TAG v3.11.3
  GITHUB_REPOSITORY nlohmann/json
  OPTIONS "JSON_BuildTests OFF"
)

target_link_libraries(
  ${AIRBEAM_DOCTOR_TARGET}

  absl::flags
  absl::flags_parse
  absl::log
  absl::log_initialize
  absl::strings
  nlohmann_json::nlohmann_json

  AirBeamCore_DEBUG
)
