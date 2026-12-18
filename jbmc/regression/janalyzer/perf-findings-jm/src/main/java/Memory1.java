import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Iterator;
import java.util.LinkedList;
import java.util.List;
import java.util.Map;
import java.util.Set;

// J-M: memory overhead per item in JVM collections (Mitchell and Sevitsky,
// OOPSLA 2007). Each method stores items in a loop over its arguments (or,
// where noted, once per call of a public method).
public class Memory1
{
  private final Map<Long, String> byId = new HashMap<>();
  private final Map<String, Set<String>> index = new HashMap<>();
  private final Map<List<Object>, String> pairs = new HashMap<>();
  private final Map<Key, String> keyed = new HashMap<>();
  private final Map<List<Object>, String> compact = new HashMap<>();
  private final List<String> log = new LinkedList<>();
  private final LinkedList<String> queue = new LinkedList<>();
  private final List<String> edited = new LinkedList<>();
  private final List<String> names = new ArrayList<>();
  private final Map<Long, String> registry = new HashMap<>();

  // Positive (box): a boxed Long key per record of a HashMap
  public void boxedKeys(long[] ids, String[] values)
  {
    for(int i = 0; i < ids.length; i++)
      byId.put(ids[i], values[i]);
  }

  // Positive (box): a boxed Integer per element of a returned list
  public static List<Integer> boxedList(int[] values)
  {
    List<Integer> result = new ArrayList<>();
    for(int v : values)
      result.add(v);
    return result;
  }

  // Negative: a primitive array
  public static int[] primitive(int[] values)
  {
    int[] result = new int[values.length];
    for(int i = 0; i < values.length; i++)
      result[i] = values[i] * 2;
    return result;
  }

  // Negative: the keys are boxed by the caller, not here
  public void existingKeys(Long[] ids, String[] values)
  {
    for(int i = 0; i < ids.length; i++)
      byId.put(ids[i], values[i]);
  }

  // Positive (nested): a HashSet per key, by computeIfAbsent
  public void nested(String[] keys, String[] values)
  {
    for(int i = 0; i < keys.length; i++)
      index.computeIfAbsent(keys[i], k -> new HashSet<>()).add(values[i]);
  }

  // Positive (nested): a HashSet per key, by get and put
  public void nestedPut(String[] keys, String[] values)
  {
    for(int i = 0; i < keys.length; i++)
    {
      Set<String> s = index.get(keys[i]);
      if(s == null)
      {
        s = new HashSet<>();
        index.put(keys[i], s);
      }
      s.add(values[i]);
    }
  }

  // Positive (tuple): a two-element Arrays.asList as the key per record
  public void tupleKeys(int[] levels, Object[] vertices, String[] values)
  {
    for(int i = 0; i < levels.length; i++)
      pairs.put(Arrays.asList(levels[i], vertices[i]), values[i]);
  }

  // Negative: a key class with two fields
  public void classKeys(int[] levels, Object[] vertices, String[] values)
  {
    for(int i = 0; i < levels.length; i++)
      keyed.put(new Key(levels[i], vertices[i]), values[i]);
  }

  // Negative: List.of of two items is a class with two fields
  public void listOfKeys(Object[] a, Object[] b, String[] values)
  {
    for(int i = 0; i < a.length; i++)
      compact.put(List.of(a[i], b[i]), values[i]);
  }

  // Positive (linked-list): a LinkedList that is only appended to and
  // iterated
  public void append(String[] lines)
  {
    for(String line : lines)
      log.add(line);
  }

  public int total()
  {
    int n = 0;
    for(String s : log)
      n += s.length();
    return n;
  }

  // Negative: a LinkedList used as a queue (removals at the front)
  public void enqueue(String[] lines)
  {
    for(String line : lines)
      queue.add(line);
  }

  public String next()
  {
    return queue.poll();
  }

  // Negative: a LinkedList whose iterator removes items
  public void collect(String[] lines)
  {
    for(String line : lines)
      edited.add(line);
  }

  public void prune()
  {
    for(Iterator<String> it = edited.iterator(); it.hasNext();)
    {
      if(it.next().isEmpty())
        it.remove();
    }
  }

  // Positive (number-text): numbers kept as text per element
  public static List<String> numbers(int[] values)
  {
    List<String> result = new ArrayList<>();
    for(int v : values)
      result.add(String.valueOf(v));
    return result;
  }

  // Negative: enumeration names and literals are shared strings
  public void states(Thread.State[] states)
  {
    for(Thread.State s : states)
    {
      names.add(s.name());
      names.add("ACTIVE");
    }
  }

  // Positive (box, per call): one boxed key per call of a public method into
  // a field
  public void register(long id, String name)
  {
    registry.put(id, name);
  }

  // Negative: a private method is not called per request
  private void registerPrivately(long id, String name)
  {
    registry.put(id, name);
  }

  // Small (with the size gating): three items per call
  public void three(String value)
  {
    for(int i = 0; i < 3; i++)
      byId.put(1000L + i, value);
  }

  // the classes below, so that they are loaded
  public static Object[] classes()
  {
    return new Object[] {new Records(), new Item("a"), new Tagged("b"),
                         new Exposed("c"), Codes.NAMES, new Labelled("d")};
  }
}

class Key
{
  final int level;
  final Object vertex;

  Key(int level, Object vertex)
  {
    this.level = level;
    this.vertex = vertex;
  }

  @Override
  public boolean equals(Object o)
  {
    return o instanceof Key && ((Key)o).level == level &&
           ((Key)o).vertex == vertex;
  }

  @Override
  public int hashCode()
  {
    return 31 * level + vertex.hashCode();
  }
}

// Positive (per-object): a HashMap per Item, filled with one entry by the
// constructor
class Item
{
  private final Map<String, String> attributes = new HashMap<>();

  Item(String name)
  {
    attributes.put("name", name);
  }

  String name()
  {
    return attributes.get("name");
  }
}

// Negative: the list is filled by a method that callers call per tag
class Tagged
{
  private final List<String> tags = new ArrayList<>();

  Tagged(String name)
  {
  }

  void tag(String t)
  {
    tags.add(t);
  }
}

// Negative (default mode): the map is passed out by a getter
class Exposed
{
  private final Map<String, String> properties = new HashMap<>();

  Exposed(String name)
  {
  }

  Map<String, String> properties()
  {
    return properties;
  }
}

class Records
{
  static List<Item> items(String[] names)
  {
    List<Item> result = new ArrayList<>();
    for(String n : names)
      result.add(new Item(n));
    return result;
  }

  static List<Tagged> tagged(String[] names)
  {
    List<Tagged> result = new ArrayList<>();
    for(String n : names)
      result.add(new Tagged(n));
    return result;
  }

  static List<Exposed> exposed(String[] names)
  {
    List<Exposed> result = new ArrayList<>();
    for(String n : names)
      result.add(new Exposed(n));
    return result;
  }

  // Positive (linked-list, recall mode only): a returned LinkedList; its
  // callers may use it as a queue
  static List<String> copy(String[] lines)
  {
    List<String> result = new LinkedList<>();
    for(String line : lines)
      result.add(line);
    return result;
  }

  // A J1 bulk operation, for the detector-only tests
  static void drop(ArrayList<String> a, List<String> b)
  {
    a.removeAll(b);
  }

  // An F6 search per item, for the detector-only tests
  static int search(List<String> a, String[] b)
  {
    int found = 0;
    for(String s : b)
    {
      if(a.contains(s))
        ++found;
    }
    return found;
  }

  // Positive (per-object): an ArrayList per object that is never filled
  static List<Labelled> labelled(String[] names)
  {
    List<Labelled> result = new ArrayList<>();
    for(String n : names)
      result.add(new Labelled(n));
    return result;
  }
}

class Labelled
{
  private final List<String> labels = new ArrayList<>();

  Labelled(String name)
  {
  }

  int count()
  {
    return labels.size();
  }
}

// Negative: a static initialiser runs once (a constant table)
class Codes
{
  static final Map<Integer, String> NAMES = new HashMap<>();

  static
  {
    for(Thread.State s : Thread.State.values())
      NAMES.put(s.ordinal() + 1000, s.name());
  }
}
