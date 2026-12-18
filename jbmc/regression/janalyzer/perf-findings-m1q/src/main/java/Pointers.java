import java.util.ArrayList;
import java.util.List;

public class Pointers {
  static final class Context {
    String name;
    Context parent;
  }

  static final class Node {
    final String full;
    final String name;
    final Node next;

    Node(String full, String name, Node next) {
      this.full = full;
      this.name = name;
      this.next = next;
    }
  }

  private static String fullPath(Node tail, String segment) {
    if (tail == null) {
      StringBuilder sb = new StringBuilder(segment.length() + 1);
      sb.append('/');
      sb.append(segment);
      return sb.toString();
    }
    String rest = tail.full;
    StringBuilder sb = new StringBuilder(segment.length() + 1 + rest.length());
    sb.append('/');
    sb.append(segment);
    sb.append(rest);
    return sb.toString();
  }

  // Positive: each node keeps the full path of its suffix (the shape of
  // jackson-core's JsonPointer.forPath before 2.14).
  public static Node forPath(Context context) {
    Node tail = null;
    for (; context != null; context = context.parent) {
      tail = new Node(fullPath(tail, context.name), context.name, tail);
    }
    return tail;
  }

  // Positive: a snapshot of a growing builder per item.
  public static List<String> snapshots(String[] parts) {
    List<String> result = new ArrayList<>();
    StringBuilder sb = new StringBuilder();
    for (int i = 0; i < parts.length; i++) {
      sb.append(parts[i]);
      result.add(sb.toString());
    }
    return result;
  }

  // Positive: each prefix of a string.
  public static String[] prefixes(String s) {
    String[] result = new String[s.length()];
    for (int i = 0; i < s.length(); i++) {
      result[i] = s.substring(0, i + 1);
    }
    return result;
  }

  static final class Link {
    final String name;
    final Link parent;

    Link(String name, Link parent) {
      this.name = name;
      this.parent = parent;
    }
  }

  // Negative: the nodes share the prefix through a link to their parent.
  public static Link links(Context context) {
    Link tail = null;
    for (; context != null; context = context.parent) {
      tail = new Link(context.name, tail);
    }
    return tail;
  }

  // Negative: a new builder per item.
  public static List<String> labels(String[] parts) {
    List<String> result = new ArrayList<>();
    for (int i = 0; i < parts.length; i++) {
      StringBuilder sb = new StringBuilder();
      sb.append(parts[i]);
      sb.append(':');
      result.add(sb.toString());
    }
    return result;
  }

  private static void fail(String matched) {
    throw new IllegalArgumentException("unexpected token " + matched);
  }

  // Negative: a prefix copied only for the message of an exception.
  public static void matchToken(String expected, String input) {
    for (int i = 0; i < expected.length(); i++) {
      if (i >= input.length() || input.charAt(i) != expected.charAt(i)) {
        fail(expected.substring(0, i));
      }
    }
  }
}
