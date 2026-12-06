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
target_compile_options(vcam_ipc_tests PRIVATE /W4 /utf-8)
target_link_libraries(vcam_ipc_tests PRIVATE vcam_ipc)
add_test(NAME vcam_ipc_tests COMMAND vcam_ipc_tests)
set_tests_properties(vcam_ipc_tests PROPERTIES TIMEOUT 40)

add_executable(vcam_gl_dxgi_tests test_gl_dxgi_e2e.cpp)
target_link_libraries(vcam_gl_dxgi_tests PRIVATE gl_frame_bridge)
add_test(NAME vcam_gl_dxgi_tests COMMAND vcam_gl_dxgi_tests)
set_tests_properties(vcam_gl_dxgi_tests PROPERTIES TIMEOUT 40)
