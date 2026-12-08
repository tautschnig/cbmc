int read_item(void);

int items[64];

// Keep the distinct items read: each new item is searched among the items
// kept so far, O(n^2) comparisons for n distinct items.
int unique_items(void)
{
  int kept = 0;
  int item;
  while((item = read_item()) >= 0)
  {
    int i;
    for(i = 0; i < kept; i++)
      if(items[i] == item)
        break;
    if(i == kept && kept < 64)
      items[kept++] = item;
  }
  return kept;
}
