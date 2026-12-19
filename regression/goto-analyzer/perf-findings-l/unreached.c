#include <stdio.h>
#include <stdlib.h>

#include "3rdparty/libcam/audio_fx.c"
#include "ThirdParty/cgns/vtkcgns/src/cgns_internals.c"

struct cgns_link *links;

int main(void)
{
  char line[256];
  while(fgets(line, sizeof(line), stdin) != NULL)
  {
    struct cgns_link *l = vtkcgns_link_new();
    l->next = links;
    links = l;
  }
  return 0;
}
