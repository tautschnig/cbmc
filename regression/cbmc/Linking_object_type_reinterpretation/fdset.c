// krb5's src/lib/rpc/rpc_commondata.c, without feature macros: glibc's fd_set
// then has the member __fds_bits.
typedef struct
{
  long __fds_bits[16];
} fd_set;

fd_set svc_fdset;

int fd_is_set(int fd)
{
  return (svc_fdset.__fds_bits[fd / 64] & (1L << (fd % 64))) != 0;
}
