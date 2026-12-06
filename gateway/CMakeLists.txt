add_library(vcam_core STATIC
  src/protocol.cpp
  src/pose_math.cpp
  src/session_state.cpp
  src/discovery_beacon.cpp
  src/test_pattern_source.cpp
  src/mf_h264_encoder.cpp
)

target_include_directories(vcam_core
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_compile_features(vcam_core PUBLIC cxx_std_20)
target_compile_definitions(vcam_core
  PUBLIC
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)
target_compile_options(vcam_core PRIVATE /W4 /utf-8)

target_link_libraries(vcam_core
  PUBLIC
    vcam_ipc
    ws2_32
    iphlpapi
    d3d11
    dxgi
    mfplat
    mf
    mfuuid
    wmcodecdspuuid
    ole32
    oleaut32
    strmiids
    avrt
    bcrypt
)

add_executable(vcam_gateway
  src/gateway_server.cpp
  src/main.cpp
)

target_compile_features(vcam_gateway PRIVATE cxx_std_20)
target_compile_options(vcam_gateway PRIVATE /W4 /utf-8)

target_link_libraries(vcam_gateway
  PRIVATE
    vcam_core
    LibDataChannel::LibDataChannelStatic
)
