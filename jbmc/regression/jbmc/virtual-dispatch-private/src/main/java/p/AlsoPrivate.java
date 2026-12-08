package p;

public class AlsoPrivate extends Base {
  private int id() {
    return 4;
  }

  public int callOwnId() {
    return id();
  }
}
