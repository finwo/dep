#include <stdio.h>
#include <stdlib.h>

#include "command/command.h"
#include "common/usage.h"
#include "license.h"

int cmd_license(int argc, const char **argv) {
  struct dep_command_options options = {0};
  argc                               = dep_command_options(argc, argv, &options);
  if (options.show_help) {
    const char *help_argv[] = {"help", "license", NULL};
    return cmd_help(2, help_argv);
  }
  const unsigned char *start = _binary_LICENSE_md_start;
  const unsigned char *end   = _binary_LICENSE_md_end;
  size_t               len   = end - start;
  fwrite(start, 1, len, stdout);
  return 0;
}

void __attribute__((constructor)) cmd_license_setup() {
  struct cmd_struct *cmd             = calloc(1, sizeof(struct cmd_struct));
  cmd->next                          = commands;
  cmd->fn                            = cmd_license;
  static const char *license_names[] = {"license", NULL};
  cmd->name                          = license_names;
  cmd->display                       = "license";
  cmd->description                   = "Show license information";
  cmd->help_text =
      "dep license - Show license information\n"
      "\n"
      "Usage:\n"
      "  dep license\n"
      "\n"
      "Description:\n"
      "  Display the license information for dep.\n";
  commands = cmd;
}
