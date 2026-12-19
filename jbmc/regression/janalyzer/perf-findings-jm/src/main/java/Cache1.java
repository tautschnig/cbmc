import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

// J-M box: values that are provably in the Integer cache (-128 to 127) are
// not boxed per item: Integer.valueOf, Short.valueOf and Long.valueOf return
// shared objects for them.
public class Cache1
{
  private final List<Integer> tags = new ArrayList<>();
  private final List<Integer> codes = new ArrayList<>();
  private final Map<String, Integer> levels = new HashMap<>();
  private final List<Integer> sizes = new ArrayList<>();
  private final List<Integer> counts = new ArrayList<>();

  // Negative: Java release numbers no larger than the runtime's (Tomcat
  // 10.1.62's AbstractInputStreamJar.populateMrMap)
  public static Map<String, Integer> releases(String[] names)
  {
    int targetVersion = Runtime.version().feature();
    Map<String, Integer> mrVersions = new HashMap<>();
    for(int i = 0; i < names.length; i++)
    {
      Release release = Release.parse(names[i]);
      if(release != null && release.isValid())
      {
        if(release.version <= targetVersion)
        {
          Integer mapped = mrVersions.get(release.name);
          if(mapped == null)
            mrVersions.put(release.name, Integer.valueOf(release.version));
          else if(release.version > mapped.intValue())
            mrVersions.put(release.name, Integer.valueOf(release.version));
        }
      }
    }
    return mrVersions;
  }

  // Negative: the same with Tomcat 9.0.124's
  // JreCompat.jarFileRuntimeMajorVersion()
  public static Map<String, Integer> releases9(String[] names)
  {
    int targetVersion = Compat.getInstance().jarFileRuntimeMajorVersion();
    Map<String, Integer> mrVersions = new HashMap<>();
    for(int i = 0; i < names.length; i++)
    {
      Release release = Release.parse(names[i]);
      if(release != null && release.version <= targetVersion)
        mrVersions.put(release.name, Integer.valueOf(release.version));
    }
    return mrVersions;
  }

  // Negative: bytes of the input
  public void bytes(byte[] data)
  {
    for(int i = 0; i < data.length; i++)
      tags.add(Integer.valueOf(data[i]));
  }

  // Negative: values below a constant bound under 128
  public void small(int[] values)
  {
    for(int v : values)
    {
      if(v < 100)
        codes.add(Integer.valueOf(v));
    }
  }

  // Negative: a constant value with a key from the input
  public void level(String[] names)
  {
    for(String n : names)
      levels.put(n, Integer.valueOf('x'));
  }

  // Positive: a bound of 1000 does not keep values in the cache
  public void large(int[] values)
  {
    for(int v : values)
    {
      if(v < 1000)
        sizes.add(Integer.valueOf(v));
    }
  }

  // Positive: the box is outside the guarded block
  public void unguarded(int[] values)
  {
    int small = 0;
    for(int v : values)
    {
      if(v < 10)
        ++small;
      counts.add(Integer.valueOf(v));
    }
  }

  // Negative: the release number read through an accessor (Tomcat
  // 11.0.29's populateMrMap, where MultiReleaseInfo is a record)
  public static Map<String, Integer> releases11(String[] names)
  {
    int targetVersion = Runtime.version().feature();
    Map<String, Integer> mrVersions = new HashMap<>();
    for(int i = 0; i < names.length; i++)
    {
      Release release = Release.parse(names[i]);
      if(release != null && release.version() <= targetVersion)
        mrVersions.put(release.name, Integer.valueOf(release.version()));
    }
    return mrVersions;
  }
}

class Release
{
  final String name;
  final int version;

  Release(String name, int version)
  {
    this.name = name;
    this.version = version;
  }

  static Release parse(String name)
  {
    int slash = name.indexOf('/');
    if(slash < 0)
      return null;
    return new Release(
      name.substring(slash + 1), Integer.parseInt(name.substring(0, slash)));
  }

  boolean isValid()
  {
    return version > 8;
  }

  int version()
  {
    return version;
  }
}

class Compat
{
  private static final Compat instance = new Compat();

  static Compat getInstance()
  {
    return instance;
  }

  int jarFileRuntimeMajorVersion()
  {
    return 8;
  }
}
