package q;

public class G extends p.F {
  // Overrides F.scale, which is public, and through it A.scale.
  public int scale(int x) {
    return 6 * x;
  }
}
