#include <stdio.h>
#include <stdlib.h>

#include "command/command.h"
#include "common/usage.h"

static int cmd_version(int argc, const char **argv) {
  struct dep_command_options options = {0};
  argc                               = dep_command_options(argc, argv, &options);
  if (options.show_help) {
    const char *help_argv[] = {"help", "version", NULL};
    return cmd_help(2, help_argv);
  }
  printf("%s\n", DEP_VERSION);
  return 0;
}

void __attribute__((constructor)) cmd_version_setup(void) {
  struct cmd_struct *cmd = calloc(1, sizeof(struct cmd_struct));
  if (!cmd) {
    fprintf(stderr, "Failed to allocate memory for version command\n");
    return;
  }
  cmd->next                          = commands;
  cmd->fn                            = cmd_version;
  static const char *version_names[] = {"version", "v", NULL};
  cmd->name                          = version_names;
  cmd->display                       = "v(ersion)";
  cmd->description                   = "Show version information";
  cmd->help_text =
      "dep version - Show version information\n"
      "\n"
      "Usage:\n"
      "  dep version\n"
      "  dep v\n"
      "\n"
      "Description:\n"
      "  Print the version of dep and exit.\n"
      "\n"
      "  The global --version flag is dispatched to this command, so both\n"
      "  produce the exact same output.\n"
      "\n"
      "Examples:\n"
      "  dep version           # Show the version\n"
      "  dep --version         # Same, as a global flag\n"
      "  dep -V                # Same, short form\n";
  commands = cmd;
}
