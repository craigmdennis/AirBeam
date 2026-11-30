add_executable(AirBeamLatency ${CMAKE_CURRENT_SOURCE_DIR}/main.cc)

target_link_libraries(
  AirBeamLatency
  absl::flags
  absl::flags_parse
  AirBeamCore_DEBUG
  "-framework AudioToolbox"
  "-framework CoreAudio"
  "-framework CoreFoundation"
)
