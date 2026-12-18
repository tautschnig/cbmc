import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

// J-M on collections held by locals that are returned or passed on: only a
// collection that a field holds (directly, or through the caller or the
// callee one call away) outlives the call that fills it.
public class Transient1
{
  private final Map<Long, String> cache = new HashMap<>();
  private Map<Integer, String> current;

  // Transient: returned, and the only caller reads it (the object numbers of
  // one PDF object stream, as PDFBox's COSParser.parseObjectStream)
  public static Map<Long, String> objectNumbers(long[] numbers, String[] names)
  {
    Map<Long, String> result = new HashMap<>();
    for(int i = 0; i < numbers.length; i++)
      result.put(numbers[i], names[i]);
    return result;
  }

  public static int count(long[] numbers, String[] names)
  {
    return objectNumbers(numbers, names).size();
  }

  // Transient: passed to a callee that only reads it (the merged regions of
  // one sheet shift, as POI's HSSFSheet.removeMergedRegions(Collection))
  public static int shift(int[] regions)
  {
    List<Integer> removed = new ArrayList<>();
    for(int r : regions)
      removed.add(r);
    return sum(removed);
  }

  static int sum(List<Integer> values)
  {
    int s = 0;
    for(Integer v : values)
      s += v;
    return s;
  }

  // Kept: returned, and a caller stores it into a field
  public static Map<Integer, String> names(int[] ids, String[] names)
  {
    Map<Integer, String> result = new HashMap<>();
    for(int i = 0; i < ids.length; i++)
      result.put(ids[i], names[i]);
    return result;
  }

  public void load(int[] ids, String[] names)
  {
    current = names(ids, names);
  }

  // Kept: passed to a constructor that stores it into a field
  public static Holder wrap(long[] values)
  {
    List<Long> list = new ArrayList<>();
    for(long v : values)
      list.add(v);
    return new Holder(list);
  }

  // Kept: a field
  public void remember(long[] ids, String value)
  {
    for(long id : ids)
      cache.put(id, value);
  }

  // the classes below, so that they are loaded
  public static Object[] classes()
  {
    return new Object[] {new Holder(null)};
  }
}

class Holder
{
  private final List<Long> values;

  Holder(List<Long> values)
  {
    this.values = values;
  }

  int size()
  {
    return values.size();
  }
}
