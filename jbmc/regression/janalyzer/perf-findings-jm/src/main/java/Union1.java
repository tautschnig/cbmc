import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.ArrayList;
import java.util.List;

// The detector-only options of the memory classes on JVM bytecode: a boxed
// number stored per item (J-M), each prefix of a string kept (M1q), a file
// read whole and passed over once (M1r), a JDK bulk operation (J1) and a
// search per item (F6), which only the loop detectors report.
public class Union1
{
  // J-M (box): a boxed Integer per element of a returned list
  public static List<Integer> lengths(String[] words)
  {
    List<Integer> result = new ArrayList<>();
    for(String w : words)
      result.add(Integer.valueOf(w.length()));
    return result;
  }

  // M1q: each prefix of a string, kept in a returned list
  public static List<String> prefixes(String s)
  {
    List<String> result = new ArrayList<>();
    for(int i = 0; i < s.length(); i++)
      result.add(s.substring(0, i + 1));
    return result;
  }

  // M1r: the whole file, then one forward pass over its bytes
  public static int countLines(String path) throws IOException
  {
    byte[] data = Files.readAllBytes(Paths.get(path));
    int lines = 0;
    for(int i = 0; i < data.length; i++)
    {
      if(data[i] == '\n')
        ++lines;
    }
    return lines;
  }

  // J1: a JDK bulk operation that searches a list per item
  public static void drop(ArrayList<String> a, List<String> b)
  {
    a.removeAll(b);
  }

  // F6: a search per item
  public static int search(List<String> a, String[] b)
  {
    int found = 0;
    for(String s : b)
    {
      if(a.contains(s))
        ++found;
    }
    return found;
  }

  public static void main(String[] args) throws IOException
  {
    countLines(args[0]);
  }
}
