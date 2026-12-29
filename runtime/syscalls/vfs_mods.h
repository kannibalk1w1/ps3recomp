#ifndef PS3_VFS_MODS_H
#define PS3_VFS_MODS_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
/* If a mod replaces this host path, put the mod's file in its place and
 * return 1. For reads only: opens for writing and deletes keep their path. */
int ps3_vfs_mod_path(char* host_path, size_t cap);
#ifdef __cplusplus
}
#endif
#endif
