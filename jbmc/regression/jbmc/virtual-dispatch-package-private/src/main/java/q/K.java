package q;

public class K extends p.J {
  // Overrides I.value, which is public, and through it H.value, but not
  // J.value, which has default access in package p.
  public int value() {
    return 4;
  }
}
