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
#include "pipe.h"


static i32 copy_path(struct vm_manager* vmm, char* dst, const char* src) {
    _Static_assert(MAX_FILE_PATH_LEN + 1 <= PAGE_SIZE, "path exceeds one page");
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
    return -E_TOO_BIG;
}

// 单路径操作共用临时页。复制完成后先释放地址空间锁，再进入 VFS。
static i32 copy_path_page(const char* user_path, struct page** page_store) {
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

    if (ret)
        free_page(page);
    else
        *page_store = page;
    return ret;
}

i32 do_open(const char* user_path, u32 open_flags) {
    struct page* page;
    i32 ret = copy_path_page(user_path, &page);
    if (ret)
        return ret;
    ret = open_file((char*) page2va(page), open_flags);
    free_page(page);
    return ret;
}

// 调用方持有 vmm 锁。先补齐可写页，返回从起点开始连续可写的字节数。
static u64 prepare_user_output(struct vm_manager* vmm, void* dst, u64 len) {
    u64 ready = 0;
    while (ready < len) {
        u64 addr = (u64) dst + ready;
        if (!get_user_page(vmm, addr, true))
            break;
        u64 size = PAGE_SIZE - get_offset(addr);
        if (size > len - ready)
            size = len - ready;
        ready += size;
    }
    return ready;
}

i32 do_pipe(i32 user_fds[2]) {
    struct vm_manager* vmm = g_curr_proc->vmm;
    if (!vmm || !user_fds)
        return -E_INVAL;

    i32 fds[2];
    i32 ret = open_pipe(fds);
    if (ret)
        return ret;

    // 数组可能跨页，先确认两端都能写回，避免只写入第一个描述符。
    lock_vmm(vmm);
    bool copied = prepare_user_output(vmm, user_fds, sizeof(fds)) == sizeof(fds) &&
                  copy_to_user(vmm, user_fds, fds, sizeof(fds));
    unlock_vmm(vmm);
    if (!copied) {
        close_file(fds[0]);
        close_file(fds[1]);
        return -E_INVAL;
    }
    return 0;
}

i32 do_paths(const char* user_target, const char* user_path, i32 (*op)(char*, char*)) {
    struct vm_manager* vmm = g_curr_proc->vmm;
    if (!vmm || !user_target || !user_path || !op)
        return -E_INVAL;

    struct page* target_page = alloc_page();
    if (!target_page)
        return -E_NO_MEM;
    struct page* path_page = alloc_page();
    if (!path_page) {
        free_page(target_page);
        return -E_NO_MEM;
    }

    char* target = (char*) page2va(target_page);
    char* path = (char*) page2va(path_page);
    lock_vmm(vmm);
    i32 ret = copy_path(vmm, target, user_target);
    if (!ret)
        ret = copy_path(vmm, path, user_path);
    unlock_vmm(vmm);

    if (!ret)
        ret = op(target, path);
    free_page(path_page);
    free_page(target_page);
    return ret;
}

i32 do_readlink(const char* user_path, char* user_buf, u64 len) {
    struct vm_manager* vmm = g_curr_proc->vmm;
    if (!user_buf || !len)
        return -E_INVAL;

    struct page* page;
    i32 ret = copy_path_page(user_path, &page);
    if (ret)
        return ret;
    char* path = (char*) page2va(page);

    // 查找结束后原路径不再使用，复用该页存放目标，只写回实际读出的字节。
    struct iobuf iob;
    init_iobuf(&iob, path, len < MAX_FILE_PATH_LEN ? len : MAX_FILE_PATH_LEN, 0);
    ret = readlink_vfs_file(path, &iob);
    if (!ret) {
        u64 copied = iobuf_used(&iob);
        lock_vmm(vmm);
        ret = copy_to_user(vmm, user_buf, path, copied) ? (i32) copied : -E_INVAL;
        unlock_vmm(vmm);
    }
    free_page(page);
    return ret;
}

i32 do_path(const char* user_path, i32 (*op)(char* path)) {
    struct page* page;
    i32 ret = copy_path_page(user_path, &page);
    if (ret)
        return ret;
    ret = op((char*) page2va(page));
    free_page(page);
    return ret;
}

i32 do_unlink_if_same(const char* user_path, i32 fd) {
    struct page* page;
    i32 ret = copy_path_page(user_path, &page);
    if (ret)
        return ret;
    ret = unlink_file_if_same((char*) page2va(page), fd);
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

    struct stat stat;
    bool is_pipe = !fstat_file(fd, &stat) && (stat.st_mode & S_IFMT) == S_IFIFO;
    if (is_pipe && len > PIPE_BUF_SIZE)
        len = PIPE_BUF_SIZE;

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

        // 先确认能写回的范围，再推进文件偏移或消费输入。阻塞期间不持有 vmm 锁。
        lock_vmm(vmm);
        u64 ready = prepare_user_output(vmm, dst + total, size);
        unlock_vmm(vmm);
        if (!ready) {
            ret = -E_INVAL;
            break;
        }

        ret = read_file(fd, buf, ready, &copied);
        if (!copied)
            break;

        ASSERT(copied <= ready);
        lock_vmm(vmm);
        if (copy_to_user(vmm, dst + total, buf, copied))
            total += copied;
        else if (!ret)
            ret = -E_INVAL;
        unlock_vmm(vmm);

        // 写端仍打开时，再次读取空管道会阻塞。
        if (ret || is_pipe || ready < size)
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
