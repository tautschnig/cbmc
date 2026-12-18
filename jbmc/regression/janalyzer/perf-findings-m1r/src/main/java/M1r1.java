import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.Collections;
import java.util.List;

public class M1r1 {
  // The whole file as lines, then one pass over them.
  public static long countWords(String name) throws IOException {
    List<String> lines = Files.readAllLines(Paths.get(name));
    long words = 0;
    for (String line : lines)
      words += line.length();
    return words;
  }

  // The whole file as bytes, then one pass with an index.
  public static long countLines(String name) throws IOException {
    byte[] data = Files.readAllBytes(Paths.get(name));
    long n = 0;
    for (int i = 0; i < data.length; ++i)
      if (data[i] == 10)
        n++;
    return n;
  }

  // Sorted: the whole input is needed.
  public static String first(String name) throws IOException {
    List<String> lines = Files.readAllLines(Paths.get(name));
    Collections.sort(lines);
    return lines.isEmpty() ? "" : lines.get(0);
  }

  // Two passes over the lines.
  public static long twice(String name) throws IOException {
    List<String> lines = Files.readAllLines(Paths.get(name));
    long total = 0;
    for (String line : lines)
      total += line.length();
    for (String line : lines)
      total -= line.isEmpty() ? 1 : 0;
    return total;
  }

  // A configuration file at a constant path.
  public static int settings() throws IOException {
    List<String> lines = Files.readAllLines(Paths.get("/etc/example.conf"));
    int keys = 0;
    for (String line : lines)
      if (line.indexOf('=') >= 0)
        keys++;
    return keys;
  }

  public static void main(String[] args) throws IOException {
    System.out.println(
        countWords(args[0]) + countLines(args[1]) + first(args[0]) +
        twice(args[0]) + settings());
  }
}
