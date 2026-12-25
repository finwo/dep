#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "command/command.h"
#include "common/usage.h"

int cmd_help(int argc, const char **argv) {
  struct dep_command_options options     = {0};
  const char                *help_argv[] = {"help", "help", NULL};
  argc                                   = dep_command_options(argc, argv, &options);
  if (options.show_help) {
    help_argv[1] = (argc > 1) ? argv[1] : "help";
    argv         = help_argv;
    argc         = 2;
  }

  if (argc < 1) {
    dep_print_global_usage();
    return 0;
  }

  if (argc == 1 && (!strcmp(argv[0], "help") || !strcmp(argv[0], "h") || !strcmp(argv[0], "global"))) {
    dep_print_global_usage();
    return 0;
  }

  const char *topic = (argc > 1) ? argv[1] : argv[0];

  if (!strcmp(topic, "global")) {
    dep_print_global_usage();
    return 0;
  }

  struct cmd_struct *cmd = commands;
  while (cmd) {
    // Aliases resolve to the same help as the command itself
    const char **name = cmd->name;
    while (*name) {
      if (!strcmp(topic, *name)) {
        if (cmd->help_text) {
          printf("%s\n", cmd->help_text);
        } else {
          printf("dep %s - %s\n\n", cmd->name[0], cmd->description);
          printf("  %s\n", cmd->display);
        }
        return 0;
      }
      name++;
    }
    cmd = cmd->next;
  }

  fprintf(stderr, "Error: no help available for '%s'\n", topic);
  fprintf(stderr, "Run 'dep help' for the available commands.\n");
  return 1;
}

void __attribute__((constructor)) cmd_help_setup(void) {
  struct cmd_struct *cmd = calloc(1, sizeof(struct cmd_struct));
  if (!cmd) {
    fprintf(stderr, "Failed to allocate memory for help command\n");
    return;
  }
  cmd->next                       = commands;
  cmd->fn                         = cmd_help;
  static const char *help_names[] = {"help", "h", NULL};
  cmd->name                       = help_names;
  cmd->display                    = "help [command]";
  cmd->description                = "Show this help or the top-level info about a command";
  cmd->help_text =
      "dep help - Show this help or the top-level info about a command\n"
      "\n"
      "Usage:\n"
      "  dep help\n"
      "  dep help <command>\n"
      "\n"
      "Description:\n"
      "  Show general help or detailed help for a specific command.\n"
      "\n"
      "Examples:\n"
      "  dep help              # Show general help\n"
      "  dep help add          # Show help for add command\n"
      "  dep help install      # Show help for install command\n";
  commands = cmd;
}
