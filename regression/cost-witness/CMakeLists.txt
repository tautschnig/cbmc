# The witness search driver uses Python 3 and POSIX resource limits.
find_program(PYTHON3_EXECUTABLE python3)
if(NOT WIN32 AND PYTHON3_EXECUTABLE)
  add_test_pl_tests(
    "${PYTHON3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/cost_witness.py --goto-cc $<TARGET_FILE:goto-cc> --goto-instrument $<TARGET_FILE:goto-instrument> --cbmc $<TARGET_FILE:cbmc>"
  )
endif()
