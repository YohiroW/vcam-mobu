add_library(vcam_launcher_core STATIC src/launcher_config.cpp)
target_include_directories(vcam_launcher_core PUBLIC include)
target_compile_definitions(vcam_launcher_core PUBLIC UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(vcam_launcher_core PRIVATE /W4 /utf-8)
target_link_libraries(vcam_launcher_core PRIVATE nlohmann_json::nlohmann_json iphlpapi ws2_32)

add_executable(vcam_launcher WIN32
  src/main.cpp
  src/i18n.cpp
  src/ui_controls.cpp
  res/vcam_launcher.rc
)
target_include_directories(vcam_launcher PRIVATE res)
target_compile_options(vcam_launcher PRIVATE /W4 /utf-8)
target_link_options(vcam_launcher PRIVATE
  "/MANIFESTDEPENDENCY:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'")
target_link_libraries(vcam_launcher PRIVATE
  vcam_launcher_core shell32 comctl32 advapi32 dwmapi uxtheme gdiplus gdi32 user32
)
set_target_properties(vcam_launcher PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/gateway")
