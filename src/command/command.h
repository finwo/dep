struct cmd_struct {
  void        *next;
  const char **name;
  const char  *display;
  const char  *description;
  const char  *help_text;
  int (*fn)(int, const char **);
};

extern struct cmd_struct *commands;

int cmd_help(int argc, const char **argv);
