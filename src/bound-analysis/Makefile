SRC = bound_algorithm.cpp \
      bound_expr.cpp \
      dcp.cpp \
      dcp_parser.cpp \
      dcp_paths.cpp \
      dcp_renaming.cpp \
      goto_to_its.cpp \
      its.cpp \
      its_contextualize.cpp \
      its_export.cpp \
      its_library.cpp \
      its_memory.cpp \
      its_solver.cpp \
      its_to_dcp.cpp \
      local_bounds.cpp \
      loop_bounds.cpp \
      reset_graph.cpp \
      # Empty last line

INCLUDES= -I ..

include ../config.inc
include ../common

CLEANFILES = bound-analysis$(LIBEXT)

all: bound-analysis$(LIBEXT)

###############################################################################

bound-analysis$(LIBEXT): $(OBJ)
	$(LINKLIB)
