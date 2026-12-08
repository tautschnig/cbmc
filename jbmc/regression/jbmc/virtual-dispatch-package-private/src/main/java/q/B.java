package q;

public class B extends p.A {
  // A static method never overrides an instance method.
  static int scale(int x) {
    return 2 * x;
  }
}
