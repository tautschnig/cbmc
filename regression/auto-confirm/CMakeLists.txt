# The confirmation script uses Python 3 and POSIX resource limits.
find_program(PYTHON3_EXECUTABLE python3)
if(NOT WIN32 AND PYTHON3_EXECUTABLE)
  add_test_pl_tests(
    "${CMAKE_CURRENT_SOURCE_DIR}/chain.sh $<TARGET_FILE:goto-cc> $<TARGET_FILE:goto-instrument> $<TARGET_FILE:goto-harness> $<TARGET_FILE:cbmc>"
  )
endif()
