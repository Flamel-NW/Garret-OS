#ifndef __KERNEL_FS_VFS_H__
#define __KERNEL_FS_VFS_H__

#include "defs.h"


struct inode;
struct fs;
struct iobuf;
struct device;

void init_vfs();
void init_vfs_dev_list();

i32 sync_vfs();
void cleanup_vfs();

i32 add_vfs_dev(const char* name, struct inode* node, bool mountable);

i32 mount_vfs_dev(const char* name,
                  i32 (*mount) (struct device* dev, struct fs** fs_store));
i32 unmount_vfs_dev(const char* name);
i32 unmount_vfs_devs();

i32 get_dev_root(const char* name, struct inode** node_store);
const char* get_dev_name(struct fs* fs);

i32 change_dir(char* path);
i32 get_curr_dir(struct inode** dir_store);
i32 set_curr_dir(struct inode* dir);
i32 get_curr_dir_path(struct iobuf* iob);

i32 lookup_path(char* path, u32 open_flags, struct inode** node_store);
i32 lookup_parent(char* path, struct inode** node_store, char** sub_path_store);

i32 open_vfs_file(char* path, u32 open_flags, struct inode** node_store);
i32 close_vfs_file(struct inode* node);
i32 make_vfs_dir(char* path);
i32 remove_vfs_dir(char* path);
i32 link_vfs_file(char* old_path, char* new_path);
i32 symlink_vfs_file(char* target, char* path);
i32 rename_vfs_file(char* old_path, char* new_path);
i32 readlink_vfs_file(char* path, struct iobuf* iob);
i32 unlink_vfs_file(char* path);
i32 unlink_vfs_file_if_same(char* path, struct inode* expected);

i32 get_bootfs(struct inode** node_store);
i32 set_bootfs(char* fs_name);

#endif // __KERNEL_FS_VFS_H__
