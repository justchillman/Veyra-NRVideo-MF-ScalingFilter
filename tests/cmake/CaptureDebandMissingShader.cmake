if(NOT DEFINED TEST_EXE OR NOT DEFINED SHADERS OR NOT DEFINED WORK_DIR)
  message(FATAL_ERROR "Missing isolated test paths")
endif()
file(MAKE_DIRECTORY "${WORK_DIR}")
file(COPY "${TEST_EXE}" DESTINATION "${WORK_DIR}")
file(COPY "${SHADERS}" DESTINATION "${WORK_DIR}" PATTERN "CaptureDeband.dxil" EXCLUDE)
if(EXISTS "${WORK_DIR}/shaders/CaptureDeband.dxil")
  message(FATAL_ERROR "Isolated missing-shader directory contains CaptureDeband.dxil")
endif()
get_filename_component(exe_name "${TEST_EXE}" NAME)
execute_process(COMMAND "${WORK_DIR}/${exe_name}" --missing-shader
  WORKING_DIRECTORY "${WORK_DIR}" TIMEOUT 300 RESULT_VARIABLE result
  OUTPUT_VARIABLE output ERROR_VARIABLE errors)
set(log "${output}\n${errors}")
message("${log}")
if(NOT result STREQUAL "0" OR NOT log MATCHES "cannot open shader" OR
   NOT log MATCHES "Shader or texture unavailable; bypassing debanding" OR
   NOT log MATCHES "GRAPH references/toggle/non-capture bypass PASS")
  message(FATAL_ERROR "Missing-shader fallback was not verified (exit ${result})")
endif()
