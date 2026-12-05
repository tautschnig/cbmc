public class LvtTest
{
  public static void check(int x)
  {
    if(x > 1000 || x < -1000)
      return;
    int y = lvt_mismatch.f(x);
    assert y == x + 2;
  }

  public static void checkWrong(int x)
  {
    if(x > 1000 || x < -1000)
      return;
    int y = lvt_mismatch.f(x);
    assert y == x + 1;
  }
}
