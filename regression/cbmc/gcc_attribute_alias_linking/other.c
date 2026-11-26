int target_function(int x)
{
  return x + 1;
}

int alias_function(int) __attribute__((alias("target_function")));

int target_object = 42;
extern int alias_object __attribute__((alias("target_object")));

// systemd's src/systemctl/fuzz-systemctl-parse-argv.c declares aliases of a
// static function
static int target_static(int x)
{
  return x - 1;
}

int alias_of_static(int) __attribute__((alias("target_static")));
