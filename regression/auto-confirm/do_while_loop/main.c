int read_item(void);

int items[64];

// As duplicate_check, with a do-while loop: goto-instrument --show-loops
// reports the outer loop at the line of its condition (line 20), not at
// line 11, where a finding locates it.
int unique_items(void)
{
  int kept = 0;
  do
  {
    int item = read_item();
    int i;
    for(i = 0; i < kept; i++)
      if(items[i] == item)
        break;
    if(i == kept && kept < 64)
      items[kept++] = item;
  } while(read_item() > 0);
  return kept;
}
