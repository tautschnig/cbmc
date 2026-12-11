#include <sys/socket.h>

#include <stddef.h>

// a line from a socket, one byte at a time
size_t read_line(int sock, char *buffer, size_t size)
{
  size_t i = 0;
  char c;
  while(i + 1 < size && recv(sock, &c, 1, 0) == 1)
  {
    buffer[i++] = c;
    if(c == '\n')
      break;
  }
  buffer[i] = 0;
  return i;
}

// a reply to a client, one byte at a time
void send_reply(int client, const char *reply, size_t length)
{
  for(size_t i = 0; i < length; i++)
    send(client, &reply[i], 1, 0);
}
