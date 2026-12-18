import java.util.HashMap;
import java.util.Hashtable;
import java.util.Map;

// J-M on constant tables: maps whose keys and values are all constants,
// filled once (in a constructor that a singleton calls or in an
// initialiser method), are not items of the input.
public class Tables1
{
  // a singleton that builds each table once (freehep-graphics2d's Lookup)
  private static Tables1 instance;
  private final Latin latin = new Latin();

  public static Tables1 getInstance()
  {
    if(instance == null)
      instance = new Tables1();
    return instance;
  }

  // the classes below, so that they are loaded
  public static Object[] classes()
  {
    return new Object[] {new Latin(), new CsvLiterals(), new Lexer(),
                         new Registry()};
  }
}

// Negative: a character table whose keys are literals and whose values are
// boxes of constants (freehep-graphics2d 2.4's ISOLatin(), PDFLatin(), ...:
// 256 such puts each)
class Latin
{
  private final Hashtable<Character, String> unicodeToName = new Hashtable<>();
  private final Hashtable<String, Integer> nameToEnc = new Hashtable<>();

  @SuppressWarnings("deprecation")
  public Latin()
  {
    unicodeToName.put(new Character('A'), "A");
    nameToEnc.put("A", new Integer(65));
    nameToEnc.put("B", new Integer(66));
    nameToEnc.put("Aacute", new Integer(193));
    nameToEnc.put("ydieresis", new Integer(255));
  }

  public Integer encoding(String name)
  {
    return nameToEnc.get(name);
  }
}

// Negative: an initialiser method of constant puts (texparserlib's
// DataToolSty.initCsvLiteralMap(): code points as boxed keys, literals as
// values)
class CsvLiterals
{
  private HashMap<Integer, String> csvLiteralMap;

  protected void initCsvLiteralMap()
  {
    csvLiteralMap = new HashMap<Integer, String>();
    csvLiteralMap.put(Integer.valueOf('\\'), "\\textbackslash");
    csvLiteralMap.put(Integer.valueOf('#'), "\\#");
    csvLiteralMap.put(Integer.valueOf('$'), "\\$");
    csvLiteralMap.put(Integer.valueOf(0x2014), "\\textemdash");
    csvLiteralMap.put(Integer.valueOf(0x2013), String.valueOf(8211));
  }

  public String literal(int cp)
  {
    return csvLiteralMap.get(cp);
  }
}

// One finding with the count of sites: the literal table of an ANTLR 2
// generated lexer (Groovy's, GlueGen's), a new key object per literal and a
// box of a constant as its value
class Lexer
{
  private final Hashtable<HashString, Integer> literals = new Hashtable<>();

  @SuppressWarnings("deprecation")
  public Lexer()
  {
    literals.put(new HashString("as"), new Integer(110));
    literals.put(new HashString("def"), new Integer(111));
    literals.put(new HashString("in"), new Integer(112));
    literals.put(new HashString("trait"), new Integer(113));
  }

  public Integer token(String text)
  {
    return literals.get(new HashString(text));
  }
}

class HashString
{
  private final String text;

  HashString(String text)
  {
    this.text = text;
  }

  @Override
  public boolean equals(Object o)
  {
    return o instanceof HashString && ((HashString)o).text.equals(text);
  }

  @Override
  public int hashCode()
  {
    return text.hashCode();
  }
}

// Positives: boxes of values that come from the input
class Registry
{
  private final Map<Integer, String> byCode = new HashMap<>();
  private final Map<String, Long> byName = new HashMap<>();

  // once per call of a public method into a field
  public void register(int code, String name)
  {
    byCode.put(Integer.valueOf(code), name);
  }

  // in a loop over the input
  public void index(String[] names, long[] ids)
  {
    for(int i = 0; i < names.length; i++)
      byName.put(names[i], Long.valueOf(ids[i]));
  }

  // the same map twice in one loop: one finding with the count of sites
  public void both(String[] names, long[] ids)
  {
    for(int i = 0; i < names.length; i++)
    {
      byName.put(names[i], Long.valueOf(ids[i]));
      byName.put(names[i] + "/", Long.valueOf(-ids[i]));
    }
  }
}
