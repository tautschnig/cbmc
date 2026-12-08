package p;

public class A {
  // Default (package) access: only methods declared in package p can
  // override it (JVMS 5.4.5).
  int scale(int x) {
    return x;
  }

  public int callScale(int x) {
    return scale(x);
  }
}
