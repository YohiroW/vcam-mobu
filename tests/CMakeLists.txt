add_executable(vcam_launcher_tests test_launcher_config.cpp)
target_compile_options(vcam_launcher_tests PRIVATE /W4 /utf-8)
target_link_libraries(vcam_launcher_tests PRIVATE vcam_launcher_core shell32)
add_test(NAME vcam_launcher_tests COMMAND vcam_launcher_tests)

if(WIN32)
  find_package(Python3 COMPONENTS Interpreter QUIET)
  if(Python3_Interpreter_FOUND)
    add_test(NAME vcam_mobu_install_test
      COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test_mobu_install.py")
  endif()
endif()

add_executable(vcam_protocol_tests
  test_protocol.cpp
)
target_compile_features(vcam_protocol_tests PRIVATE cxx_std_20)
target_compile_options(vcam_protocol_tests PRIVATE /W4 /utf-8)
target_link_libraries(vcam_protocol_tests PRIVATE vcam_core)

add_test(NAME vcam_protocol_tests COMMAND vcam_protocol_tests)

add_executable(vcam_encoder_smoke_test
  test_encoder_smoke.cpp
)
target_compile_features(vcam_encoder_smoke_test PRIVATE cxx_std_20)
target_compile_options(vcam_encoder_smoke_test PRIVATE /W4 /utf-8)
target_link_libraries(vcam_encoder_smoke_test PRIVATE vcam_core)

add_test(NAME vcam_encoder_smoke_auto COMMAND vcam_encoder_smoke_test --encoder auto)

add_executable(vcam_ipc_tests test_ipc_and_modifiers.cpp)
target_include_directories(vcam_ipc_tests PRIVATE "${PROJECT_SOURCE_DIR}/plugins/motionbuilder")
target_compile_options(vcam_ipc_tests PRIVATE /W4 /utf-8)
target_link_libraries(vcam_ipc_tests PRIVATE vcam_ipc)
add_test(NAME vcam_ipc_tests COMMAND vcam_ipc_tests)
set_tests_properties(vcam_ipc_tests PROPERTIES TIMEOUT 40)

add_executable(vcam_curve_cleanup_tests test_curve_cleanup.cpp)
target_compile_options(vcam_curve_cleanup_tests PRIVATE /W4 /utf-8)
target_link_libraries(vcam_curve_cleanup_tests PRIVATE vcam_ipc)
add_test(NAME vcam_curve_cleanup_tests COMMAND vcam_curve_cleanup_tests)

add_executable(vcam_reconnect_tests test_reconnect_resilience.cpp)
target_compile_options(vcam_reconnect_tests PRIVATE /W4 /utf-8)
target_link_libraries(vcam_reconnect_tests PRIVATE vcam_gateway_server LibDataChannel::LibDataChannelStatic)
set_target_properties(vcam_reconnect_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/gateway")
add_test(NAME vcam_reconnect_tests COMMAND vcam_reconnect_tests)
set_tests_properties(vcam_reconnect_tests PROPERTIES TIMEOUT 40)

add_executable(vcam_multi_device_tests test_multi_device_policy.cpp)
target_compile_options(vcam_multi_device_tests PRIVATE /W4 /utf-8)
target_link_libraries(vcam_multi_device_tests PRIVATE vcam_gateway_server LibDataChannel::LibDataChannelStatic)
set_target_properties(vcam_multi_device_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/gateway")
add_test(NAME vcam_multi_device_tests COMMAND vcam_multi_device_tests)
set_tests_properties(vcam_multi_device_tests PROPERTIES TIMEOUT 60)

add_executable(vcam_gl_dxgi_tests test_gl_dxgi_e2e.cpp)
target_link_libraries(vcam_gl_dxgi_tests PRIVATE gl_frame_bridge)
add_test(NAME vcam_gl_dxgi_tests COMMAND vcam_gl_dxgi_tests)
set_tests_properties(vcam_gl_dxgi_tests PROPERTIES TIMEOUT 40)

add_executable(vcam_hud_compositor_tests test_hud_compositor.cpp)
target_link_libraries(vcam_hud_compositor_tests PRIVATE vcam_core)
add_test(NAME vcam_hud_compositor_tests COMMAND vcam_hud_compositor_tests)
set_tests_properties(vcam_hud_compositor_tests PROPERTIES TIMEOUT 60)

add_executable(vcam_hud_bridge_tests test_hud_bridge.cpp)
target_link_libraries(vcam_hud_bridge_tests PRIVATE vcam_core)
add_test(NAME vcam_hud_bridge_tests COMMAND vcam_hud_bridge_tests)

if(VCAM_ENABLE_CEF_HUD)
  add_executable(vcam_cef_hud_smoke_test test_cef_hud_smoke.cpp test_hud_e2e_perf.cpp)
  target_compile_options(vcam_cef_hud_smoke_test PRIVATE /W4 /utf-8)
  target_link_libraries(vcam_cef_hud_smoke_test PRIVATE vcam_hud)
  set_target_properties(vcam_cef_hud_smoke_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/gateway")
  add_test(NAME vcam_cef_hud_smoke_test COMMAND vcam_cef_hud_smoke_test "${PROJECT_SOURCE_DIR}/hud/dist")
  add_test(NAME vcam_cef_hud_smoke_warp COMMAND vcam_cef_hud_smoke_test "${PROJECT_SOURCE_DIR}/hud/dist" --warp)
  add_test(NAME vcam_hud_e2e_perf_test COMMAND "${CMAKE_COMMAND}"
    "-DHUD_DIST=${PROJECT_SOURCE_DIR}/hud/dist"
    "-DTEST_EXE=$<TARGET_FILE:vcam_cef_hud_smoke_test>"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/run_hud_audit.cmake")
  set_tests_properties(vcam_hud_e2e_perf_test PROPERTIES
    RUN_SERIAL TRUE TIMEOUT 150 PASS_REGULAR_EXPRESSION "Verified native HUD bridge")
  set_tests_properties(vcam_cef_hud_smoke_test vcam_cef_hud_smoke_warp PROPERTIES
    TIMEOUT 60 PASS_REGULAR_EXPRESSION "Verified native HUD bridge")
endif()
