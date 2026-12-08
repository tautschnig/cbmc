int read_item(void);

int seen[4];

// The inner loop scans a table of four entries: O(n) for n items, although
// the loops are nested.
int count_known(void)
{
  int known = 0;
  int item;
  while((item = read_item()) >= 0)
  {
    for(int i = 0; i < 4; i++)
      if(seen[i] == item)
      {
        known++;
        break;
      }
  }
  return known;
}
