if("${CMAKE_SYSTEM_NAME}" STREQUAL "Darwin")
  # The tests use ELF object files and GNU binutils.
  set(not_gnu_ld -X gnu-ld-only)
else()
  set(not_gnu_ld "")
endif()

# goto-gcc is a symbolic link created next to goto-cc, see goto-gcc's
# CMakeLists.txt.
add_test_pl_tests(
  "${CMAKE_CURRENT_SOURCE_DIR}/chain.sh \
   $<TARGET_FILE_DIR:goto-cc>/goto-gcc \
   $<TARGET_FILE:cbmc> \
   $<TARGET_FILE:goto-instrument>"
  ${not_gnu_ld})
