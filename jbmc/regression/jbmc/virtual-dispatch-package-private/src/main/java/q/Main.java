package q;

import p.A;
import p.D;
import p.E;
import p.H;
import p.J;

public class Main {
  public static void staticMethod(int x) {
    A a = new B();
    assert a.callScale(x) == x;
  }

  public static void otherPackage(int x) {
    A a = new C();
    assert a.callScale(x) == x;
  }

  public static void samePackage(int x) {
    A a = new D();
    assert a.callScale(x) == 4 * x;
  }

  public static void samePackageCalledFromOtherPackage(int x) {
    C c = new D();
    assert c.callScaleInC(x) == 3 * x;
  }

  public static void inherited(int x) {
    A a = new E();
    assert a.callScale(x) == x;
  }

  public static void transitive(int x) {
    A a = new G();
    assert a.callScale(x) == 6 * x;
  }

  public static void transitiveThroughPublic() {
    H h = new K();
    assert h.callValue() == 4;
  }

  public static void notTransitive() {
    J j = new K();
    assert j.callValueInJ() == 3;
  }

  public static void check(int k, int x) {
    switch (k) {
    case 0:
      staticMethod(x);
      break;
    case 1:
      otherPackage(x);
      break;
    case 2:
      samePackage(x);
      break;
    case 3:
      samePackageCalledFromOtherPackage(x);
      break;
    case 4:
      inherited(x);
      break;
    case 5:
      transitive(x);
      break;
    case 6:
      transitiveThroughPublic();
      break;
    case 7:
      notTransitive();
      break;
    }
  }
}
