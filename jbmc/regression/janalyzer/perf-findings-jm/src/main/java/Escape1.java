import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

// J-M per-object: an object allocated per iteration costs per item only if a
// holder keeps one per iteration (a collection insertion, an array store, a
// field of an object of the same iteration, a call that may keep it), not
// if it overwrites a local or a field of a longer-lived object.
public class Escape1
{
  private Counter last;
  private final List<Object> registry = new ArrayList<>();

  // Negative: the command-line loop assigns a new handler to one local; only
  // the last one is kept, passed on after the loop (metadata-extractor
  // 2.11.0's ProcessAllImagesInFolderUtility.main)
  public static void main(String[] args)
  {
    Handler handler = null;
    for(int i = 0; i < args.length; i++)
    {
      String arg = args[i];
      if(arg.equals("--text"))
        handler = new TextHandler();
      else if(arg.equals("--markdown"))
        handler = new MarkdownHandler();
    }
    process(args, handler);
  }

  static void process(String[] files, Handler handler)
  {
    for(String file : files)
      handler.handle(file);
  }

  // Negative: the object does not outlive its iteration
  public static int sizes(String[] names)
  {
    int s = 0;
    for(String n : names)
    {
      Counter c = new Counter();
      s += c.count() + n.length();
    }
    return s;
  }

  // Negative: a field of this object, overwritten in each iteration
  public void track(String[] names)
  {
    for(String n : names)
      last = new Counter();
  }

  // Positive: inserted into a collection in each iteration
  public static List<Counter> all(String[] names)
  {
    List<Counter> result = new ArrayList<>();
    for(String n : names)
      result.add(new Counter());
    return result;
  }

  // Positive: stored into an array in each iteration
  public static Counter[] array(int n)
  {
    Counter[] result = new Counter[n];
    for(int i = 0; i < n; i++)
      result[i] = new Counter();
    return result;
  }

  // Positive: stored into a field of an object of the same iteration
  public static Node chain(String[] names)
  {
    Node head = null;
    for(String n : names)
    {
      Node node = new Node();
      node.counter = new Counter();
      node.next = head;
      head = node;
    }
    return head;
  }

  // Positive: passed to a method that may keep it, in each iteration
  public void register(String[] names)
  {
    for(String n : names)
      keep(new Counter());
  }

  void keep(Object o)
  {
    registry.add(o);
  }

  // Positive: a method of the new object registers it with its parent, in
  // each iteration (XML Calabash's XChoose.instantiate: new XWhen(...),
  // whose instantiate calls parent.addStep(this))
  public void steps(String[] names)
  {
    for(String n : names)
    {
      Step step = new Step(this);
      step.instantiate();
    }
  }

  void addStep(Step step)
  {
    registry.add(step);
  }
}

class Step
{
  private final Escape1 parent;
  private final List<String> inputs = new ArrayList<>();

  Step(Escape1 parent)
  {
    this.parent = parent;
  }

  void instantiate()
  {
    parent.addStep(this);
  }

  int count()
  {
    return inputs.size();
  }

  // Positive: as Escape1.steps, where the method passes the object on as a
  // class two levels up (XML Calabash's XCompoundStep.instantiate calls
  // parent.addStep(this) with an XStep parameter)
  static List<Object> children(Escape1 parent, String[] names)
  {
    List<Object> all = new ArrayList<>();
    for(String n : names)
    {
      ChildStep step = new ChildStep(parent);
      step.enroll(all);
    }
    return all;
  }
}

class ChildStep extends Step
{
  ChildStep(Escape1 parent)
  {
    super(parent);
  }

  void enroll(List<Object> all)
  {
    all.add(this);
  }
}

interface Handler
{
  void handle(String file);
}

class TextHandler implements Handler
{
  public void handle(String file)
  {
  }
}

// a HashMap per handler, filled with one entry by the constructor
class MarkdownHandler implements Handler
{
  private final Map<String, String> extensions = new HashMap<>();

  MarkdownHandler()
  {
    extensions.put("jpeg", "jpg");
  }

  public void handle(String file)
  {
  }
}

// an ArrayList per counter that nothing fills
class Counter
{
  private final List<String> seen = new ArrayList<>();

  int count()
  {
    return seen.size();
  }
}

class Node
{
  Counter counter;
  Node next;
}
