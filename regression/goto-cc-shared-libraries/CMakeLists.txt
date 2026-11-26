if("${CMAKE_SYSTEM_NAME}" STREQUAL "Darwin")
  # Hybrid shared libraries require ELF and objcopy.
  set(not_gnu_ld -X gnu-ld-only)
else()
  set(not_gnu_ld "")
endif()

# goto-gcc is a symbolic link created next to goto-cc, see goto-gcc's
# CMakeLists.txt.
add_test_pl_tests(
  "${CMAKE_CURRENT_SOURCE_DIR}/chain.sh \
   $<TARGET_FILE:goto-cc> \
   $<TARGET_FILE_DIR:goto-cc>/goto-gcc \
   $<TARGET_FILE:cbmc> \
   $<TARGET_FILE:goto-instrument> \
   $<TARGET_FILE:goto-analyzer> \
   $<TARGET_FILE:goto-harness> \
   $<TARGET_FILE:goto-synthesizer>"
  ${not_gnu_ld})
