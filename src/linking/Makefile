SRC = anonymous_tag_equivalence.cpp \
      casting_replace_symbol.cpp \
      function_priority_order.cpp \
      linking.cpp \
      linking_diagnostics.cpp \
      remove_internal_symbols.cpp \
      renamed_type_identifiers.cpp \
      static_lifetime_init.cpp \
      symbol_alias.cpp \
      # Empty last line

INCLUDES= -I ..

include ../config.inc
include ../common

CLEANFILES = linking$(LIBEXT)

all: linking$(LIBEXT)

###############################################################################

linking$(LIBEXT): $(OBJ)
	$(LINKLIB)
