#ifndef USAGE_H
#define USAGE_H

// Parse the global options, returns the remaining argument count
// Sets show_version when --version was given, handles --help by itself
int dep_global_options(int argc, const char **argv, int *show_version);

struct dep_command_options {
  int show_help;
};

int dep_command_options(int argc, const char **argv, struct dep_command_options *options);

// Print the global usage: options, commands and help topics
void dep_print_global_usage(void);

#endif  // USAGE_H
