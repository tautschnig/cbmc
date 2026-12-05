import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.HashSet;
import java.util.LinkedList;
import java.util.List;
import java.util.Set;

public class Collections1
{
  // F7: a search (contains) and an append per item, on the same list
  public static List<Integer> dedup(int[] in)
  {
    List<Integer> out = new ArrayList<>();
    for(int x : in)
      if(!out.contains(x))
        out.add(x);
    return out;
  }

  // not reported: the same with a hash set
  public static Set<Integer> dedupSet(int[] in)
  {
    Set<Integer> out = new HashSet<>();
    for(int x : in)
      out.add(x);
    return out;
  }

  // F9: removal at the front of an ArrayList
  public static int drain(ArrayList<Integer> work)
  {
    int s = 0;
    while(!work.isEmpty())
      s += work.remove(0);
    return s;
  }

  // not reported: removal at the front of a deque
  public static int drainDeque(ArrayDeque<Integer> work)
  {
    int s = 0;
    while(!work.isEmpty())
      s += work.pollFirst();
    return s;
  }

  // F9: a removal by value per item
  public static List<String> subtract(List<String> a, List<String> b)
  {
    ArrayList<String> result = new ArrayList<>(a);
    for(String x : b)
      result.remove(x);
    return result;
  }

  // F6: LinkedList.get(i) in an index loop
  public static long sumLinked(LinkedList<Integer> l)
  {
    long s = 0;
    for(int i = 0; i < l.size(); i++)
      s += l.get(i);
    return s;
  }

  // F6: a search of a list the loop does not change, per item
  public static int common(String[] a, ArrayList<String> b)
  {
    int n = 0;
    for(String x : a)
      if(b.contains(x))
        n++;
    return n;
  }

  // F7: insertion at the front of an ArrayList
  public static List<Integer> reverse(int[] in)
  {
    ArrayList<Integer> out = new ArrayList<>();
    for(int x : in)
      out.add(0, x);
    return out;
  }

  // F9: a removal at an index in a filtering loop moves the items after it
  public static void dropNegative(ArrayList<Integer> l)
  {
    int i = 0;
    while(i < l.size())
    {
      if(l.get(i) < 0)
        l.remove(i);
      else
        i++;
    }
  }

  // not reported: a backward walk removes the last item in the common case
  public static void dropNegativeBackward(ArrayList<Integer> l)
  {
    for(int i = l.size() - 1; i >= 0; i--)
      if(l.get(i) < 0)
        l.remove(i);
  }

  // not reported: removal of the last item
  public static int pop(ArrayList<Integer> work)
  {
    int s = 0;
    while(!work.isEmpty())
      s += work.remove(work.size() - 1);
    return s;
  }
}
