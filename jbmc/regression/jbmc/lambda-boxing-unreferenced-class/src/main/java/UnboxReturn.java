public class UnboxReturn
{
  interface ToLong<T>
  {
    long apply(T t);
  }

  static class Holder<T>
  {
    final T value;

    Holder(T value)
    {
      this.value = value;
    }

    T get()
    {
      return value;
    }
  }

  // The lambda for Holder::get implements long apply(Object): its argument is
  // the receiver of Holder.get, and it unboxes the Object that get returns
  // with Number.longValue.
  public static void check(Object x)
  {
    ToLong f = (ToLong<Holder<Long>>)Holder::get;
    f.apply(new Holder(x));
    assert f != null;
  }
}
