#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "command/command.h"
#include "common/usage.h"
#include "erkkah/naett.h"
#include "rxi/microtar.h"

struct cmd_struct *commands = NULL;

int main(int argc, const char **argv) {
  int show_version = 0;

  argc = dep_global_options(argc, argv, &show_version);

  /* --version is nothing but another way of calling the version command */
  if (show_version) {
    static const char *version_argv[] = {"version", NULL};
    argv                              = version_argv;
    argc                              = 1;
  }

  if (argc < 1) {
    dep_print_global_usage();
    return 0;
  }

  /* Try to run command with args provided. */
  struct cmd_struct *cmd = commands;
  while (cmd) {
    const char **name = cmd->name;
    while (*name) {
      if (!strcmp(*name, argv[0])) {
        goto found;
      }
      name++;
    }
    cmd = cmd->next;
  }
found:

  if (cmd) {
    return cmd->fn(argc, argv);
  } else {
    fprintf(stderr, "Unknown command: %s\n", argv[0]);
    return 1;
  }

  return 0;
}
