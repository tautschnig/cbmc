import java.util.ArrayList;
import java.util.List;
import java.util.Map;

public class Iterators1
{
  private final List<String> names = new ArrayList<>();

  // the search of the field with a for-each loop, and the append
  public void add(String n)
  {
    for(String x : names)
      if(x.equals(n))
        return;
    names.add(n);
  }

  // F7: one call per item, each linear in the items so far
  public void addAll(String[] in)
  {
    for(String s : in)
      add(s);
  }

  // F7: the keys walked per item, and the map grown
  public static void merge(Map<String, Integer> m, String[] keys)
  {
    for(String key : keys)
    {
      boolean found = false;
      for(String k : m.keySet())
        if(k.equalsIgnoreCase(key))
          found = true;
      if(!found)
        m.put(key, 1);
    }
  }

  // not reported: one walk of the list
  public int total(List<Integer> l)
  {
    int t = 0;
    for(int x : l)
      t += x;
    return t;
  }
}
