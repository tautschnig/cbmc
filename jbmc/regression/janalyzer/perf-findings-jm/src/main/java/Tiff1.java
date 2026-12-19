import java.io.DataInput;
import java.io.IOException;
import java.util.HashMap;
import java.util.Map;

// J-M: a loop whose trip count is an unsigned 16-bit number read from the
// input (a count field of a binary format) holds at most 65,535 items; the
// finding states that bound and the bytes it saves at most.
public class Tiff1
{
  private final Map<Integer, Integer> fieldIndex = new HashMap<>();
  private final Map<Integer, String> names = new HashMap<>();
  private final Map<Integer, String> records = new HashMap<>();
  int numEntries;

  // The tag-to-index map of one TIFF IFD, its entry count kept in a field
  // (xmlgraphics-commons' TIFFDirectory.initialize: numEntries =
  // readUnsignedShort(stream))
  public void initialize(DataInput stream) throws IOException
  {
    numEntries = stream.readUnsignedShort();
    for(int i = 0; i < numEntries; i++)
    {
      int tag = stream.readUnsignedShort();
      fieldIndex.put(Integer.valueOf(tag), Integer.valueOf(i));
    }
  }

  // A count in a local
  public void names(DataInput in) throws IOException
  {
    int count = in.readUnsignedShort();
    for(int i = 0; i < count; i++)
      names.put(Integer.valueOf(in.readInt()), in.readUTF());
  }

  // Not bounded: a 32-bit count
  public void records(DataInput in) throws IOException
  {
    int count = in.readInt();
    for(int i = 0; i < count; i++)
      records.put(Integer.valueOf(in.readInt()), in.readUTF());
  }
}
