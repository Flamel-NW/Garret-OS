#include "vfs.h"

#include "assert.h"
#include "errno.h"
#include "inode.h"
#include "list.h"
#include "pmm.h"
#include "sem.h"
#include "string.h"
#include "unistd.h"
#include "fs.h"


struct vfs_dev {
    const char* name;           // device name
    struct inode* node;         // device inode
    struct fs* fs;              // mounted filesystem
    bool mountable;             // whether a filesystem can be mounted
    struct list dev_link;       // link in the device list
};

#define LIST2VFS_DEV(member, list) \
    TO_STRUCT(struct vfs_dev, member, (list))


static struct list g_vfs_dev_list;
static struct semaphore g_vfs_dev_list_sem;


void init_vfs_dev_list() {
    init_list(&g_vfs_dev_list);
    init_sem(&g_vfs_dev_list_sem, 1);
}

// 调用方已持有设备链表锁
static bool check_dev_name_conflict(const char* name) {
    struct list* list = &g_vfs_dev_list;
    while ((list = list->next) != &g_vfs_dev_list) {
        struct vfs_dev* vdev = LIST2VFS_DEV(dev_link, list);
        if (strcmp(vdev->name, name) == 0)
            return true;
    }
    return false;
}

i32 add_vfs_dev(const char* name, struct inode* node, bool mountable) {
    ASSERT(name != NULL);
    ASSERT(check_inode_type(node, INODE_DEV));

    u64 len = strlen(name);
    if (len > MAX_DEV_NAME_LEN)
        return -E_TOO_BIG;

    char* dev_name = malloc(len + 1);
    if (!dev_name)
        return -E_NO_MEM;
    memcpy(dev_name, name, len + 1);

    struct vfs_dev* vdev = malloc(sizeof(struct vfs_dev));
    if (!vdev) {
        free(dev_name, len + 1);
        return -E_NO_MEM;
    }

    vdev->name = dev_name;
    vdev->node = node;
    vdev->fs = NULL;
    vdev->mountable = mountable;

    down(&g_vfs_dev_list_sem);
    if (check_dev_name_conflict(dev_name)) {
        up(&g_vfs_dev_list_sem);
        free(vdev, sizeof(struct vfs_dev));
        free(dev_name, len + 1);
        return -E_EXISTS;
    }
    add_list(&g_vfs_dev_list, g_vfs_dev_list.next, &vdev->dev_link);
    up(&g_vfs_dev_list_sem);
    return 0;
}

i32 get_dev_root(const char* name, struct inode** node_store) {
    ASSERT(name != NULL);
    i32 ret = -E_NO_DEV;

    down(&g_vfs_dev_list_sem);
    struct list* list = &g_vfs_dev_list;
    while ((list = list->next) != &g_vfs_dev_list) {
        struct vfs_dev* vdev = LIST2VFS_DEV(dev_link, list);
        if (strcmp(vdev->name, name) != 0)
            continue;

        struct inode* node = NULL;
        if (vdev->fs) {
            node = vdev->fs->get_root(vdev->fs);
        } else if (!vdev->mountable) {
            node = vdev->node;
            inc_inode_ref_count(node);
        }

        if (node) {
            *node_store = node;
            ret = 0;
        } else {
            ret = -E_NA_DEV;
        }
        break;
    }
    up(&g_vfs_dev_list_sem);
    return ret;
}

const char* get_dev_name(struct fs* fs) {
    if (!fs)
        return NULL;

    const char* name = NULL;
    down(&g_vfs_dev_list_sem);
    struct list* list = &g_vfs_dev_list;
    while ((list = list->next) != &g_vfs_dev_list) {
        struct vfs_dev* vdev = LIST2VFS_DEV(dev_link, list);
        if (vdev->fs == fs) {
            name = vdev->name;
            break;
        }
    }
    up(&g_vfs_dev_list_sem);
    return name;
}
