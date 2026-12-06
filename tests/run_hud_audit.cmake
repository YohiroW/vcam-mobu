# Serve the actual offline build plus a DOM probe on the test browser's private scheme.
set(audit_dir "${CMAKE_CURRENT_BINARY_DIR}/hud-layout-audit")
file(COPY "${HUD_DIST}/assets" "${CMAKE_CURRENT_LIST_DIR}/hud_layout_audit.js" DESTINATION "${audit_dir}")
file(READ "${HUD_DIST}/index.html" entry)
string(REPLACE "</body>" "<script type=\"module\" src=\"./hud_layout_audit.js\"></script></body>" entry "${entry}")
file(WRITE "${audit_dir}/index.html" "${entry}")
execute_process(COMMAND "${TEST_EXE}" "${audit_dir}" --perf COMMAND_ERROR_IS_FATAL ANY)
