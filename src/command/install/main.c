#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#ifdef __APPLE__
#include <crt_externs.h>
#define environ (*_NSGetEnviron())
#endif

#include "command/command.h"
#include "common/github-utils.h"
#include "common/net-utils.h"
#include "common/usage.h"
#include "cozis/tinytemplate.h"
#include "emmanuel-marty/em_inflate.h"
#include "erkkah/naett.h"
#include "rxi/microtar.h"

/* Forward declarations */
static int install_dependency(const char *name, const char *spec);
static int install_dependency_inner(const char *name, const char *spec);
static int process_dep_config_mk(const char *name, FILE *dst_config);
static int process_dep_for_config(const char *name, FILE *dst_config);

/* Install-phase in-progress stack (circular .dep guard, Pass 1) */
static char **install_stack          = NULL;
static int    install_stack_count    = 0;
static int    install_stack_capacity = 0;

static int install_stack_is_active(const char *name) {
  for (int i = 0; i < install_stack_count; i++) {
    if (strcmp(install_stack[i], name) == 0) {
      return 1;
    }
  }
  return 0;
}

static int install_stack_push(const char *name) {
  if (install_stack_count >= install_stack_capacity) {
    int    new_capacity = install_stack_capacity == 0 ? 16 : install_stack_capacity * 2;
    char **new_stack    = realloc(install_stack, new_capacity * sizeof(char *));
    if (!new_stack) {
      fprintf(stderr, "Error: failed to allocate memory for install stack\n");
      return -1;
    }
    install_stack          = new_stack;
    install_stack_capacity = new_capacity;
  }

  install_stack[install_stack_count] = strdup(name);
  if (!install_stack[install_stack_count]) {
    fprintf(stderr, "Error: failed to allocate memory for install stack name\n");
    return -1;
  }
  install_stack_count++;
  return 0;
}

static void install_stack_pop(void) {
  if (install_stack_count > 0) {
    install_stack_count--;
    free(install_stack[install_stack_count]);
  }
}

/* Config-phase visited dependency tracking (used only in Pass 2) */
static char **config_visited_deps          = NULL;
static int    config_visited_deps_count    = 0;
static int    config_visited_deps_capacity = 0;

static int config_is_visited(const char *name) {
  for (int i = 0; i < config_visited_deps_count; i++) {
    if (strcmp(config_visited_deps[i], name) == 0) {
      return 1;
    }
  }
  return 0;
}

static int config_mark_visited(const char *name) {
  if (config_is_visited(name)) {
    return 0;
  }

  if (config_visited_deps_count >= config_visited_deps_capacity) {
    int    new_capacity = config_visited_deps_capacity == 0 ? 16 : config_visited_deps_capacity * 2;
    char **new_deps     = realloc(config_visited_deps, new_capacity * sizeof(char *));
    if (!new_deps) {
      fprintf(stderr, "Error: failed to allocate memory for config visited deps\n");
      return -1;
    }
    config_visited_deps          = new_deps;
    config_visited_deps_capacity = new_capacity;
  }

  config_visited_deps[config_visited_deps_count] = strdup(name);
  if (!config_visited_deps[config_visited_deps_count]) {
    fprintf(stderr, "Error: failed to allocate memory for config dep name\n");
    return -1;
  }
  config_visited_deps_count++;
  return 1;
}

static void config_clear_visited(void) {
  for (int i = 0; i < config_visited_deps_count; i++) {
    free(config_visited_deps[i]);
  }
  free(config_visited_deps);
  config_visited_deps          = NULL;
  config_visited_deps_count    = 0;
  config_visited_deps_capacity = 0;
}

static int dir_exists(const char *path) {
  struct stat st;
  return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static int mkdir_recursive(const char *path) {
  char   tmp[PATH_MAX];
  char  *p = NULL;
  size_t len;

  snprintf(tmp, sizeof(tmp), "%s", path);
  len = strlen(tmp);
  if (tmp[len - 1] == '/') {
    tmp[len - 1] = '\0';
  }

  for (p = tmp + 1; *p; p++) {
    if (*p == '/') {
      *p = '\0';
      mkdir(tmp, 0755);
      *p = '/';
    }
  }
  return mkdir(tmp, 0755);
}

static int remove_recursive(const char *path) {
  DIR *dir = opendir(path);
  if (dir) {
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
      if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) {
        continue;
      }

      char child[PATH_MAX];
      snprintf(child, sizeof(child), "%s/%s", path, entry->d_name);

      struct stat st;
      if (lstat(child, &st) == 0 && S_ISDIR(st.st_mode)) {
        if (remove_recursive(child) != 0) {
          closedir(dir);
          return -1;
        }
      } else {
        if (unlink(child) != 0) {
          closedir(dir);
          return -1;
        }
      }
    }
    closedir(dir);
  }

  if (rmdir(path) != 0) {
    return -1;
  }
  return 0;
}

static void installed_marker_path(const char *name, char *out, size_t outsz) {
  snprintf(out, outsz, "lib/.dep/installed/%s", name);
}

static int dep_is_installed(const char *name) {
  char marker[PATH_MAX];
  installed_marker_path(name, marker, sizeof(marker));
  struct stat st;
  return stat(marker, &st) == 0;
}

static int mark_installed(const char *name) {
  char marker[PATH_MAX];
  installed_marker_path(name, marker, sizeof(marker));

  char marker_dir[PATH_MAX];
  snprintf(marker_dir, sizeof(marker_dir), "%s", marker);
  char *last_slash = strrchr(marker_dir, '/');
  if (last_slash) {
    *last_slash = '\0';
    if (mkdir_recursive(marker_dir) != 0 && !dir_exists(marker_dir)) {
      fprintf(stderr, "Error: failed to create %s\n", marker_dir);
      return -1;
    }
  }

  FILE *f = fopen(marker, "w");
  if (!f) {
    fprintf(stderr, "Error: failed to create install marker for %s\n", name);
    return -1;
  }
  fclose(f);
  return 0;
}

static char *trim_whitespace(char *str) {
  while (*str == ' ' || *str == '\t' || *str == '\n' || *str == '\r') str++;
  if (*str == '\0') return str;
  char *end = str + strlen(str) - 1;
  while (end > str && (*end == ' ' || *end == '\t' || *end == '\n' || *end == '\r')) {
    *end = '\0';
    end--;
  }
  return str;
}

static char *spec_to_url(const char *name, const char *spec) {
  if (strlen(spec) > 0 && is_url(spec)) {
    return strdup(spec);
  }

  char *full_ref = NULL;

  if (strlen(spec) > 0) {
    full_ref = github_matching_ref(name, spec);
    if (!full_ref) {
      fprintf(stderr, "Error: ref '%s' not found for %s\n", spec, name);
      return NULL;
    }
  } else {
    char *branch = github_default_branch(name);
    if (!branch) {
      fprintf(stderr, "Warning: could not determine default branch for %s, using 'main'\n", name);
      branch = strdup("main");
    }
    full_ref = malloc(256);
    if (full_ref) {
      snprintf(full_ref, 256, "refs/heads/%s", branch);
    }
    free(branch);
  }

  if (!full_ref) {
    fprintf(stderr, "Error: could not determine ref for %s\n", name);
    return NULL;
  }

  char *url = malloc(2048);
  if (!url) {
    free(full_ref);
    return NULL;
  }
  snprintf(url, 2048, "https://github.com/%s/archive/%s.tar.gz", name, full_ref);
  free(full_ref);
  return url;
}

static int process_dep_export_file(const char *dep_dir, const char *name) {
  char export_path[PATH_MAX];
  snprintf(export_path, sizeof(export_path), "%s/.dep.export", dep_dir);
  FILE *f = fopen(export_path, "r");
  if (!f) {
    return 0;
  }

  char dep_base[PATH_MAX];
  if (getcwd(dep_base, sizeof(dep_base)) == NULL) {
    fprintf(stderr, "Error: failed to get current working directory\n");
    fclose(f);
    return -1;
  }

  char line[PATH_MAX];
  while (fgets(line, sizeof(line), f)) {
    char *comment = strchr(line, '#');
    if (comment) *comment = '\0';

    char *trimmed = trim_whitespace(line);
    if (strlen(trimmed) == 0) continue;

    char source[512] = {0};
    char target[512] = {0};

    char *space_pos        = strchr(trimmed, ' ');
    char *tab_pos          = strchr(trimmed, '\t');
    char *first_whitespace = NULL;
    if (space_pos && tab_pos) {
      first_whitespace = (space_pos < tab_pos) ? space_pos : tab_pos;
    } else if (space_pos) {
      first_whitespace = space_pos;
    } else if (tab_pos) {
      first_whitespace = tab_pos;
    }

    if (first_whitespace) {
      size_t source_len = first_whitespace - trimmed;
      strncpy(source, trimmed, source_len);
      source[source_len] = '\0';
      strcpy(target, trim_whitespace(first_whitespace + 1));
    } else {
      continue;
    }

    if (strlen(source) == 0 || strlen(target) == 0) continue;

    char source_parent[PATH_MAX];
    strncpy(source_parent, source, sizeof(source_parent) - 1);
    source_parent[sizeof(source_parent) - 1] = '\0';
    char *last_slash                         = strrchr(source_parent, '/');
    if (last_slash) {
      *last_slash = '\0';
      char parent_dir[PATH_MAX];
      snprintf(parent_dir, sizeof(parent_dir), "lib/.dep/%s", source_parent);
      mkdir_recursive(parent_dir);
    } else {
      mkdir_recursive("lib/.dep");
    }

    char target_abs[PATH_MAX];
    snprintf(target_abs, sizeof(target_abs), "%s/lib/%s/%s", dep_base, name, target);

    char link_path[PATH_MAX];
    snprintf(link_path, sizeof(link_path), "lib/.dep/%s", source);

    unlink(link_path);
    if (symlink(target_abs, link_path) != 0) {
      fprintf(stderr, "Warning: failed to create symlink %s -> %s\n", link_path, target_abs);
    } else {
      printf("Exported %s -> %s\n", source, target_abs);
    }
  }

  fclose(f);
  return 0;
}

static int process_dep_file_in_dir(const char *dep_dir);
static int execute_postinstall_hook(const char *dep_dir);

static int process_dep_file_in_dir(const char *dep_dir) {
  char dep_path[PATH_MAX];
  snprintf(dep_path, sizeof(dep_path), "%s/.dep", dep_dir);
  FILE *f = fopen(dep_path, "r");
  if (!f) {
    // No .dep file is not an error
    return 0;
  }

  char line[LINE_MAX];
  while (fgets(line, sizeof(line), f)) {
    char *comment = strchr(line, '#');
    if (comment) *comment = '\0';

    char *trimmed = trim_whitespace(line);
    if (strlen(trimmed) == 0) continue;

    char name[256]  = {0};
    char spec[1024] = {0};

    char *space_pos        = strchr(trimmed, ' ');
    char *tab_pos          = strchr(trimmed, '\t');
    char *first_whitespace = NULL;
    if (space_pos && tab_pos) {
      first_whitespace = (space_pos < tab_pos) ? space_pos : tab_pos;
    } else if (space_pos) {
      first_whitespace = space_pos;
    } else if (tab_pos) {
      first_whitespace = tab_pos;
    }

    if (first_whitespace) {
      size_t name_len = first_whitespace - trimmed;
      strncpy(name, trimmed, name_len);
      name[name_len] = '\0';
      strcpy(spec, trim_whitespace(first_whitespace + 1));
    } else {
      strncpy(name, trimmed, sizeof(name) - 1);
      name[sizeof(name) - 1] = '\0';
    }

    if (strlen(name) == 0) continue;

    if (install_dependency(name, spec) != 0) {
      fclose(f);
      return -1;
    }
  }

  fclose(f);
  return 0;
}

static int execute_postinstall_hook(const char *dep_dir) {
  char cwd[PATH_MAX];
  if (getcwd(cwd, sizeof(cwd)) == NULL) {
    fprintf(stderr, "Error: failed to get current working directory\n");
    return -1;
  }

  if (chdir(dep_dir) != 0) {
    fprintf(stderr, "Error: failed to change to dependency directory\n");
    return -1;
  }

  char hook_path[PATH_MAX];
  snprintf(hook_path, sizeof(hook_path), "./.dep.hook.postinstall");

  struct stat st;
  if (stat(hook_path, &st) != 0) {
    chdir(cwd);
    return 0;
  }

  int exec_bits = S_IXUSR | S_IXGRP | S_IXOTH;
  if (!(st.st_mode & exec_bits)) {
    fprintf(stderr, "Warning: %s is not executable, making executable...\n", hook_path);
    if (chmod(hook_path, st.st_mode | exec_bits) != 0) {
      fprintf(stderr, "Error: failed to make hook executable\n");
      chdir(cwd);
      return -1;
    }
    if (stat(hook_path, &st) != 0) {
      chdir(cwd);
      return 0;
    }
  }

  pid_t pid = fork();
  if (pid == 0) {
    char *const argv[] = {hook_path, NULL};
    execve(hook_path, argv, environ);
    fprintf(stderr, "Error: execve failed: errno=%d\n", errno);
    _exit(127);
  } else if (pid < 0) {
    chdir(cwd);
    fprintf(stderr, "Error: failed to fork for postinstall hook\n");
    return -1;
  }

  int status;
  waitpid(pid, &status, 0);

  chdir(cwd);

  if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
    printf("Executed postinstall hook for %s\n", dep_dir);
    return 0;
  } else {
    fprintf(stderr, "Error: postinstall hook failed with exit code %d\n", WIFEXITED(status) ? WEXITSTATUS(status) : -1);
    return -1;
  }
}

static int install_dependency(const char *name, const char *spec);

struct template_ctx {
  const char *lib_path;
  FILE       *fp;
};

static bool module_dict_getter(void *data, const char *name, size_t len, tinytemplate_value_t *value) {
  const char *lib_path = data;
  if (len == 7 && strncmp(name, "dirname", 7) == 0) {
    tinytemplate_set_string(value, lib_path, strlen(lib_path));
    return true;
  }
  char orig[256];
  int  n = snprintf(orig, sizeof(orig), "{%.*s}", (int)len, name);
  tinytemplate_set_string(value, orig, n);
  return true;
}

static bool template_getter(void *data, const char *name, size_t len, tinytemplate_value_t *value) {
  struct template_ctx *ctx = data;

  if (len == 6 && strncmp(name, "module", 6) == 0) {
    tinytemplate_set_dict(value, (void *)ctx->lib_path, module_dict_getter);
    return true;
  }

  char orig[256];
  int  n = snprintf(orig, sizeof(orig), "{{%.*s}}", (int)len, name);
  tinytemplate_set_string(value, orig, n);
  return true;
}

static void template_callback(void *data, const char *str, size_t len) {
  struct template_ctx *ctx = data;
  fwrite(str, 1, len, ctx->fp);
}

static int process_dep_config_mk(const char *name, FILE *dst_config) {
  char lib_path[PATH_MAX];
  snprintf(lib_path, sizeof(lib_path), "lib/%s", name);

  char src_config_path[PATH_MAX];
  // Try export.mk first (new preferred name), fall back to config.mk
  snprintf(src_config_path, sizeof(src_config_path), "%s/export.mk", lib_path);

  FILE *dep_config   = fopen(src_config_path, "r");
  int   using_legacy = 0;
  if (!dep_config) {
    // Fall back to legacy config.mk
    snprintf(src_config_path, sizeof(src_config_path), "%s/config.mk", lib_path);
    dep_config = fopen(src_config_path, "r");
    if (dep_config) {
      using_legacy = 1;
      fprintf(stderr, "Deprecation warning: %s uses config.mk, please rename to export.mk\n", name);
    } else {
      return 0;
    }
  }

  // Write dependency name as a comment
  fprintf(dst_config, "\n# %s\n", name);

  char line[LINE_MAX];
  while (fgets(line, sizeof(line), dep_config)) {
    size_t linelen = strlen(line);
    if (linelen > 0 && line[linelen - 1] == '\n') {
      line[--linelen] = '\0';
    }
    if (linelen > 0 && line[linelen - 1] == '\r') {
      line[--linelen] = '\0';
    }

    if (linelen == 0) {
      fputc('\n', dst_config);
      continue;
    }

    tinytemplate_instr_t program[256];
    size_t               num_instr = 0;
    char                 errmsg[256];

    if (tinytemplate_compile(line, linelen, program, 256, &num_instr, errmsg, sizeof(errmsg)) !=
        TINYTEMPLATE_STATUS_DONE) {
      fprintf(stderr, "Warning: template compile failed: %s\n", errmsg);
      fputs(line, dst_config);
      fputc('\n', dst_config);
      continue;
    }

    struct template_ctx ctx = {lib_path, dst_config};

    if (tinytemplate_eval(line, program, &ctx, template_getter, template_callback, errmsg, sizeof(errmsg)) !=
        TINYTEMPLATE_STATUS_DONE) {
      fprintf(stderr, "Warning: template eval failed: %s\n", errmsg);
    }
    fputc('\n', dst_config);
  }

  fputc('\n', dst_config);
  fclose(dep_config);
  return 0;
}

static int install_dependency_inner(const char *name, const char *spec) {
  char lib_path[PATH_MAX];
  snprintf(lib_path, sizeof(lib_path), "lib/%s", name);

  if (dir_exists(lib_path)) {
    if (dep_is_installed(name)) {
      return 0;
    }
    fprintf(stderr, "Warning: removing incomplete install of %s\n", name);
    if (remove_recursive(lib_path) != 0) {
      fprintf(stderr, "Error: failed to remove incomplete install of %s\n", name);
      return -1;
    }
  }

  char *url = spec_to_url(name, spec);
  if (!url) {
    fprintf(stderr, "Error: failed to resolve spec for %s\n", name);
    return -1;
  }

  printf("Installing %s from %s\n", name, url);

  if (mkdir_recursive(lib_path) != 0 && !dir_exists(lib_path)) {
    fprintf(stderr, "Error: failed to create %s\n", lib_path);
    free(url);
    return -1;
  }

  int rc = 0;

  if (download_and_extract(url, lib_path) != 0) {
    fprintf(stderr, "Error: failed to install %s\n", name);
    rc = -1;
  }
  free(url);

  // Process .dep.chain recursively
  char dep_chain_path[PATH_MAX];
  while (rc == 0) {
    snprintf(dep_chain_path, sizeof(dep_chain_path), "%s/.dep.chain", lib_path);

    FILE *chain_file = fopen(dep_chain_path, "r");
    if (!chain_file) {
      break;
    }

    char chain_spec[1024] = {0};
    if (!fgets(chain_spec, sizeof(chain_spec), chain_file)) {
      fclose(chain_file);
      fprintf(stderr, "Error: failed to read .dep.chain\n");
      rc = -1;
      break;
    }
    fclose(chain_file);

    if (remove(dep_chain_path) != 0) {
      fprintf(stderr, "Warning: failed to remove .dep.chain\n");
    }

    char *trimmed = trim_whitespace(chain_spec);
    if (strlen(trimmed) == 0) {
      fprintf(stderr, "Warning: empty spec in .dep.chain\n");
      continue;
    }

    printf("Found .dep.chain, chaining to: %s\n", trimmed);

    char *overlay_url = spec_to_url(name, trimmed);
    if (!overlay_url) {
      fprintf(stderr, "Error: failed to resolve chained spec '%s'\n", trimmed);
      rc = -1;
      break;
    }

    printf("Overlaying %s from %s\n", name, overlay_url);
    if (download_and_extract(overlay_url, lib_path) != 0) {
      fprintf(stderr, "Error: failed to overlay chained dependency\n");
      free(overlay_url);
      rc = -1;
      break;
    }
    free(overlay_url);
  }

  // Process .dep file in the dependency's directory
  if (rc == 0 && process_dep_file_in_dir(lib_path) != 0) {
    fprintf(stderr, "Error: failed to install sub-dependencies of %s\n", name);
    rc = -1;
  }

  // Execute postinstall hook if present
  if (rc == 0 && execute_postinstall_hook(lib_path) != 0) {
    fprintf(stderr, "Error: postinstall hook failed for %s\n", name);
    rc = -1;
  }

  if (rc == 0) {
    // Handle .dep.export file
    if (process_dep_export_file(lib_path, name) != 0) {
      fprintf(stderr, "Warning: failed to process .dep.export file for %s\n", name);
    }
    if (mark_installed(name) != 0) {
      rc = -1;
    }
  }

  if (rc != 0) {
    if (remove_recursive(lib_path) != 0) {
      fprintf(stderr, "Warning: failed to remove incomplete install of %s\n", name);
    }
    return rc;
  }

  printf("Installed %s\n", name);

  return 0;
}

static int install_dependency(const char *name, const char *spec) {
  if (install_stack_is_active(name)) {
    fprintf(stderr, "Warning: circular dependency through %s, skipping\n", name);
    return 0;
  }

  if (install_stack_push(name) != 0) {
    return -1;
  }

  int rc = install_dependency_inner(name, spec);

  install_stack_pop();
  return rc;
}

static int process_dep_for_config(const char *name, FILE *dst_config) {
  // Skip if already processed
  if (config_is_visited(name)) {
    return 0;
  }

  // Recurse into sub-dependencies first
  char sub_dep_path[PATH_MAX];
  snprintf(sub_dep_path, sizeof(sub_dep_path), "lib/%s/.dep", name);
  FILE *f = fopen(sub_dep_path, "r");
  if (f) {
    char line[LINE_MAX];
    while (fgets(line, sizeof(line), f)) {
      char *comment = strchr(line, '#');
      if (comment) *comment = '\0';

      char *trimmed = trim_whitespace(line);
      if (strlen(trimmed) == 0) continue;

      char sub_name[256] = {0};

      char *space_pos        = strchr(trimmed, ' ');
      char *tab_pos          = strchr(trimmed, '\t');
      char *first_whitespace = NULL;
      if (space_pos && tab_pos) {
        first_whitespace = (space_pos < tab_pos) ? space_pos : tab_pos;
      } else if (space_pos) {
        first_whitespace = space_pos;
      } else if (tab_pos) {
        first_whitespace = tab_pos;
      }

      if (first_whitespace) {
        size_t name_len = first_whitespace - trimmed;
        strncpy(sub_name, trimmed, name_len);
        sub_name[name_len] = '\0';
      } else {
        strncpy(sub_name, trimmed, sizeof(sub_name) - 1);
        sub_name[sizeof(sub_name) - 1] = '\0';
      }

      if (strlen(sub_name) == 0) continue;

      process_dep_for_config(sub_name, dst_config);
    }
    fclose(f);
  }

  // Mark as visited and add export.mk content
  if (config_mark_visited(name) < 0) {
    return -1;
  }
  process_dep_config_mk(name, dst_config);
  return 0;
}

static int rebuild_config_mk(void) {
  config_clear_visited();

  char dep_dir[PATH_MAX];
  snprintf(dep_dir, sizeof(dep_dir), "lib/.dep");
  mkdir_recursive(dep_dir);

  char config_mk_path[PATH_MAX];
  snprintf(config_mk_path, sizeof(config_mk_path), "%s/config.mk", dep_dir);

  FILE *config_mk = fopen(config_mk_path, "w");
  if (!config_mk) {
    fprintf(stderr, "Error: could not create %s\n", config_mk_path);
    return -1;
  }

  fputs("CFLAGS+=-Ilib/.dep/include\n", config_mk);

  FILE *f = fopen(".dep", "r");
  if (!f) {
    fclose(config_mk);
    return 0;
  }

  char line[LINE_MAX];
  while (fgets(line, sizeof(line), f)) {
    char *comment = strchr(line, '#');
    if (comment) *comment = '\0';

    char *trimmed = trim_whitespace(line);
    if (strlen(trimmed) == 0) continue;

    char name[256] = {0};

    char *space_pos        = strchr(trimmed, ' ');
    char *tab_pos          = strchr(trimmed, '\t');
    char *first_whitespace = NULL;
    if (space_pos && tab_pos) {
      first_whitespace = (space_pos < tab_pos) ? space_pos : tab_pos;
    } else if (space_pos) {
      first_whitespace = space_pos;
    } else if (tab_pos) {
      first_whitespace = tab_pos;
    }

    if (first_whitespace) {
      size_t name_len = first_whitespace - trimmed;
      strncpy(name, trimmed, name_len);
      name[name_len] = '\0';
    } else {
      strncpy(name, trimmed, sizeof(name) - 1);
      name[sizeof(name) - 1] = '\0';
    }

    if (strlen(name) == 0) continue;

    process_dep_for_config(name, config_mk);
  }

  fclose(f);
  fclose(config_mk);

  config_clear_visited();
  return 0;
}

static int cmd_install(int argc, const char **argv) {
  struct dep_command_options options = {0};
  argc                               = dep_command_options(argc, argv, &options);
  if (options.show_help) {
    const char *help_argv[] = {"help", "install", NULL};
    return cmd_help(2, help_argv);
  }

  const char *dep_path = ".dep";
  FILE       *f        = fopen(dep_path, "r");
  if (!f) {
    fprintf(stderr, "Error: .dep file not found. Run 'dep init' first.\n");
    return 1;
  }

  if (!dir_exists("lib")) {
    if (mkdir("lib", 0755) != 0) {
      fprintf(stderr, "Error: could not create lib directory\n");
      fclose(f);
      return 1;
    }
  }

  char dep_dir[PATH_MAX];
  snprintf(dep_dir, sizeof(dep_dir), "lib/.dep");
  mkdir_recursive(dep_dir);

  char line[LINE_MAX];
  int  has_deps = 0;

  // First pass: install all dependencies
  while (fgets(line, sizeof(line), f)) {
    char *comment = strchr(line, '#');
    if (comment) *comment = '\0';

    char *trimmed = trim_whitespace(line);
    if (strlen(trimmed) == 0) continue;

    has_deps = 1;

    char name[256]  = {0};
    char spec[1024] = {0};

    char *space_pos        = strchr(trimmed, ' ');
    char *tab_pos          = strchr(trimmed, '\t');
    char *first_whitespace = NULL;
    if (space_pos && tab_pos) {
      first_whitespace = (space_pos < tab_pos) ? space_pos : tab_pos;
    } else if (space_pos) {
      first_whitespace = space_pos;
    } else if (tab_pos) {
      first_whitespace = tab_pos;
    }

    if (first_whitespace) {
      size_t name_len = first_whitespace - trimmed;
      strncpy(name, trimmed, name_len);
      name[name_len] = '\0';
      strcpy(spec, trim_whitespace(first_whitespace + 1));
    } else {
      strncpy(name, trimmed, sizeof(name) - 1);
      name[sizeof(name) - 1] = '\0';
    }

    if (strlen(name) == 0) continue;

    if (install_dependency(name, spec) != 0) {
      fclose(f);
      return 1;
    }
  }

  fclose(f);

  // Pass 2: Rebuild config.mk from all installed dependencies
  if (rebuild_config_mk() != 0) {
    return 1;
  }

  if (!has_deps) {
    printf("No dependencies to install\n");
  }

  return 0;
}

void __attribute__((constructor)) cmd_install_setup(void) {
  struct cmd_struct *cmd = calloc(1, sizeof(struct cmd_struct));
  if (!cmd) {
    fprintf(stderr, "Failed to allocate memory for install command\n");
    return;
  }
  cmd->next                          = commands;
  cmd->fn                            = cmd_install;
  static const char *install_names[] = {"install", "i", NULL};
  cmd->name                          = install_names;
  cmd->display                       = "i(nstall)";
  cmd->description                   = "Install all the project's dependencies";
  cmd->help_text =
      "dep install - Install all the project's dependencies\n"
      "\n"
      "Usage:\n"
      "  dep install\n"
      "\n"
      "Description:\n"
      "  Install all dependencies listed in the .dep file in the current directory.\n"
      "\n"
      "  Dependencies are installed to the lib/ directory by default.\n"
      "\n"
      "  Each dependency is downloaded and extracted to lib/<owner>/<name>/.\n"
      "\n"
      "  If a dependency itself has dependencies listed in its own .dep file,\n"
      "  those will be installed recursively.\n";
  commands = cmd;
}
