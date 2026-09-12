#ifndef USAGE_H
#define USAGE_H

// Parse the global options, returns the remaining argument count
// Sets show_version when --version was given, handles --help by itself
int dep_global_options(int argc, const char **argv, int *show_version);

// Print the global usage: options, commands and help topics
void dep_print_global_usage(void);

#endif  // USAGE_H
