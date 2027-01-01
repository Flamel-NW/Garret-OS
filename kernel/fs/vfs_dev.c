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
static struct vfs_dev* get_vfs_dev_nolock(const char* name) {
    struct list* list = &g_vfs_dev_list;
    while ((list = list->next) != &g_vfs_dev_list) {
        struct vfs_dev* vdev = LIST2VFS_DEV(dev_link, list);
        if (strcmp(vdev->name, name) == 0)
            return vdev;
    }
    return NULL;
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
    if (get_vfs_dev_nolock(dev_name)) {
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

        if (vdev->fs) {
            ret = vdev->fs->get_root(vdev->fs, node_store);
        } else if (!vdev->mountable) {
            if (inc_inode_ref_count(vdev->node)) {
                *node_store = vdev->node;
                ret = 0;
            } else {
                ret = -E_MAX_OPEN;
            }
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

i32 mount_vfs_dev(const char* name,
        i32 (*mount) (struct device* dev, struct fs** fs_store)) {
    if (!name || !mount)
        return -E_INVAL;

    i32 ret;
    down(&g_vfs_dev_list_sem);
    struct vfs_dev* vdev = get_vfs_dev_nolock(name);
    if (!vdev || !vdev->mountable) {
        ret = -E_NO_DEV;
    } else if (vdev->fs) {
        ret = -E_BUSY;
    } else {
        struct fs* fs = NULL;
        ret = mount(inode2dev(vdev->node), &fs);
        if (!ret) {
            ASSERT(fs != NULL && fs->get_root != NULL);
            vdev->fs = fs;
        }
    }
    up(&g_vfs_dev_list_sem);
    return ret;
}

// 调用方持有设备链表锁，且设备已挂载
static i32 unmount_vfs_dev_nolock(struct vfs_dev* vdev) {
    struct fs* fs = vdev->fs;
    ASSERT(fs != NULL && fs->sync != NULL && fs->unmount != NULL);

    i32 ret = fs->sync(fs);
    if (!ret)
        ret = fs->unmount(fs);
    if (!ret)
        vdev->fs = NULL;
    return ret;
}

i32 unmount_vfs_dev(const char* name) {
    if (!name)
        return -E_INVAL;

    i32 ret;
    down(&g_vfs_dev_list_sem);
    struct vfs_dev* vdev = get_vfs_dev_nolock(name);
    if (!vdev || !vdev->mountable) {
        ret = -E_NO_DEV;
    } else if (!vdev->fs) {
        ret = -E_INVAL;
    } else {
        ret = unmount_vfs_dev_nolock(vdev);
    }
    up(&g_vfs_dev_list_sem);
    return ret;
}

i32 unmount_vfs_devs() {
    i32 first_error = 0;

    down(&g_vfs_dev_list_sem);
    struct list* list = &g_vfs_dev_list;
    while ((list = list->next) != &g_vfs_dev_list) {
        struct vfs_dev* vdev = LIST2VFS_DEV(dev_link, list);
        if (!vdev->mountable || !vdev->fs)
            continue;

        i32 ret = unmount_vfs_dev_nolock(vdev);
        if (ret && !first_error)
            first_error = ret;
    }
    up(&g_vfs_dev_list_sem);
    return first_error;
}

i32 sync_vfs() {
    i32 first_error = 0;

    down(&g_vfs_dev_list_sem);
    struct list* list = &g_vfs_dev_list;
    while ((list = list->next) != &g_vfs_dev_list) {
        struct vfs_dev* vdev = LIST2VFS_DEV(dev_link, list);
        struct fs* fs = vdev->fs;
        if (!fs)
            continue;

        ASSERT(fs->sync != NULL);
        i32 ret = fs->sync(fs);
        if (ret && !first_error)
            first_error = ret;
    }
    up(&g_vfs_dev_list_sem);
    return first_error;
}

void cleanup_vfs() {
    down(&g_vfs_dev_list_sem);
    struct list* list = &g_vfs_dev_list;
    while ((list = list->next) != &g_vfs_dev_list) {
        struct vfs_dev* vdev = LIST2VFS_DEV(dev_link, list);
        struct fs* fs = vdev->fs;
        if (!fs)
            continue;

        ASSERT(fs->cleanup != NULL);
        fs->cleanup(fs);
    }
    up(&g_vfs_dev_list_sem);
}
