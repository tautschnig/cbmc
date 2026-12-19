// an installed header of a library
struct handle
{
  char kind;
  long id;
  char flag;
  long offset;
  char mark;
  long length;
  struct handle *next;
};

// aircrack-ng's station.h is installed, but no installed library takes
// ST_info
struct station
{
  char power;
  long first_seen;
  char channel;
  long last_seen;
  char encryption;
  long packets;
  struct station *next;
};
