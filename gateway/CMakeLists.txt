add_library(vcam_core STATIC
  src/protocol.cpp
  src/pose_math.cpp
  src/session_state.cpp
  src/discovery_beacon.cpp
  src/test_pattern_source.cpp
  src/mf_h264_encoder.cpp
  src/d3d11_hud_compositor.cpp
  src/hud_bridge.cpp
  src/hud_prefs.cpp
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
    d3dcompiler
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

if(VCAM_ENABLE_CEF_HUD)
  add_library(vcam_hud STATIC src/cef_hud_renderer.cpp src/cef_hud_scheme.cpp)
  target_link_libraries(vcam_hud PUBLIC vcam_core PRIVATE vcam_cef)
  add_executable(vcam_hud_helper WIN32 src/cef_hud_helper.cpp)
  target_link_libraries(vcam_hud_helper PRIVATE vcam_cef)
  add_dependencies(vcam_hud vcam_hud_helper vcam_cef_runtime)
else()
  add_library(vcam_hud STATIC src/hud_renderer_stub.cpp)
  target_link_libraries(vcam_hud PUBLIC vcam_core)
endif()
add_library(vcam_gateway_server STATIC src/gateway_server.cpp)
target_compile_options(vcam_gateway_server PRIVATE /W4 /utf-8)
target_link_libraries(vcam_gateway_server PUBLIC vcam_core PRIVATE vcam_hud LibDataChannel::LibDataChannelStatic)

add_executable(vcam_gateway src/main.cpp)
target_compile_options(vcam_gateway PRIVATE /W4 /utf-8)
target_link_libraries(vcam_gateway PRIVATE vcam_gateway_server)
