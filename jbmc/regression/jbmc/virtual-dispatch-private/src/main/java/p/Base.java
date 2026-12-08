package p;

public class Base {
  // Private: never overridden (JVMS 5.4.5); a virtual call of it always
  // selects it (JVMS 5.4.6).
  private int id() {
    return 1;
  }

  // invokevirtual p/Base.id, as the class file version is 55 (Java 11)
  public int callId() {
    return id();
  }
}
