file(GLOB_RECURSE sources "*.cpp" "*.h")
add_library(bound-analysis ${sources})

generic_includes(bound-analysis)

target_link_libraries(
  bound-analysis util goto-programs analyses langapi solvers)
