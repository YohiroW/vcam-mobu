add_library(vcam_ipc STATIC
  src/curve_cleanup.cpp
  src/one_euro_filter.cpp
  src/camera_modifiers.cpp
  src/ipc_protocol.cpp
  src/shared_frame_ipc.cpp
)
target_include_directories(vcam_ipc PUBLIC include)
target_compile_features(vcam_ipc PUBLIC cxx_std_20)
target_compile_options(vcam_ipc PRIVATE /W4 /utf-8)
target_compile_definitions(vcam_ipc PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(vcam_ipc PUBLIC nlohmann_json::nlohmann_json ws2_32 d3d11 dxgi)
