int run(int, char *[]);

#ifdef __GNUC__
// as in systemd's src/core/executor.c
int main(int argc, char *argv[]) __attribute__((alias("run")));
#else
int main(int argc, char *argv[])
{
  return run(argc, argv);
}
#endif
