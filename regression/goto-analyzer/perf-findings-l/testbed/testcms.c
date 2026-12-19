// lcms2's test bed (testbed/testcms2.c): a debug allocator's block
// header, allocated per request of the code under test
struct memory_block
{
  int keep_size;
  void *who_allocated;
  int dont_check;
  double alignment;
};

void *debug_malloc(unsigned long size)
{
  struct memory_block *b = malloc(sizeof(struct memory_block));
  b->keep_size = (int)size;
  return b;
}
