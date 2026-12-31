/* Replacement files from a mods folder.
 *
 * PS3_MODS_ROOT names a folder that holds one folder per mod:
 *
 *   mods/<mod name>/data/...           files laid out as in the game's USRDIR
 *   mods/<mod name>/.../USRDIR/...     the same, for a full copy of the layout
 *
 * A game file is read from a mod when one has it; the game's own files are
 * never touched. Files that the port made for a mod (mods/.built/<mod name>)
 * win over the mod's own. Mods load in name order and a later one wins. Names that
 * start with "_" or "." are off. Case does not matter. */
#include "vfs_mods.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
int ps3_vfs_mod_path(char* host_path, size_t cap) { (void)host_path; (void)cap; return 0; }
#else
#include <dirent.h>
#include <pthread.h>
#include <sys/stat.h>

typedef struct { char* key; char* path; } mod_file;
static mod_file* s_files;
static size_t s_count, s_cap;
static pthread_once_t s_once = PTHREAD_ONCE_INIT;

/* The part of a path after its last USRDIR folder, or NULL. */
static const char* after_usrdir(const char* path)
{
    const char* found = NULL;
    for (const char* p = path; (p = strstr(p, "USRDIR/")) != NULL; p += 7)
        if (p == path || p[-1] == '/') found = p + 7;
    return found;
}

static char* make_key(const char* rel)
{
    char* k = strdup(rel);
    if (k) for (char* p = k; *p; p++) *p = (char)tolower((unsigned char)*p);
    return k;
}

static mod_file* find(const char* key)
{
    for (size_t i = 0; i < s_count; i++)
        if (!strcmp(s_files[i].key, key)) return &s_files[i];
    return NULL;
}

static unsigned add_folder(const char* dir, const char* base, int depth)
{
    unsigned added = 0;
    struct dirent** list = NULL;
    const int n = scandir(dir, &list, NULL, alphasort);
    for (int i = 0; i < n; i++) {
        const char* name = list[i]->d_name;
        char path[1024];
        struct stat st;
        if (name[0] != '.' && (depth || strcmp(name, "mod.txt")) &&     /* the recipe itself is not a game file */
            snprintf(path, sizeof path, "%s/%s", dir, name) < (int)sizeof path &&
            stat(path, &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                if (depth < 16) added += add_folder(path, base, depth + 1);
            } else if (S_ISREG(st.st_mode)) {
                const char* rel = path + strlen(base) + 1;
                const char* in = after_usrdir(rel);
                char* key = make_key(in ? in : rel);
                char* copy = strdup(path);
                mod_file* old = key ? find(key) : NULL;
                if (key && copy && old) {
                    if (!strstr(path, "/.built/")) fprintf(stderr, "[mods] %s replaces %s\n", path, old->path);
                    free(old->path); old->path = copy; free(key); added++;
                } else if (key && copy) {
                    if (s_count == s_cap) {
                        const size_t cap = s_cap ? s_cap * 2 : 64;
                        mod_file* grown = (mod_file*)realloc(s_files, cap * sizeof *grown);
                        if (!grown) { free(key); free(copy); free(list[i]); continue; }
                        s_files = grown; s_cap = cap;
                    }
                    s_files[s_count].key = key; s_files[s_count++].path = copy; added++;
                } else { free(key); free(copy); }
            }
        }
        free(list[i]);
    }
    free(list);
    return added;
}

static void load(void)
{
    const char* root = getenv("PS3_MODS_ROOT");
    if (!root || !*root) return;
    struct dirent** list = NULL;
    const int n = scandir(root, &list, NULL, alphasort);
    for (int i = 0; i < n; i++) {
        const char* name = list[i]->d_name;
        char path[1024];
        struct stat st;
        if (name[0] != '.' && name[0] != '_' &&
            snprintf(path, sizeof path, "%s/%s", root, name) < (int)sizeof path &&
            stat(path, &st) == 0 && S_ISDIR(st.st_mode))
        {
            unsigned files = add_folder(path, path, 0);
            if (snprintf(path, sizeof path, "%s/.built/%s", root, name) < (int)sizeof path)
                files += add_folder(path, path, 0);
            fprintf(stderr, "[mods] %s: %u files\n", name, files);
        }
        free(list[i]);
    }
    free(list);
}

int (*ps3_vfs_host_file)(const char* key, char* host_path, size_t cap);

int ps3_vfs_mod_path(char* host_path, size_t cap)
{
    pthread_once(&s_once, load);
    if (!s_count && !ps3_vfs_host_file) return 0;
    const char* rel = after_usrdir(host_path);
    if (!rel) return 0;
    char key[1024];
    size_t i = 0;
    for (; rel[i] && i + 1 < sizeof key; i++) key[i] = (char)tolower((unsigned char)rel[i]);
    key[i] = 0;
    const mod_file* f = find(key);
    const int mod = f && strlen(f->path) < cap;
    if (mod) strcpy(host_path, f->path);
    return (ps3_vfs_host_file && ps3_vfs_host_file(key, host_path, cap)) || mod;
}
#endif
