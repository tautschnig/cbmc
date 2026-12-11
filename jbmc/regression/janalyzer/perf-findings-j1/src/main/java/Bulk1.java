import java.util.AbstractCollection;
import java.util.AbstractList;
import java.util.ArrayList;
import java.util.Collection;
import java.util.HashSet;
import java.util.Iterator;
import java.util.List;
import java.util.Set;

public class Bulk1
{
  private final Set<String> entries = new HashSet<>();

  private Collection<String> copies(Collection<String> values)
  {
    Collection<String> result = new ArrayList<>(values.size());
    for(String v : values)
      result.add(v + "=");
    return result;
  }

  // Positive: AbstractSet.removeAll calls contains of the list argument for
  // each item of the set (Guava's LinkedHashMultimap, guava-1013); the
  // argument's kind comes from what `copies` returns
  public void removeValues(Collection<String> values)
  {
    entries.removeAll(copies(values));
  }

  // Positive: retainAll with a List parameter
  public static void keep(ArrayList<String> a, List<String> b)
  {
    a.retainAll(b);
  }

  // Positive: containsAll on a list searches it once per item
  public static boolean all(ArrayList<String> a, Collection<String> b)
  {
    return a.containsAll(b);
  }

  // Negative: the argument is a hash set
  public static void removeSet(ArrayList<String> a, List<String> b)
  {
    a.removeAll(new HashSet<>(b));
  }

  // Negative (default mode): the argument's implementation is not known
  public static void removeAny(ArrayList<String> a, Collection<String> b)
  {
    a.removeAll(b);
  }

  // the classes below, so that they are loaded
  public static Object[] views()
  {
    return new Object[] {new Values(), new IndexedValues(),
                         new Wrapper<String>(), new ReadOnly<String>()};
  }

  // Negative: a method that delegates to the operation of the same name
  public static boolean containsAll(ArrayList<String> a, Collection<String> b)
  {
    return a.containsAll(b);
  }

  // Positive: a method of the same name that does not pass its argument on
  // (Guava's LinkedHashMultimap.SetDecorator.removeAll, guava-1013)
  public boolean removeAll(Collection<String> values)
  {
    return entries.removeAll(copies(values));
  }
}

// Positive: a view that inherits AbstractCollection.contains (a walk of the
// iterator) and containsAll (Commons Collections' MultiValueMap.Values,
// COLLECTIONS-429; Guava's StandardTable.Values, guava-1085)
class Values extends AbstractCollection<Integer>
{
  private final List<Integer> items = new ArrayList<>();

  public Iterator<Integer> iterator()
  {
    return items.iterator();
  }

  public int size()
  {
    return items.size();
  }
}

// Negative: the view has its own contains
class IndexedValues extends AbstractCollection<Integer>
{
  private final Set<Integer> items = new HashSet<>();

  public Iterator<Integer> iterator()
  {
    return items.iterator();
  }

  public int size()
  {
    return items.size();
  }

  public boolean contains(Object o)
  {
    return items.contains(o);
  }
}

// Positive: a wrapper of an ArrayList that inherits removeIf, removeAll,
// retainAll and removeRange, which remove one item at a time through
// remove(int) (Gson's NonNullElementWrapperList, gson-3115 and gson-3157)
class Wrapper<E> extends AbstractList<E>
{
  private final ArrayList<E> delegate = new ArrayList<>();

  public E get(int index)
  {
    return delegate.get(index);
  }

  public int size()
  {
    return delegate.size();
  }

  public void add(int index, E e)
  {
    delegate.add(index, e);
  }

  public E remove(int index)
  {
    return delegate.remove(index);
  }

  public void clear()
  {
    delegate.clear();
  }
}

// Negative: a read-only list (AbstractList.remove(int) throws)
class ReadOnly<E> extends AbstractList<E>
{
  private final ArrayList<E> delegate = new ArrayList<>();

  public E get(int index)
  {
    return delegate.get(index);
  }

  public int size()
  {
    return delegate.size();
  }
}
