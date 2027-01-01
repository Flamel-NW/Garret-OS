#include "sysfile.h"

#include "errno.h"
#include "file.h"
#include "pmm.h"
#include "proc.h"
#include "unistd.h"
#include "vmm.h"
#include "stat.h"
#include "string.h"
#include "dirent.h"
#include "iobuf.h"
#include "vfs.h"


static i32 copy_path(struct vm_manager* vmm, char* dst, const char* src) {
    u64 remaining = MAX_FILE_PATH_LEN + 1;

    // 每次只复制到当前页末，路径已经结束时不要求下一页可读。
    while (remaining) {
        u64 len = PAGE_SIZE - get_offset((u64) src);
        if (len > remaining)
            len = remaining;
        if (!copy_from_user(vmm, dst, src, len, false))
            return -E_INVAL;

        for (u64 i = 0; i < len; i++) {
            if (dst[i] == '\0')
                return 0;
        }
        src += len;
        dst += len;
        remaining -= len;
    }
    return -E_INVAL;
}

i32 do_open(const char* user_path, u32 open_flags) {
    _Static_assert(MAX_FILE_PATH_LEN + 1 <= PAGE_SIZE, "path exceeds one page");

    struct vm_manager* vmm = g_curr_proc->vmm;
    if (!vmm || !user_path)
        return -E_INVAL;

    struct page* page = alloc_page();
    if (!page)
        return -E_NO_MEM;

    char* path = (char*) page2va(page);
    lock_vmm(vmm);
    i32 ret = copy_path(vmm, path, user_path);
    unlock_vmm(vmm);

    if (!ret)
        ret = open_file(path, open_flags);
    free_page(page);
    return ret;
}

i32 do_unlink(const char* user_path) {
    struct vm_manager* vmm = g_curr_proc->vmm;
    if (!vmm || !user_path)
        return -E_INVAL;

    struct page* page = alloc_page();
    if (!page)
        return -E_NO_MEM;

    char* path = (char*) page2va(page);
    lock_vmm(vmm);
    i32 ret = copy_path(vmm, path, user_path);
    unlock_vmm(vmm);

    if (!ret)
        ret = unlink_vfs_file(path);
    free_page(page);
    return ret;
}

i32 do_read(i32 fd, void* user_buf, u64 len) {
    if (!len)
        return 0;

    struct vm_manager* vmm = g_curr_proc->vmm;
    if (!vmm || !user_buf)
        return -E_INVAL;
    if (len > INT32_MAX)
        return -E_TOO_BIG;

    if (!check_fd_access(fd, true, false))
        return -E_INVAL;

    struct page* page = alloc_page();
    if (!page)
        return -E_NO_MEM;

    u8* buf = (u8*) page2va(page);
    u8* dst = (u8*) user_buf;
    u64 total = 0;
    i32 ret = 0;

    while (total < len) {
        u64 remaining = len - total;
        u64 size = remaining < PAGE_SIZE ? remaining : PAGE_SIZE;
        u64 copied;

        ret = read_file(fd, buf, size, &copied);
        if (!copied)
            break;

        ASSERT(copied <= size);
        lock_vmm(vmm);
        if (copy_to_user(vmm, dst + total, buf, copied))
            total += copied;
        else if (!ret)
            ret = -E_INVAL;
        unlock_vmm(vmm);

        if (ret)
            break;
    }

    free_page(page);
    return total ? (i32) total : ret;
}

i32 do_write(i32 fd, const void* user_buf, u64 len) {
    if (!len)
        return 0;

    struct vm_manager* vmm = g_curr_proc->vmm;
    if (!vmm || !user_buf)
        return -E_INVAL;
    if (len > INT32_MAX)
        return -E_TOO_BIG;

    struct file* file;
    i32 ret = acquire_file_write(fd, &file);
    if (ret)
        return ret;

    struct page* page = alloc_page();
    if (!page) {
        release_file_write(file);
        return -E_NO_MEM;
    }

    u8* buf = (u8*) page2va(page);
    const u8* src = (const u8*) user_buf;
    u64 total = 0;

    while (total < len) {
        u64 remaining = len - total;
        u64 size = remaining < PAGE_SIZE ? remaining : PAGE_SIZE;
        u64 copied;

        lock_vmm(vmm);
        if (!copy_from_user(vmm, buf, src + total, size, false))
            ret = -E_INVAL;
        unlock_vmm(vmm);
        if (ret)
            break;

        ret = write_fd_entry(file, buf, size, &copied);
        ASSERT(copied <= size);
        total += copied;
        if (ret || !copied)
            break;
    }

    release_file_write(file);
    free_page(page);
    return total ? (i32) total : ret;
}

i32 do_fstat(i32 fd, struct stat* user_stat) {
    struct vm_manager* vmm = g_curr_proc->vmm;
    if (!vmm || !user_stat)
        return -E_INVAL;

    struct stat stat;
    memset(&stat, 0, sizeof(struct stat));
    i32 ret = fstat_file(fd, &stat);
    if (ret)
        return ret;

    lock_vmm(vmm);
    if (!copy_to_user(vmm, user_stat, &stat, sizeof(struct stat)))
        ret = -E_INVAL;
    unlock_vmm(vmm);

    return ret;
}

i32 do_getcwd(char* user_buf, u64 len) {
    struct vm_manager* vmm = g_curr_proc->vmm;
    if (!vmm || !user_buf || !len)
        return -E_INVAL;

    lock_vmm(vmm);
    bool is_valid = check_vmm(vmm, (u64) user_buf, len, true);
    unlock_vmm(vmm);
    if (!is_valid)
        return -E_INVAL;

    struct page* page = alloc_page();
    if (!page)
        return -E_NO_MEM;

    // VFS 在内核页中拼接路径，成功后只写回实际路径和末尾的 '\0'。
    char* path = (char*) page2va(page);
    struct iobuf iob;
    init_iobuf(&iob, path, len < PAGE_SIZE ? len : PAGE_SIZE, 0);
    i32 ret = get_curr_dir_path(&iob);
    if (!ret) {
        lock_vmm(vmm);
        if (!copy_to_user(vmm, user_buf, path, iobuf_used(&iob)))
            ret = -E_INVAL;
        unlock_vmm(vmm);
    }
    free_page(page);
    return ret;
}

i32 do_get_dir_entry(i32 fd, struct dirent* user_dirent) {
    struct vm_manager* vmm = g_curr_proc->vmm;
    if (!vmm || !user_dirent)
        return -E_INVAL;

    struct dirent dirent;
    memset(&dirent, 0, sizeof(struct dirent));
    i32 ret = 0;

    lock_vmm(vmm);
    if (!copy_from_user(vmm, &dirent.offset, &user_dirent->offset,
            sizeof(dirent.offset), true))
        ret = -E_INVAL;
    unlock_vmm(vmm);
    if (ret)
        return ret;

    ret = get_file_dir_entry(fd, &dirent);
    if (ret)
        return ret;

    lock_vmm(vmm);
    if (!copy_to_user(vmm, user_dirent, &dirent, sizeof(struct dirent)))
        ret = -E_INVAL;
    unlock_vmm(vmm);

    return ret;
}
