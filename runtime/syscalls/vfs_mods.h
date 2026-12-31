#ifndef PS3_VFS_MODS_H
#define PS3_VFS_MODS_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
/* If a mod replaces this host path, put the mod's file in its place and
 * return 1. For reads only: opens for writing and deletes keep their path. */
int ps3_vfs_mod_path(char* host_path, size_t cap);

/* A host may answer last: key is the file's name below USRDIR in lower case, host_path the file that
 * would be read. It may put another one there and return 1. Called on the guest's thread at every open
 * and stat; set it before the guest runs. */
extern int (*ps3_vfs_host_file)(const char* key, char* host_path, size_t cap);
#ifdef __cplusplus
}
#endif
#endif
