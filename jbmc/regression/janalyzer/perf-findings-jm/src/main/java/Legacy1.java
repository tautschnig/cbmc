import java.util.Enumeration;
import java.util.Hashtable;
import java.util.Stack;
import java.util.Vector;

// The legacy methods of Vector, Stack and Hashtable (addElement,
// insertElementAt, removeElementAt, elementAt, elements, push, pop, ...)
// are operations of the collection table like their List and Map
// counterparts.
public class Legacy1
{
  private final Vector<Long> ids = new Vector<>();
  private final Stack<Long> pending = new Stack<>();

  // Positive (box): a boxed Long per item, appended with addElement
  public void collect(long[] values)
  {
    for(long v : values)
      ids.addElement(v);
  }

  // Positive (box): a boxed Long per item, pushed onto a Stack
  public void defer(long[] values)
  {
    for(long v : values)
      pending.push(v);
  }

  // Positive (box): insertElementAt, the element is the first argument
  // (and F7, an insertion at the front)
  public void prepend(long[] values)
  {
    for(long v : values)
      ids.insertElementAt(v, 0);
  }

  // F9: a removal at the front of a Vector per iteration
  public static long drain(Vector<Long> work)
  {
    long s = 0;
    while(!work.isEmpty())
    {
      s += work.firstElement();
      work.removeElementAt(0);
    }
    return s;
  }

  // F7: an insertion at the front of a Vector per item
  public static Vector<String> reverse(String[] items)
  {
    Vector<String> out = new Vector<>();
    for(String x : items)
      out.insertElementAt(x, 0);
    return out;
  }

  // Negative: elementAt is positional access in constant time
  public static long sum(Vector<Long> values)
  {
    long s = 0;
    for(int i = 0; i < values.size(); i++)
      s += values.elementAt(i);
    return s;
  }

  // Negative: Hashtable.elements() walks its values once
  public static int total(Hashtable<String, Integer> table)
  {
    int s = 0;
    for(Enumeration<Integer> e = table.elements(); e.hasMoreElements();)
      s += e.nextElement();
    return s;
  }

  // per-object: one object per item, kept in an array
  public static Object[] buttons(Object[] channels)
  {
    Object[] result = new Object[channels.length];
    for(int i = 0; i < channels.length; i++)
      result[i] = new Button(channels[i]);
    return result;
  }

  public static Object[] elements(int n)
  {
    Object[] result = new Object[n];
    for(int i = 0; i < n; i++)
      result[i] = new Element();
    return result;
  }

  public static Object[] slots(int n)
  {
    Object[] result = new Object[n];
    for(int i = 0; i < n; i++)
      result[i] = new Sized();
    return result;
  }

  // the classes below, so that they are loaded
  public static Object[] classes()
  {
    return new Object[] {new Builder()};
  }

  public static Object[] plain(int n)
  {
    Object[] result = new Object[n];
    for(int i = 0; i < n; i++)
      result[i] = new Plain();
    return result;
  }
}

// Negative (per-object): a Vector filled with addElement by the
// constructor and by other methods (jcsp's ActiveButton.vec, filled by
// add*EventChannel)
class Button
{
  private final Vector<Object> vec = new Vector<>();

  Button(Object channel)
  {
    if(channel != null)
      vec.addElement(channel);
  }

  public void addEventChannel(Object channel)
  {
    if(channel != null)
      vec.addElement(channel);
  }
}

// Negative (per-object): a Vector that another class fills with addElement
// (Cinderella's PGElement Vectors)
class Element
{
  final Vector<Object> children = new Vector<>();
}

class Builder
{
  static void link(Element parent, Object child)
  {
    parent.children.addElement(child);
  }
}

// Negative (per-object): a Vector grown by a method that the table does not
// describe (setSize adds null items)
class Sized
{
  private final Vector<Object> slots = new Vector<>();

  void reserve(int n)
  {
    slots.setSize(n);
  }
}

// Positive (per-object): a Vector per object that nothing fills
class Plain
{
  private final Vector<String> notes = new Vector<>();

  int count()
  {
    return notes.size();
  }
}
