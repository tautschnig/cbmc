// --include reads macros.h before this file, as gcc's -include does
#ifndef FROM_INCLUDE
#  error "FROM_INCLUDE is not defined"
#endif

int main()
{
  __CPROVER_assert(FROM_INCLUDE == 42, "macro from the --include file");
}
