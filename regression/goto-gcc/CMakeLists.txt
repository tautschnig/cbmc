if("${CMAKE_SYSTEM_NAME}" STREQUAL "Darwin")
  # On macOS goto-gcc wraps clang, which does not support gcc-only compiler
  # flags (e.g. -fsingle-precision-constant), so exclude gcc-only tests too.
  set(not_gnu_ld -X gnu-ld-only -X gcc-only)
else()
  set(not_gnu_ld "")
endif()

# Tests that use Clang's fat LTO objects need clang 18 or later as the native
# compiler, with ELF object files.
find_program(CLANG_EXISTS "clang")
set(clang_version "0")
if(CLANG_EXISTS)
  execute_process(
    COMMAND "${CLANG_EXISTS}" -dumpversion
    OUTPUT_VARIABLE clang_version
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
endif()
if(APPLE OR WIN32 OR clang_version VERSION_LESS 18)
  list(APPEND not_gnu_ld -X clang-fat-lto)
endif()

# TARGET_FILE (as used in other directories) can't be used with goto-gcc as it
# isn't marked as an executable (target), which CMake requires. Thus construct a
# path in the same way the symbolic link is created in the goto-cc directory.
add_test_pl_tests("$<TARGET_FILE_DIR:goto-cc>/goto-gcc" ${not_gnu_ld})

add_custom_command(OUTPUT "${CMAKE_CURRENT_SOURCE_DIR}/archives/libour_archive.a"
    COMMAND "$<TARGET_FILE_DIR:goto-cc>/goto-gcc" -c foo.c
    COMMAND ${CMAKE_AR} rcs libour_archive.a foo.o
    DEPENDS
      "$<TARGET_FILE_DIR:goto-cc>/goto-gcc"
      "${CMAKE_CURRENT_SOURCE_DIR}/archives/foo.c"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/archives"
)

add_custom_target(libour_archive.a ALL
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/archives/libour_archive.a"
)

if(NOT "${CMAKE_SYSTEM_NAME}" STREQUAL "Windows")
  set_property(
    TEST "goto-gcc-CORE"
    PROPERTY ENVIRONMENT
      "PATH=$ENV{PATH}:$<TARGET_FILE_DIR:goto-cc>"
  )
endif()
