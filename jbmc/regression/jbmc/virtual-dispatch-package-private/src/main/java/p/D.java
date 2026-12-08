package p;

public class D extends q.C {
  // Overrides A.scale, which is declared in the same package, but not
  // C.scale, which is declared in package q.
  int scale(int x) {
    return 4 * x;
  }
}
