import java.util.ArrayList;
import java.util.Collection;
import java.util.Iterator;
import java.util.List;

public class Recall1
{
  // the implementation of the List parameter is not known: a LinkedList
  // removes at the front at constant cost, an ArrayList does not
  public static int drain(List<Integer> work)
  {
    int s = 0;
    while(!work.isEmpty())
      s += work.remove(0);
    return s;
  }

  // the Collection parameter may be a list with linear contains
  public static List<String> minus(List<String> a, Collection<String> b)
  {
    List<String> out = new ArrayList<>();
    for(String x : a)
      if(!b.contains(x))
        out.add(x);
    return out;
  }

  // Iterator.remove (a method of the JDK without a model) is assumed not to
  // change the Collection parameter
  public static void removeAll(List<String> from, Collection<String> coll)
  {
    Iterator<String> it = from.iterator();
    while(it.hasNext())
      if(coll.contains(it.next()))
        it.remove();
  }
}
