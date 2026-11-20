SRC = bound_expr.cpp \
      dcp.cpp \
      dcp_parser.cpp \
      # Empty last line

INCLUDES= -I ..

include ../config.inc
include ../common

CLEANFILES = bound-analysis$(LIBEXT)

all: bound-analysis$(LIBEXT)

###############################################################################

bound-analysis$(LIBEXT): $(OBJ)
	$(LINKLIB)
