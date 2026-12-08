package p;

// H, I, J and K are the example of transitive overriding in JVMS 5.4.5.
public class H {
  int value() {
    return 1;
  }

  public int callValue() {
    return value();
  }
}
