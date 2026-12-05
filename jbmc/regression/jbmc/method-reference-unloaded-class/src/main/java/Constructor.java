import java.util.ArrayList;

public class Constructor
{
  interface ListFactory
  {
    ArrayList<String> make();
  }

  // A constructor reference to a class that is not on the class path.
  public static void check()
  {
    ListFactory f = ArrayList::new;
    f.make();
    assert f != null;
  }
}
