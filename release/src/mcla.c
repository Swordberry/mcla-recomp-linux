/*
 * mcla - the one program a player starts.
 *
 * Midnight Club: Los Angeles, native Linux recomp (GPL-3.0-or-later).
 *
 * The recompiled game is mcla.bin beside this program. This wrapper does the
 * two things RecompLauncher needs from a single program:
 *
 *   mcla --prepare --game=/path/to/disc.iso
 *       Copy the game's own files out of the player's disc image into
 *       {install}/game, and stop. Prints "progress <0-1> <text>" lines.
 *
 *   mcla [any other arguments]
 *       Start mcla.bin with the game data and the player's data folder set,
 *       forwarding the arguments.
 *
 * Keeping the data and settings inside the install folder makes the game
 * portable: {data} comes from RECOMPLAUNCHER_DATA when RecompLauncher sets it,
 * otherwise {install}/recompdata. The game's settings file is kept there too,
 * so an update that replaces the release's own files never resets them; this
 * program points the game's <exe_dir>/mcla.toml at it.
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation, either version 3 of the License, or (at your option)
 * any later version. It comes with ABSOLUTELY NO WARRANTY.
 */

#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include <sys/wait.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#define SECTOR 0x800u
#define EXPECTED_TITLE_ID 0x545407F8u

/* ------------------------------------------------------------------ helpers */

static void say(const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stdout, fmt, ap);
  va_end(ap);
  fputc('\n', stdout);
  fflush(stdout);
}

static void progress(double fraction, const char *fmt, ...) {
  if (fraction < 0.0) fraction = 0.0;
  if (fraction > 1.0) fraction = 1.0;
  printf("progress %.2f ", fraction);
  va_list ap;
  va_start(ap, fmt);
  vprintf(fmt, ap);
  va_end(ap);
  fputc('\n', stdout);
  fflush(stdout);
}

static void fail(const char *fmt, ...) {
  char msg[2048];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof(msg), fmt, ap);
  va_end(ap);
  fprintf(stderr, "%s\n", msg);
  fflush(stderr);
  /* Best-effort visible message when launched without a terminal. */
  const char *display = getenv("DISPLAY");
  const char *wayland = getenv("WAYLAND_DISPLAY");
  if (display || wayland) {
    char cmd[4096];
    /* zenity/kdialog may not exist; ignore failures. */
    snprintf(cmd, sizeof(cmd),
             "command -v zenity >/dev/null 2>&1 && zenity --error --no-wrap --title='Midnight Club: Los Angeles' --text=%s >/dev/null 2>&1 &"
             " command -v kdialog >/dev/null 2>&1 && kdialog --error %s --title 'Midnight Club: Los Angeles' >/dev/null 2>&1 &",
             "MSG", "MSG");
    /* avoid shell-quoting issues by writing message to a temp file via /bin/sh -c with env */
    (void)cmd;
    pid_t pid = fork();
    if (pid == 0) {
      /* child: try zenity then kdialog */
      execlp("zenity", "zenity", "--error", "--no-wrap",
             "--title=Midnight Club: Los Angeles", "--text", msg, (char*)NULL);
      execlp("kdialog", "kdialog", "--error", msg,
             "--title", "Midnight Club: Los Angeles", (char*)NULL);
      _exit(127);
    }
  }
  exit(1);
}

static char *xstrdup(const char *s) {
  char *p = strdup(s);
  if (!p) fail("Out of memory.");
  return p;
}

static char *path_join(const char *a, const char *b) {
  size_t la = strlen(a), lb = strlen(b);
  int slash = la > 0 && a[la - 1] != '/';
  char *p = malloc(la + lb + 2);
  if (!p) fail("Out of memory.");
  memcpy(p, a, la);
  if (slash) p[la++] = '/';
  memcpy(p + la, b, lb + 1);
  return p;
}

/* mkdir -p; 0 when it exists as a directory afterwards. */
static int mkdirs(const char *path) {
  char tmp[PATH_MAX];
  size_t n = strlen(path);
  if (n == 0 || n >= sizeof(tmp)) return -1;
  memcpy(tmp, path, n + 1);
  for (char *p = tmp + 1; *p; ++p) {
    if (*p == '/') {
      *p = 0;
      if (mkdir(tmp, 0775) != 0 && errno != EEXIST) return -1;
      *p = '/';
    }
  }
  if (mkdir(tmp, 0775) != 0 && errno != EEXIST) return -1;
  struct stat st;
  return (stat(tmp, &st) == 0 && S_ISDIR(st.st_mode)) ? 0 : -1;
}

/* Create every parent folder of a file path. */
static int mkdir_parents(const char *file) {
  char tmp[PATH_MAX];
  size_t n = strlen(file);
  if (n == 0 || n >= sizeof(tmp)) return -1;
  memcpy(tmp, file, n + 1);
  char *slash = strrchr(tmp, '/');
  if (!slash) return 0;
  *slash = 0;
  return mkdirs(tmp);
}

static uint16_t le16(const unsigned char *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t le32(const unsigned char *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint32_t be32(const unsigned char *p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static int read_at(FILE *f, long long off, void *buf, size_t n) {
  if (fseeko(f, (off_t)off, SEEK_SET) != 0) return -1;
  return fread(buf, 1, n, f) == n ? 0 : -1;
}

static int copy_file(FILE *in, long long off, const char *dest, uint32_t size) {
  unsigned char *buf = malloc(1u << 22);
  if (!buf) fail("Out of memory.");
  if (mkdir_parents(dest) != 0) {
    free(buf);
    return -1;
  }
  FILE *out = fopen(dest, "wb");
  if (!out) {
    free(buf);
    return -1;
  }
  if (fseeko(in, (off_t)off, SEEK_SET) != 0) {
    fclose(out);
    free(buf);
    return -1;
  }
  uint32_t left = size;
  int ok = 1;
  while (left) {
    size_t want = left < (1u << 22) ? left : (1u << 22);
    size_t got = fread(buf, 1, want, in);
    if (got != want || fwrite(buf, 1, got, out) != got) {
      ok = 0;
      break;
    }
    left -= (uint32_t)got;
  }
  if (fclose(out) != 0) ok = 0;
  free(buf);
  return ok ? 0 : -1;
}

/* ------------------------------------------------------------- XDVDFS walk */

typedef struct {
  char *name;
  uint32_t sector;
  uint32_t size;
} FileEnt;

typedef struct {
  FileEnt *v;
  size_t n, cap;
} Files;

static void files_push(Files *fs, const char *name, uint32_t sector, uint32_t size) {
  if (fs->n == fs->cap) {
    fs->cap = fs->cap ? fs->cap * 2 : 64;
    fs->v = realloc(fs->v, fs->cap * sizeof(*fs->v));
    if (!fs->v) fail("Out of memory.");
  }
  fs->v[fs->n].name = xstrdup(name);
  fs->v[fs->n].sector = sector;
  fs->v[fs->n].size = size;
  fs->n++;
}

static int walk_dir(FILE *f, uint32_t base, uint32_t sector, uint32_t dir_size,
                    const char *prefix, Files *out, int depth) {
  if (depth > 64) return -1;
  unsigned char *data = malloc(dir_size ? dir_size : 1);
  if (!data) fail("Out of memory.");
  if (read_at(f, (long long)base + (long long)sector * SECTOR, data, dir_size) != 0) {
    free(data);
    return -1;
  }
  size_t cap = 16, sp = 0;
  uint32_t *stack = malloc(cap * sizeof(*stack));
  if (!stack) fail("Out of memory.");
  stack[sp++] = 0;
  int ok = 1;
  while (sp) {
    uint32_t unit = stack[--sp];
    size_t off = (size_t)unit * 4;
    if (off + 14 > dir_size) continue;
    uint16_t left = le16(data + off), right = le16(data + off + 2);
    uint32_t sec = le32(data + off + 4), sz = le32(data + off + 8);
    unsigned char attr = data[off + 12], name_len = data[off + 13];
    if (off + 14u + name_len > dir_size) { ok = 0; break; }
    char name[256];
    /* name_len is uint8_t so it always fits name[256]. */
    memcpy(name, data + off + 14, name_len);
    name[name_len] = 0;
    char *full = prefix && *prefix ? path_join(prefix, name) : xstrdup(name);
    if (attr & 0x10) {
      if (sz && walk_dir(f, base, sec, sz, full, out, depth + 1) != 0) ok = 0;
      free(full);
    } else {
      files_push(out, full, sec, sz);
      free(full);
    }
    if (!ok) break;
    /* 0 means "no such entry": the root entry itself lives at offset 0, so
       0 can never be a child. Reading it as one walks back to the root and
       loops for ever (Midnight Club's disc does exactly that). Some writers
       use 0xFFFF for the same thing, so treat both as empty. */
    if (right != 0 && right != 0xFFFF) {
      if (sp == cap) {
        cap *= 2;
        stack = realloc(stack, cap * sizeof(*stack));
        if (!stack) fail("Out of memory.");
      }
      stack[sp++] = right;
    }
    if (left != 0 && left != 0xFFFF) {
      if (sp == cap) {
        cap *= 2;
        stack = realloc(stack, cap * sizeof(*stack));
        if (!stack) fail("Out of memory.");
      }
      stack[sp++] = left;
    }
    /* A damaged image could still point around in circles; stop instead of
       filling memory. A real disc has nowhere near this many files. */
    if (out->n > 200000) { ok = 0; break; }
  }
  free(stack);
  free(data);
  return ok ? 0 : -1;
}

typedef struct {
  uint32_t base, root_sector, root_size;
} Volume;

static int find_volume(FILE *f, long long size, Volume *v) {
  static const uint32_t offsets[] = {0x0, 0xFD90000, 0x2080000, 0x18300000, 0x89D80000};
  for (size_t i = 0; i < sizeof(offsets) / sizeof(offsets[0]); ++i) {
    unsigned char head[28];
    if ((long long)offsets[i] + 32ll * SECTOR + 28 > size) continue;
    if (read_at(f, (long long)offsets[i] + 32ll * SECTOR, head, sizeof(head)) != 0) continue;
    if (memcmp(head, "MICROSOFT*XBOX*MEDIA", 20) != 0) continue;
    v->base = offsets[i];
    v->root_sector = le32(head + 20);
    v->root_size = le32(head + 24);
    return 0;
  }
  return -1;
}

static int xex_title_id(const char *path, uint32_t *title) {
  FILE *f = fopen(path, "rb");
  if (!f) return -1;
  unsigned char head[0x4000];
  size_t n = fread(head, 1, sizeof(head), f);
  fclose(f);
  if (n < 0x20 || memcmp(head, "XEX2", 4) != 0) return -1;
  uint32_t count = be32(head + 0x14);
  for (uint32_t i = 0; i < count && 0x18 + (i + 1) * 8 <= n; ++i) {
    uint32_t key = be32(head + 0x18 + i * 8);
    uint32_t value = be32(head + 0x18 + i * 8 + 4);
    if (key == 0x00040006 && (size_t)value + 16 <= n) {
      *title = be32(head + value + 12);
      return 0;
    }
  }
  return -1;
}

/* ---------------------------------------------------------- source marker */

typedef struct {
  long long size;
  long long mtime;
} SourceId;

static int read_marker(const char *game_dir, SourceId *id) {
  char *p = path_join(game_dir, ".mcla-source");
  FILE *f = fopen(p, "r");
  free(p);
  if (!f) return -1;
  long long size = 0, mtime = 0;
  int ok = fscanf(f, "%lld %lld", &size, &mtime) == 2;
  fclose(f);
  if (!ok) return -1;
  id->size = size;
  id->mtime = mtime;
  return 0;
}

static int write_marker(const char *game_dir, SourceId id) {
  char *p = path_join(game_dir, ".mcla-source");
  FILE *f = fopen(p, "w");
  free(p);
  if (!f) return -1;
  int ok = fprintf(f, "%lld %lld\n", id.size, id.mtime) > 0;
  return fclose(f) == 0 && ok ? 0 : -1;
}

static int default_xex_ok(const char *game_dir) {
  char *p = path_join(game_dir, "default.xex");
  struct stat st;
  int ok = stat(p, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0;
  free(p);
  return ok;
}

/* ------------------------------------------------------------- prepare path */

static void extract_iso(const char *iso, const char *game_dir, SourceId id) {
  struct stat st;
  if (stat(iso, &st) != 0 || !S_ISREG(st.st_mode))
    fail("wrong-input game That file is not there. Pick your Midnight Club: Los Angeles disc image (.iso).");
  FILE *f = fopen(iso, "rb");
  if (!f) fail("wrong-input game The disc image could not be opened. Check that you can read it, then try again.");

  Volume vol;
  if (find_volume(f, (long long)st.st_size, &vol) != 0) {
    fclose(f);
    fail("wrong-input game This is not an Xbox 360 disc image (no Xbox volume found). "
         "Pick the .iso of Midnight Club: Los Angeles: Complete Edition.");
  }
  Files files = {0};
  if (walk_dir(f, vol.base, vol.root_sector, vol.root_size, "", &files, 0) != 0) {
    fclose(f);
    fail("wrong-input game The disc image is damaged or uses a layout this tool does not know.");
  }

  double total = 0, done = 0;
  size_t first = 0, count = 0;
  for (size_t i = 0; i < files.n; ++i) {
    if (strncmp(files.v[i].name, "$SystemUpdate", 13) == 0) continue;
    total += files.v[i].size;
    ++count;
  }
  if (count == 0) {
    fclose(f);
    fail("wrong-input game The disc image has no game files on it.");
  }
  /* Confirm it's Midnight Club LA before copying gigabytes. */
  int has_xex = 0;
  for (size_t i = 0; i < files.n; ++i) {
    const char *name = files.v[i].name;
    const char *base = strrchr(name, '/');
    base = base ? base + 1 : name;
    if (strcasecmp(base, "default.xex") == 0) { has_xex = 1; break; }
  }
  if (!has_xex) {
    fclose(f);
    for (size_t i = 0; i < files.n; ++i) free(files.v[i].name);
    free(files.v);
    fail("wrong-input game This disc has no default.xex. Pick the Midnight Club: Los Angeles (Xbox 360) disc image.");
  }
  progress(0.0, "Reading your disc");

  for (size_t i = 0; i < files.n; ++i) {
    FileEnt *e = &files.v[i];
    if (strncmp(e->name, "$SystemUpdate", 13) == 0) continue;
    char *dest = path_join(game_dir, e->name);
    struct stat have;
    if (stat(dest, &have) == 0 && S_ISREG(have.st_mode) && (uint64_t)have.st_size == e->size) {
      done += e->size;
      free(dest);
      continue;
    }
    progress(total > 0 ? done / total : 0.0, "Copying %s", e->name);
    if (copy_file(f, (long long)vol.base + (long long)e->sector * SECTOR, dest, e->size) != 0) {
      free(dest);
      fclose(f);
      fail("Could not write the game files to %s. Check the free space and the folder's permissions, then press Set Up again.",
           game_dir);
    }
    free(dest);
    done += e->size;
    if (++first % 1 == 0) progress(total > 0 ? done / total : 0.0, "Copied %s", e->name);
  }
  fclose(f);

  for (size_t i = 0; i < files.n; ++i) free(files.v[i].name);
  free(files.v);

  if (!default_xex_ok(game_dir))
    fail("wrong-input game The disc image did not contain default.xex. Pick the complete game disc.");

  SourceId got = {.size = (long long)st.st_size, .mtime = (long long)st.st_mtime};
  (void)id;
  if (write_marker(game_dir, got) != 0) {
    /* Not fatal: the next run simply checks the files again. */
  }

  char *xex = path_join(game_dir, "default.xex");
  uint32_t title = 0;
  if (xex_title_id(xex, &title) == 0 && title != EXPECTED_TITLE_ID) {
    say("warning: this disc's title id is %08X; this build is for %08X.", title, EXPECTED_TITLE_ID);
  }
  free(xex);
  progress(1.0, "Game files are ready");
}

/* A player can also point at an extracted game folder. */
static int copy_tree(const char *src, const char *dst, double *done, double total) {
  DIR *d = opendir(src);
  if (!d) return -1;
  struct dirent *e;
  int ok = 0;
  while ((e = readdir(d))) {
    if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
    char *s = path_join(src, e->d_name);
    char *t = path_join(dst, e->d_name);
    struct stat st;
    if (stat(s, &st) != 0) { ok = -1; }
    else if (S_ISDIR(st.st_mode)) {
      if (mkdirs(t) != 0 || copy_tree(s, t, done, total) != 0) ok = -1;
    } else if (S_ISREG(st.st_mode)) {
      struct stat have;
      if (!(stat(t, &have) == 0 && have.st_size == st.st_size)) {
        progress(total > 0 ? *done / total : 0.0, "Copying %s", e->d_name);
        if (mkdir_parents(t) != 0) ok = -1;
        else {
          int in = open(s, O_RDONLY);
          int out = in >= 0 ? open(t, O_WRONLY | O_CREAT | O_TRUNC, 0664) : -1;
          char buf[1 << 16];
          ssize_t n;
          if (in < 0 || out < 0) ok = -1;
          else {
            while ((n = read(in, buf, sizeof(buf))) > 0) {
              ssize_t off = 0;
              while (off < n) {
                ssize_t w = write(out, buf + off, (size_t)(n - off));
                if (w <= 0) { ok = -1; break; }
                off += w;
              }
              if (ok) break;
            }
            if (n < 0) ok = -1;
          }
          if (in >= 0) close(in);
          if (out >= 0) close(out);
        }
      }
      *done += (double)st.st_size;
    }
    free(s);
    free(t);
    if (ok) break;
  }
  closedir(d);
  return ok;
}

static void extract_folder(const char *folder, const char *game_dir, SourceId id) {
  char *xex = path_join(folder, "default.xex");
  struct stat st;
  if (stat(xex, &st) != 0) {
    free(xex);
    fail("wrong-input game That folder has no default.xex. Pick the disc image, or the extracted game folder that contains default.xex.");
  }
  free(xex);

  double total = 0, done = 0;
  progress(0.0, "Reading the game folder");
  /* walk once for the total */
  DIR *d = opendir(folder);
  if (!d) fail("The game folder could not be read.");
  struct dirent *e;
  while ((e = readdir(d))) {
    if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
    char *p = path_join(folder, e->d_name);
    struct stat s;
    if (stat(p, &s) == 0 && S_ISREG(s.st_mode)) total += (double)s.st_size;
    free(p);
  }
  closedir(d);
  if (copy_tree(folder, game_dir, &done, total) != 0)
    fail("Could not copy the game files to %s. Check the free space and the folder's permissions, then press Set Up again.", game_dir);
  if (!default_xex_ok(game_dir))
    fail("wrong-input game The folder did not contain default.xex. Pick the complete game folder.");
  if (write_marker(game_dir, id) != 0) {
    /* not fatal */
  }
  progress(1.0, "Game files are ready");
}

/* ------------------------------------------------------------------- paths */

static char *exe_path(void) {
  char buf[PATH_MAX];
  ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
  if (n <= 0) fail("Could not find this program's folder.");
  buf[n] = 0;
  return xstrdup(buf);
}

static char *dir_name(const char *path) {
  char *p = xstrdup(path);
  char *s = strrchr(p, '/');
  if (s) *s = 0;
  else strcpy(p, ".");
  return p;
}

/* {install} from .../usr/bin/mcla, or from .../mcla in a flat tarball. */
static char *install_root(char *bin_dir) {
  char *base = strrchr(bin_dir, '/');
  const char *leaf = base ? base + 1 : bin_dir;
  if (!strcmp(leaf, "bin")) {
    char *parent = dir_name(bin_dir);
    char *up = dir_name(parent);
    free(parent);
    /* An AppImage keeps its files under usr/: .../usr/bin/mcla. */
    char *base2 = strrchr(up, '/');
    const char *leaf2 = base2 ? base2 + 1 : up;
    if (!strcmp(leaf2, "usr")) {
      char *root = dir_name(up);
      free(up);
      return root;
    }
    return up;
  }
  /* Flat folder: mcla and mcla.bin sit in the install root. */
  return xstrdup(bin_dir);
}

static void write_file(const char *path, const char *text) {
  if (mkdir_parents(path) != 0) return;
  FILE *f = fopen(path, "wb");
  if (!f) return;
  fputs(text, f);
  fclose(f);
}

/* Configs made before these defaults shipped left the keys out, which made the
 * game ignore the keyboard and sit through the slow logo sequence. Add each
 * key once; a player's own line (whatever its value) is never changed. */
static void ensure_new_defaults(const char *path) {
  FILE *f = fopen(path, "rb");
  if (!f) return;
  char buf[1 << 15];
  size_t n = fread(buf, 1, sizeof(buf) - 1, f);
  fclose(f);
  buf[n] = 0;
  int add_mnk = strstr(buf, "mnk_mode") == NULL;
  int add_intro = strstr(buf, "mcla_intro") == NULL;
  if (!add_mnk && !add_intro) return;
  f = fopen(path, "ab");
  if (!f) return;
  if (n && buf[n - 1] != '\n') fputc('\n', f);
  if (add_intro)
    fputs("\n# Play the start-up logos quickly so the title screen arrives sooner.\n"
          "mcla_intro = \"fast\"\n", f);
  if (add_mnk)
    fputs("\n# Keyboard/mouse controller emulation, so the game plays without a pad.\n"
          "mnk_mode = true\n", f);
  fclose(f);
}

/* The game reads <exe_dir>/mcla.toml. Keep the player's settings in {data} so
 * a release update (which replaces files in {install}) never resets them. */
static void link_config(char *bin_dir, char *install, char *data_dir) {
  (void)install;
  char *target = path_join(data_dir, "mcla.toml");
  char *link = path_join(bin_dir, "mcla.toml");
  struct stat st;
  if (stat(target, &st) != 0) {
    /* Seed from the packaged default, else write a minimal one. */
    char *packaged = path_join(install, "mcla.toml.default");
    char buf[1 << 15];
    size_t n = 0;
    FILE *f = fopen(packaged, "rb");
    if (f) { n = fread(buf, 1, sizeof(buf) - 1, f); fclose(f); }
    free(packaged);
    if (n > 0) {
      buf[n] = 0;
      write_file(target, buf);
    } else {
      write_file(target,
                 "# Midnight Club: Los Angeles — Linux (native recomp)\n"
                 "fullscreen = true\nvsync = true\nresolution_scale = 1\n"
                 "mcla_fps = 60\nmcla_aspect_ratio = \"auto\"\n"
                 "mcla_display_gamma = \"pc\"\nmcla_button_prompts = \"auto\"\n"
                 "vulkan_allow_present_mode_immediate = false\n"
                 "vulkan_allow_present_mode_mailbox = false\n"
                 "\nmcla_intro = \"fast\"\n"
                 "\n# Keyboard/mouse controller emulation, so the game plays without a pad.\n"
                 "mnk_mode = true\n");
    }
  }
  ensure_new_defaults(target);
  struct stat a, b;
  if (stat(target, &a) == 0 && stat(link, &b) == 0 && a.st_dev == b.st_dev && a.st_ino == b.st_ino) {
    free(target);
    free(link);
    return;
  }
  unlink(link);
  /* Prefer an absolute link (works even if bin_dir is not under install/data).
   * Fall back to copying the content if symlink fails. */
  if (symlink(target, link) != 0) {
    char buf[1 << 15];
    size_t n = 0;
    FILE *f = fopen(target, "rb");
    if (f) { n = fread(buf, 1, sizeof(buf) - 1, f); fclose(f); }
    if (n > 0) { buf[n] = 0; write_file(link, buf); }
  }
  free(target);
  free(link);
}

/* ---------------------------------------------------------------- prepare */

static int has_arg(const char *arg, const char *name, const char **value) {
  size_t n = strlen(name);
  if (strncmp(arg, name, n) == 0 && arg[n] == '=') {
    *value = arg + n + 1;
    return 1;
  }
  return 0;
}

int main(int argc, char **argv) {
  int prepare = 0;
  const char *game_arg = NULL;

  for (int i = 1; i < argc; ++i) {
    const char *value = NULL;
    if (!strcmp(argv[i], "--prepare")) prepare = 1;
    else if (has_arg(argv[i], "--game", &value)) game_arg = value;
    else if (!strcmp(argv[i], "--game") && i + 1 < argc) game_arg = argv[++i];
  }

  char *exe = exe_path();
  char *bin_dir = dir_name(exe);
  char *install = install_root(bin_dir);
  const char *install_env = getenv("MCLA_INSTALL_ROOT");
  if (install_env && *install_env) {
    free(install);
    install = xstrdup(install_env);
  }
  char *game_dir = path_join(install, "game");

  const char *data_env = getenv("MCLA_DATA_DIR");
  const char *recomp_data_env = getenv("RECOMPLAUNCHER_DATA");
  char *data_dir;
  if (data_env && *data_env) data_dir = xstrdup(data_env);
  else if (recomp_data_env && *recomp_data_env) data_dir = xstrdup(recomp_data_env);
  else data_dir = path_join(install, "recompdata");

  if (prepare) {
    struct stat src;
    SourceId marker;
    int have_marker = read_marker(game_dir, &marker) == 0;
    int built = default_xex_ok(game_dir) && have_marker;

    if (game_arg && stat(game_arg, &src) == 0) {
      built = built && marker.size == (long long)src.st_size && marker.mtime == (long long)src.st_mtime;
    }

    if (built) {
      progress(1.0, "Already built");
      return 0;
    }
    if (!game_arg) {
      if (default_xex_ok(game_dir)) {
        progress(1.0, "Already built");
        return 0;
      }
      fail("wrong-input game No disc image was given. Pick your Midnight Club: Los Angeles disc image (.iso).");
    }
    if (stat(game_arg, &src) != 0)
      fail("wrong-input game That file is not there. Pick your Midnight Club: Los Angeles disc image (.iso).");

    if (mkdirs(game_dir) != 0)
      fail("The game folder could not be made: %s. Check the free space and permissions, then try again.", game_dir);

    /* Remove the marker before writing: an interrupted copy must not look done. */
    char *marker_path = path_join(game_dir, ".mcla-source");
    unlink(marker_path);
    free(marker_path);

    if (S_ISDIR(src.st_mode)) extract_folder(game_arg, game_dir, (SourceId){.size = (long long)src.st_size, .mtime = (long long)src.st_mtime});
    else extract_iso(game_arg, game_dir, (SourceId){.size = (long long)src.st_size, .mtime = (long long)src.st_mtime});
    return 0;
  }

  /* Play: run the recompiled game with portable paths. */
  link_config(bin_dir, install, data_dir);
  char *game_bin = path_join(bin_dir, "mcla.bin");
  if (access(game_bin, X_OK) != 0)
    fail("The game program (mcla.bin) is missing beside this launcher. Reinstall the game, then try again.");

  if (!default_xex_ok(game_dir)) {
    fail("The game files are not installed yet.\n"
         "In RecompLauncher, run Set Up and pick your Midnight Club: Los Angeles disc image (.iso).\n"
         "Or run: %s --prepare --game=/path/to/MidnightClubLA.iso", argv[0]);
  }

  if (mkdirs(data_dir) != 0)
    fail("The data folder could not be made: %s. Check the free space and permissions, then try again.", data_dir);
  char *cache_dir = path_join(data_dir, "cache");
  mkdirs(cache_dir);
  char *meta_dir = path_join(data_dir, "metadata");
  mkdirs(meta_dir);

  char *game_root_arg = malloc(strlen("--game_data_root=") + strlen(game_dir) + 1);
  char *user_root_arg = malloc(strlen("--user_data_root=") + strlen(data_dir) + 1);
  char *cache_root_arg = malloc(strlen("--cache_root=") + strlen(cache_dir) + 1);
  char *meta_root_arg = malloc(strlen("--metadata_root=") + strlen(meta_dir) + 1);
  if (!game_root_arg || !user_root_arg || !cache_root_arg || !meta_root_arg) fail("Out of memory.");
  sprintf(game_root_arg, "--game_data_root=%s", game_dir);
  sprintf(user_root_arg, "--user_data_root=%s", data_dir);
  sprintf(cache_root_arg, "--cache_root=%s", cache_dir);
  sprintf(meta_root_arg, "--metadata_root=%s", meta_dir);

  char **args = calloc((size_t)argc + 6, sizeof(char *));
  if (!args) fail("Out of memory.");
  int n = 0;
  args[n++] = game_bin;
  args[n++] = game_root_arg;
  args[n++] = user_root_arg;
  args[n++] = cache_root_arg;
  args[n++] = meta_root_arg;
  for (int i = 1; i < argc; ++i) {
    if (!strcmp(argv[i], "--prepare")) continue;
    if (!strncmp(argv[i], "--game=", 7)) continue;
    if (!strcmp(argv[i], "--game")) { if (i + 1 < argc) ++i; continue; }
    args[n++] = argv[i];
  }
  args[n] = NULL;

  execv(game_bin, args);
  fail("The game could not be started (%s). Reinstall the game, then try again.", strerror(errno));
  return 1;
}
