package q;

import p.AlsoPrivate;
import p.Base;
import p.SamePackage;

public class Main {
  public static void samePackage() {
    Base b = new SamePackage();
    assert b.callId() == 1;
  }

  public static void otherPackage() {
    Base b = new OtherPackage();
    assert b.callId() == 1;
  }

  public static void bothPrivate() {
    AlsoPrivate a = new AlsoPrivate();
    assert a.callId() == 1;
    assert a.callOwnId() == 4;
  }

  public static void check(int k) {
    switch (k) {
    case 0:
      samePackage();
      break;
    case 1:
      otherPackage();
      break;
    case 2:
      bothPrivate();
      break;
    }
  }
}
