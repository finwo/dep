#include "usage.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cofyc/argparse.h"
#include "command/command.h"

static int opt_version = 0;

static const char *const usages[] = {
    "dep [global options] <command> [command options]",
    NULL,
};

static struct argparse_option options[] = {
    OPT_GROUP("Global options:"),
    OPT_BOOLEAN('h', "help", NULL, "Show this help message and exit", argparse_help_cb, 0, OPT_NONEG),
    OPT_BOOLEAN('V', "version", &opt_version, "Show version information and exit", NULL, 0, OPT_NONEG),
    OPT_END(),
};

// argparse prints the epilog at the end of its usage output, which is the only
// way to get our command listing into the built-in --help handler
static char *build_epilog(void) {
  char  *buffer = NULL;
  size_t size   = 0;
  FILE  *out    = open_memstream(&buffer, &size);
  if (!out) {
    return NULL;
  }

  struct cmd_struct *cmd = commands;

  // The %-17s aligns our descriptions with the ones argparse prints
  fprintf(out, "\nCommands:\n");
  while (cmd) {
    fprintf(out, "    %-17s %s\n", cmd->display ? cmd->display : cmd->name[0],
            cmd->description ? cmd->description : "");
    cmd = cmd->next;
  }

  fclose(out);

  // argparse adds a newline of its own
  if (size && buffer[size - 1] == '\n') {
    buffer[size - 1] = '\0';
  }

  return buffer;
}

int dep_global_options(int argc, const char **argv, int *show_version) {
  struct argparse argparse;
  char           *epilog = build_epilog();

  opt_version = 0;
  argparse_init(&argparse, options, usages, ARGPARSE_STOP_AT_NON_OPTION);
  argparse_describe(&argparse, NULL, epilog);
  argc = argparse_parse(&argparse, argc, argv);
  free(epilog);

  if (show_version) {
    *show_version = opt_version;
  }

  return argc;
}

int dep_command_options(int argc, const char **argv, struct dep_command_options *options) {
  if (!options) {
    return argc;
  }

  *options = (struct dep_command_options){0};
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
      options->show_help = 1;
      memmove(&argv[i], &argv[i + 1], (argc - i) * sizeof(*argv));
      argc--;
      i--;
    }
  }

  return argc;
}

void dep_print_global_usage(void) {
  struct argparse argparse;
  char           *epilog = build_epilog();

  argparse_init(&argparse, options, usages, ARGPARSE_STOP_AT_NON_OPTION);
  argparse_describe(&argparse, NULL, epilog);
  argparse_usage(&argparse);
  free(epilog);
}
