file(GLOB sources "*.cpp" "*.h")

add_library(fortran-frontend ${sources})

generic_includes(fortran-frontend)

target_link_libraries(fortran-frontend util langapi linking goto-programs)
