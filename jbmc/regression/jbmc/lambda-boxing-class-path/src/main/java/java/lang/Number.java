package java.lang;

// A stand-in for the JDK's java.lang.Number on the class path, whose
// longValue gives a known result.
public abstract class Number
{
  public long longValue()
  {
    return 42;
  }
}
