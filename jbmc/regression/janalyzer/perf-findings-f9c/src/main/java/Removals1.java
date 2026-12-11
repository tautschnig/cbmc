import java.util.ArrayList;
import java.util.Collection;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

public class Removals1
{
  private final List<Object> order = new ArrayList<>();
  private final Set<Object> members = new HashSet<>();
  private final ArrayList<String> queue = new ArrayList<>();

  // removes by value from the list: a search and a shift per call
  public boolean remove(Object o)
  {
    boolean removed = members.remove(o);
    order.remove(o);
    return removed;
  }

  // Positive: one removal by value per item, through remove(Object)
  // (Commons Collections' ListOrderedSet.removeAll, COLLECTIONS-407)
  public boolean removeAll(Collection<?> c)
  {
    boolean changed = false;
    for(Object o : c)
      changed |= remove(o);
    return changed;
  }

  private String takeFirst()
  {
    return queue.remove(0);
  }

  // Positive: a removal at the front per item, through takeFirst
  public int drain()
  {
    int n = 0;
    while(!queue.isEmpty())
      n += takeFirst().length();
    return n;
  }

  private void insertAt(int index, String s)
  {
    queue.add(index, s);
  }

  // Positive: an insertion at the front per item, through insertAt
  public void prependAll(String[] items)
  {
    for(String s : items)
      insertAt(0, s);
  }

  private String takeLast()
  {
    int size = queue.size();
    return queue.remove(size - 1);
  }

  // Negative: the callee removes the last item, which moves nothing
  public int drainFromEnd()
  {
    int n = 0;
    while(!queue.isEmpty())
      n += takeLast().length();
    return n;
  }

  // Negative: a removal from a hash set costs a constant
  public void forget(Object[] items)
  {
    for(Object o : items)
      dropMember(o);
  }

  private void dropMember(Object o)
  {
    members.remove(o);
  }

  // Negative: each iteration removes from another bag
  public static void removeFromEach(List<Removals1> bags, Object o)
  {
    for(Removals1 bag : bags)
      bag.remove(o);
  }

  private final StringBuilder line = new StringBuilder();

  private void writeLine(String s)
  {
    line.insert(0, s);
    System.out.println(line);
    line.setLength(0);
  }

  // Negative: the callee empties the builder it inserts into
  public void writeAll(String[] items)
  {
    for(String s : items)
      writeLine(s);
  }

  // Negative: the static initialiser of Names, which inserts at the front,
  // runs once, although its wrapper is called in every iteration
  public static int sum(int[] items)
  {
    int s = 0;
    for(int i : items)
      s += i * Names.COUNT;
    return s;
  }

  // J1, for the detector-only options: removeAll with a list argument
  // searches the list once per item of the receiver
  public static void removeListed(ArrayList<String> items, List<String> done)
  {
    items.removeAll(done);
  }
}

class Names
{
  static final ArrayList<String> LIST = new ArrayList<>();
  static int COUNT;
  static
  {
    for(String s : new String[] {"a", "b", "c"})
      LIST.add(0, s);
    COUNT = LIST.size();
  }
}
