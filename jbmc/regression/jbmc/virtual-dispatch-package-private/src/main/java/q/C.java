package q;

public class C extends p.A {
  // Declared in another package than p.A.scale: does not override it.
  int scale(int x) {
    return 3 * x;
  }

  public int callScaleInC(int x) {
    return scale(x);
  }
}
