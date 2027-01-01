# Garret-OS iFAT v1 文件系统实现报告

iFAT（Inode-based File Allocation Table）是 Garret-OS 用于加载用户程序和存放文件的文件系统。内核启动时将 iFAT 镜像挂载到 `disk:`，通过 VFS 按路径打开 ELF。用户程序可以在同一卷上管理多级目录、读写普通文件、创建硬链接和软链接。

**目录项保存名称和 inode 编号，inode 记录文件属性和首块号，FAT 记录后续块号。** 同一 inode 可以有多个硬链接，共享一条块链。软链接有独立的 inode 和数据块，保存目标路径。inode 的类型字段和 FAT 表项分别标识空闲 inode 与空闲块，卷内无需额外的分配位图。

v1 面向能将整张 FAT 驻留内存的小卷。默认镜像为 16 MiB，除根目录外有 254 个可分配的 inode。在同一次启动中，卸载并重新挂载同一卷后仍可读回已同步的数据。重新启动 QEMU 会重新载入内核中的初始镜像。

## 1. 从镜像构建到程序执行

| 阶段 | 实现与数据流 |
| --- | --- |
| 生成镜像 | [Makefile](Makefile) 按启动程序和打包模式选择 `user/*.out`，交给 [mkifat.py](tools/mkifat.py)。工具去掉文件名末尾的 `.out`，将普通文件写入根目录，在临时文件中完成镜像后再替换输出文件 |
| 接入设备 | 链接器把 `ifat.img` 作为二进制数据放入内核的[可写数据段](kernel.ld)。[启动根页表](kernel/init/entry.S) 独占完整的 4 KiB，末项留零，镜像与页表互不重叠。[Ramdisk](kernel/driver/ramdisk.c) 用镜像起止地址初始化 `DEV_DISK`，每 512 字节对应一个扇区。独立的 `DEV_SWAP` 使用 [32 KiB 缓冲区](kernel/driver/ide.h) |
| 挂载与启动 | [init_fs](kernel/fs/fs.c) 初始化 VFS，注册块设备 `disk`，调用 [mount_vfs_dev](kernel/fs/vfs_dev.c) 挂载 iFAT。[init_main](kernel/proc/proc.c) 通过 [set_bootfs](kernel/fs/vfs.c) 设置启动根和当前工作目录 |
| 加载 ELF | [do_execve](kernel/proc/proc.c) 以只读方式打开指定路径。`load_bin` 检查文件类型、ELF 头、程序头表和可加载段范围。`read_bin` 按偏移定位并读取。短读或可加载段按页对齐后重叠，均返回 `-E_INVAL_ELF` |

以 `make build-hello` 为例，构建目标选择 [hello](user/hello.c)，镜像中的路径为 `disk:/hello`。启动时 `user_main` 把相对路径 `hello` 交给 `kernel_execve`。加载器与用户程序共用 [文件层](kernel/fs/file.c) 的打开、定位、读取和关闭接口。

`make build-sh` 将全部用户程序打包并启动 [Shell](user/sh.c)。`make build-all TEST=ls` 打包同一组程序，启动后由 [ls](user/ls.c) 列出根目录。命令和管道示例见 [README](README.md#shell-使用)。

**只有新映像和参数栈都准备好，`exec` 才替换当前进程的地址空间。** 加载失败时，原程序可以继续处理错误。代价是加载期间新旧映像同时占用内存。

1. **保留原文件表**　`do_execve` 先把路径和参数复制到内核，再复制文件表。[close_files](kernel/fs/fs.c) 只在副本中关闭编号大于 1 的描述符，保留标准输入、标准输出及其重定向状态。可执行文件在副本中打开，加载结束后无论成功与否都关闭。
2. **构造新映像**　`load_bin` 在分配新地址空间前检查入口是否按 2 字节对齐，避免写入 `sepc` 时丢失最低位。加载时还要求入口落在可执行段由文件提供的字节范围内。任一条件不满足都返回 `-E_INVAL_ELF`。加载器在新页表中映射程序段和用户栈，通过 [copy_to_vmm](kernel/mm/vmm.c) 写入参数字符串、`argc` 和 `argv`。普通系统调用的 `copy_to_user` 仍限于当前进程的地址空间。
3. **成功切换或失败返回**　[replace_curr_vmm](kernel/proc/proc.c) 切换页表、刷新 TLB 并释放对旧地址空间的引用。内核执行 `fence.i`，设置用户栈指针和入口地址，最后释放对旧文件表的引用。若打开或加载失败，内核回收已分配的新资源，恢复原文件表，向原程序返回错误码。

[Shell 的 runcmd](user/sh.c) 在重定向输出或连接管道写端前备份标准输出。执行外部命令时，先把原命令名交给 `exec`。若命令名不含 `/` 和 `:`、长度不超过 255 字节，且首次调用返回 `-E_NOENT`，Shell 会在名称前加 `/` 再试一次，保留原来的 `argv`。这条规则只用于 Shell 查找程序，内核始终按传入的路径执行。

最终加载失败时，子进程用备份恢复输出并报告出错的路径。重定向在 `exec` 前完成，文件创建和截断的效果会保留。父进程通过 `wait_pipeline` 回收全部子进程，取管道末段的退出状态。脚本正常读到末尾时返回最后一条非空命令的状态，具体用法见 [Shell 使用](README.md#链接脚本与管道)。

## 2. 磁盘格式

[内核结构定义](kernel/fs/ifat.h) 与 [镜像生成工具](tools/mkifat.py) 使用相同的磁盘布局。块号从 0 开始，块大小固定为 4096 字节，多字节整数均为小端无符号数。每块可容纳 1024 个 FAT 表项。设卷共 N 块，FAT 占 F = ⌈N / 1024⌉ 块，数据区首块 D = 2 + F。

| 区域 | 块号 | 内容 |
| --- | --- | --- |
| 超级块 | 0 | 前 16 字节依次为 ASCII 标识 `iFAT`、版本 1、块大小、总块数，各占 4 字节，其余字节为 0 |
| inode 表 | 1 | 256 项，每项 16 字节。0 号保留，1 号为根目录，2～255 号可分配 |
| FAT | 2 至 D−1 | 每项 4 字节，直接用磁盘块号作下标 |
| 数据区 | D 至 N−1 | 普通文件、目录和软链接的块链。`mkifat.py` 从 D 开始分配根目录 |

默认卷有 4096 块，FAT 位于块 2～5，inode 表和 FAT 共占 20 KiB。只含 `.` 和 `..` 的根目录占用块 6，剩余 4089 个空闲块。以仅装入 `hello` 的镜像为例，若 ELF 占 6 块，卷内就剩余 4083 个空闲块。

### 2.1 磁盘 inode

| 字节偏移 | 类型 | 字段 | 约束 |
| ---: | --- | --- | --- |
| 0 | u64 | `size` | 普通文件、目录或软链接目标的字节长度 |
| 8 | u32 | `first_block` | 空文件为 0，非空文件指向数据区 |
| 12 | u16 | `type` | 0 表示空闲，已分配项使用 [S_IFREG、S_IFDIR 或 S_IFLNK](lib/stat.h) |
| 14 | u16 | `nlinks` | 指向该 inode 的目录项数，包含目录中的 `.` 和 `..` 所贡献的链接 |

分配时从 2 号开始查找空闲槽位，回收时将整项清零。每个文件的链长等于 ⌈size / 4096⌉。`fstat` 返回的 `st_blocks` 以 4096 字节的文件系统块为单位。空文件占一个 inode，不占数据块。

软链接沿用 v1 的 16 字节 inode 布局。目标长度为 1～4095 字节，恰好占用一个数据块，`size` 只计路径字节。挂载时检查链长和目标内容，拒绝长度越界或目标中含零字节的镜像。挂载不解析路径，允许目标暂时不存在，也允许存在循环链接。

### 2.2 FAT 与块定位

| 表项值 | 含义 |
| --- | --- |
| 0 | 空闲数据块 |
| D 至 N−1 | 同一条链的下一块 |
| `0xFFFFFFFE` | 元数据块或 FAT 尾部超出卷容量的表项 |
| `0xFFFFFFFF` | 链尾（EOC） |

[块管理逻辑](kernel/fs/ifat_inode.c) 顺序扫描数据区，把空闲块暂标为链尾，清零并成功写入设备后再接入文件。写零失败时将该表项恢复为空闲。释放尾链时，保留部分的末块改为 EOC。释放全链时，首块号恢复为 0。

从首块定位逻辑块 k 需要沿链前进 k 次。每个活动 inode 缓存最近一次定位的逻辑块号与磁盘块号，访问更大的逻辑块号时可从缓存位置继续，访问更早的块时从首块重新查找。截断改变长度后缓存失效。

### 2.3 目录项

目录紧密排列 260 字节的定长记录。每项前 4 字节为 inode 编号，后 256 字节存放以零结尾的名称。名称非空，区分大小写，同一目录内唯一，最长 [255 字节](lib/unistd.h)，禁止包含 `/` 和 `:`。

前两项固定为 `.` 和 `..`，分别指向自身和父目录。根目录的这两项都指向 1 号 inode。空目录长 520 字节。记录允许跨块，例如序号 15 的记录从字节偏移 3900 开始，前 196 字节位于第一块，后 64 字节位于第二块。

**目录的链接数等于 2 加上直接子目录数。** 非根目录的两个基础链接来自父目录中的名称和自身的 `.`，根目录则来自自身的 `.` 和 `..`。每个直接子目录的 `..` 再贡献一次链接。普通文件和软链接只增加所在目录的记录数，不改变该目录的链接数。

## 3. 挂载与一致性校验

[mount_ifat](kernel/fs/ifat_fs.c) 为卷分配临时块缓冲区，读取超级块，再用一段连续内存载入 inode 表和 FAT。只有以下检查全部通过，VFS 才会保存挂载结果。

1. **卷边界**　检查标识、版本、块大小和超级块保留区。要求 D < N，N 同时受设备块数和 `0xFFFFFFFE` 两个上限约束。元数据区和 FAT 尾部的无效项必须标为保留。
2. **inode 与块链**　检查空闲项是否清零、已分配项的类型和链接数是否合法、1 号 inode 是否为目录。按文件长度限定遍历次数，要求每个块号都在数据区内，最后一步恰好到达 EOC。两条合法链一旦相交就会共享链尾，因此记录各链尾即可发现共享块。所有链长之和还必须等于 FAT 中已分配的数据块数。
3. **目录树**　[check_ifat_dirs_nolock](kernel/fs/ifat_inode.c) 从根目录广度优先遍历，核对名称、目标 inode、`.`、`..` 和父子关系。临时哈希表检查同目录重名，父目录表防止目录被重复访问。最后逐个核对实际链接数与 `nlinks`，拒绝不可达的已分配 inode。

格式错误返回 `-E_INVAL`，内存不足返回 `-E_NO_MEM`，设备错误向上传递。挂载失败时释放已分配的资源。校验覆盖元数据与目录结构，普通文件内容没有校验和。

## 4. 文件与目录操作

[用户库](user/lib/syscall.c) 通过 [系统调用表](kernel/syscall/syscall.c) 进入内核。[sysfile.c](kernel/fs/sysfile.c) 处理用户路径和缓冲区，[文件层](kernel/fs/file.c) 管理描述符与偏移，VFS 解析路径后通过 [inode 操作表](kernel/fs/inode.h) 调用 iFAT。文件和目录的数据最终经 [块设备](kernel/fs/dev_disk.c) 读写 Ramdisk。

### 4.1 路径、创建与枚举

[VFS 路径解析](kernel/fs/vfs_lookup.c) 支持四种起点。相对路径从当前工作目录开始，`/` 从启动根开始，`:/` 从当前卷的根目录开始，`disk:/` 显式指定设备。路径上限为 4095 字节。中间分量和以斜杠结尾的目标必须是目录。[get_root](kernel/fs/fs.h) 通过输出参数交回根 inode，返回值保留 [get_ifat_root](kernel/fs/ifat_fs.c) 遇到的具体错误，例如 `-E_NO_MEM` 或 `-E_MAX_OPEN`。

[copy_path](kernel/fs/sysfile.c) 按页复制用户路径，最多读取 4096 字节，包含结尾的 `\0`。若这 4096 字节均可读但没有终止符，返回 `-E_TOO_BIG`（−12）。若找到终止符前就遇到不可读的用户页，返回 `-E_INVAL`（−3）。路径已在本页结束时，无需下一页可读。

[打开文件](kernel/fs/vfs_file.c) 时，只有指定 `O_CREATE` 且末级名称缺失才创建普通文件。iFAT 在卷锁内复查名称，分配 inode 并向目录末尾追加记录。创建失败时恢复原目录长度并归还新增资源。指定 `O_CREATE` 和 `O_EXCL` 时，已有同名项返回 `-E_EXISTS`。

`sys_get_dir_entry` 使用调用者保存的 [dirent.offset](lib/dirent.h) 作为下一项的序号。从 0 开始，每成功读取一项加一，到末尾返回 `-E_NOENT`。删除可能改变目录项顺序。

创建和删除目录时，VFS 只解析到父目录。末级名称和末尾斜杠的处理见[第 4.6 节](#46-多级目录管理)。

### 4.2 读写、定位与截断

| 操作 | 行为 |
| --- | --- |
| 读取 | 对可写的用户缓冲区，最多读到文件尾，起始偏移已达或超过文件尾时返回 0 |
| 普通写入 | 整块数据直接写入，局部覆盖对已有块执行读改写。跨过文件尾时按实际写入量更新长度 |
| 定位 | `SEEK_SET`、`SEEK_CUR` 和 `SEEK_END` 分别以文件头、当前偏移和文件尾为基准。成功返回 0，失败保留原偏移。单独定位不分配数据块 |
| 越过文件尾写入 | 清零旧文件末块的未用部分，分配并清零间隔内的块。若首个用户字节写入前失败，释放新增块并保留原长度 |
| 截断 | 以可写方式打开并指定 `O_TRUNC` 时，文件长度归零，其他描述符保留原偏移。内核还支持非零长度截断，缩短时清零保留块的尾部并释放尾链，扩展时补零 |

[`do_read` 和 `do_write`](kernel/fs/sysfile.c) 使用一页内核缓冲区分段传输。零长度请求直接返回 0。非空缓冲区的请求长度超过 `INT32_MAX` 时返回 `-E_TOO_BIG`。中途出错时，系统调用优先返回已传输的字节数。没有传输数据时返回相应错误。数据块或磁盘 inode 槽位耗尽时的错误码均为 [`-E_NO_SPACE`](lib/errno.h)。

**读取前先确认用户缓冲区可写。** 每段开始时，`prepare_user_output` 在地址空间锁内逐页检查写权限，按需补页，算出从目标地址起连续可写的字节数。`do_read` 随后释放锁，再调用 [read_file](kernel/fs/file.c)，避免等待输入时占用地址空间锁。

- 首字节无法写入时返回 `-E_INVAL`，文件偏移保持不变，标准输入和管道中的数据也不会被取走。
- 跨页时若只有前缀可写，内核最多读取这部分，返回实际传输量。普通文件的偏移只增加实际读出的字节数。
- [管道](kernel/fs/pipe.c) 每次系统调用只读一批，最多 512 字节。读到可用数据后立即返回，避免为了填满缓冲区再次阻塞。

对于有效缓冲区和非零长度请求，直接读写只读目录描述符均返回 `-E_IS_DIR`。写入只读普通文件、已关闭或无效的描述符返回 `-E_INVAL`。以只读方式指定 `O_TRUNC` 时，VFS 在查找路径前返回 `-E_INVAL`。

### 4.3 追加与并发写入

**每次追加都从当时的文件尾开始。同一 inode 上的写入和截断互斥，互斥范围覆盖一次 `write` 的全部分段。** 例如向空文件追加 `A`，再定位到 0 并追加 `B`，最终内容为 `AB`。两个独立打开的追加描述符按相同顺序写入也得到 `AB`。

同一卷中，[active_inodes](kernel/fs/ifat.h) 按编号保存活动 inode。多次打开同一文件时，各描述符引用同一个内存 inode，共享文件长度、块定位缓存和写锁。

1. [open_file](kernel/fs/file.c) 将 `O_APPEND` 保存到 [file.append](kernel/fs/file.h)，并把初始偏移设为文件尾。`seek` 可以调整后续读取的位置，追加标志保持不变。
2. [do_write](kernel/fs/sysfile.c) 在分段循环前调用 `acquire_file_write`。它先在文件表锁内增加描述符引用，再释放文件表锁，随后获取 [inode.write_sem](kernel/fs/inode.h)。[truncate_inode](kernel/fs/inode.h) 使用同一把锁。
3. 每段写入通过 [iobuf.append](kernel/fs/iobuf.h) 传递追加标志。标志生效时，[io_ifat_inode_nolock](kernel/fs/ifat_inode.c) 在卷锁内读取当前文件长度，以此为写入起点。实际写入数据后，文件层将描述符偏移设为本段结束位置。
4. 所有分段结束或中途失败时，`release_file_write` 释放 inode 写锁和描述符引用。即使另一进程关闭了共享描述符，正在写入的槽位也会保留到最后一个引用释放。

卷锁保护 inode 表、FAT、活动 inode 和临时块缓冲区。分段之间可以释放卷锁，同一 inode 的写锁仍由当前写入持有。这个约束防止写入交错，读取者仍可能观察到已完成的部分。空间不足或用户缓冲区出错时也可能出现短写。

[Shell](user/sh.c) 为外部命令处理 `>` 时同时指定 `O_TRUNC` 和 `O_APPEND`。打开时截断一次，之后各进程在写锁内从文件尾写入。即使程序对标准输出执行 `seek`，下一次写入仍会追加。一次 `write` 的各段保持连续，多次 `write` 之间仍可能有其他进程写入。

### 4.4 描述符复制与删除

[dup_fd_entry](kernel/fs/file.c) 复制读写权限、追加标志和当前偏移。新旧描述符引用同一 inode，此后分别维护偏移。普通 `fork` 通过 [dup_fm](kernel/fs/fs.c) 复制文件表。[copy_fm](kernel/proc/proc.c) 收到 `CLONE_FS` 时则共享整个文件表和工作目录。

创建硬链接会增加磁盘 inode 的链接数，复制描述符只增加内存 inode 的引用数和打开数。

| 计数 | 含义与上限 |
| --- | --- |
| [磁盘 inode 的 nlinks](kernel/fs/ifat.h) | 指向该 inode 的目录项数。硬链接数达到 `u16` 上限后，再创建硬链接返回 `-E_MAX_LINKS` |
| [内存 inode 的 ref_count](kernel/fs/inode.c) | 包括打开文件、路径查找、工作目录和启动根持有的引用。最大值为 `MAX_INODE_COUNT - 1`，即 65535 |
| [内存 inode 的 open_count](kernel/fs/inode.h) | 每个打开的描述符持有一次打开引用。增加打开数前必须先取得 inode 引用，始终满足 `open_count <= ref_count` |

达到引用上限后，再次调用 `inc_inode_ref_count` 会返回 0 并保留原计数，调用方返回 `-E_MAX_OPEN`。`dup` 会归还预留的描述符槽位。`fork` 或 `exec` 复制文件表中途失败时，`copy_fm` 用 [del_fm](kernel/fs/fs.c) 释放副本已取得的工作目录和描述符引用，原文件表保持可用。

[SYS_UNLINK](lib/unistd.h) 经 [do_path](kernel/fs/sysfile.c)、[unlink_vfs_file](kernel/fs/vfs_file.c) 到达 [ifat_unlink](kernel/fs/ifat_inode.c)。删除普通文件或软链接的名称时，用末项填补被删位置，再截短目录并减少对应 inode 的链接数。删除末项时直接截短。删除软链接不影响它指向的文件。覆盖或截断失败时尝试恢复原记录，恢复也失败时发出警告并返回 `-E_UNSPECIFIED`。对普通目录名调用 `sys_unlink` 返回 `-E_IS_DIR`，删除空目录使用 `sys_rmdir`。

目录项删除后，旧描述符仍可访问原文件，同名新文件可使用另一个 inode。最后一个内存引用释放时，`ifat_reclaim` 从活动表中移除 inode。此时若 `nlinks` 也为 0，当前挂载才可复用该 inode 槽位和数据块。提前调用 `fsync` 只会在[写盘副本](#5-同步卸载与实现边界)中释放这些资源。

### 4.5 硬链接与软链接

| 命令 | [用户接口](user/lib/syscall.h) | 目录项与数据 |
| --- | --- | --- |
| [ln hello alias](user/ln.c) | `sys_link` | 为 `hello` 的 inode 增加一个名称 `alias`。两者共享文件内容、长度和链接数 |
| [ln -s alias hi](user/ln.c) | `sys_symlink` | 创建独立的软链接 `hi`，保存路径 `alias`。目标的链接数不变 |
| [readlink hi](user/readlink.c) | `sys_readlink` | 读取目标文本 `alias`。缓冲区不足时只复制能容纳的前缀，返回实际字节数，不追加 `\0` |

命令行工具 [readlink](user/readlink.c) 在目标文本后追加换行，再写入标准输出。若 `sys_write` 只写出一部分，工具从剩余字节继续写。写入返回负值时原样返回错误，返回 0 时以 `-E_UNSPECIFIED` 退出，避免无限重试。

**硬链接**　[link_vfs_file](kernel/fs/vfs_file.c) 要求源 inode 与新名称的父目录属于同一个文件系统，跨卷返回 `-E_XDEV`。若源路径末级是软链接，硬链接指向软链接本身。[ifat_link](kernel/fs/ifat_inode.c) 在卷锁内检查源仍有名称，拒绝目录、重名和链接数溢出，分别返回 `-E_IS_DIR`、`-E_EXISTS` 和 `-E_MAX_LINKS`。目录项追加成功后才递增 `nlinks`。新增名称可能使目录扩展，但无需复制源文件或分配新 inode。

**软链接**　[ifat_symlink](kernel/fs/ifat_inode.c) 先分配 inode，写完目标路径后再追加目录项。任何一步失败都会回收本次新分配的块和 inode。[路径解析器](kernel/fs/vfs_lookup.c) 将目标和剩余路径拼接。相对目标从链接所在目录继续查找，带根目录或设备前缀的目标按对应起点解析。一次路径查找最多展开 10 个软链接，超过时返回 `-E_LOOP`。拼接结果超过 4095 字节时返回 `-E_TOO_BIG`。

通常 `open` 和 `exec` 跟随软链接。`O_CREATE` 可以通过悬空链接创建目标文件，配合 `O_EXCL` 时遇到已有链接返回 `-E_EXISTS`。`O_RDONLY | O_NOFOLLOW` 可打开末级软链接本身，读取其内容和属性。中间分量仍会展开，末尾的 `/` 要求解析到目录。[ls -l](user/ls.c) 利用该规则显示 `hi -> alias`，也能列出悬空或循环链接。

### 4.6 多级目录管理

| Shell 命令 | [用户接口](user/lib/syscall.h) | [系统调用号](lib/unistd.h) | VFS 入口 |
| --- | --- | --- | --- |
| [mkdir](user/mkdir.c) | `sys_mkdir` | `SYS_MKDIR`（126） | [make_vfs_dir](kernel/fs/vfs_file.c) |
| [cd](user/sh.c) | `sys_chdir` | `SYS_CHDIR`（120） | [change_dir](kernel/fs/vfs_path.c) |
| [pwd](user/pwd.c) | `sys_getcwd` | `SYS_GETCWD`（121） | [get_curr_dir_path](kernel/fs/vfs_path.c) |
| [rmdir](user/rmdir.c) | `sys_rmdir` | `SYS_RMDIR`（127） | [remove_vfs_dir](kernel/fs/vfs_file.c) |

`mkdir`、`chdir`、`rmdir` 和 `unlink` 共用 [do_path](kernel/fs/sysfile.c)。它在地址空间锁内将用户路径复制到一页内核内存，释放锁后调用 VFS，返回前释放临时页。

**创建与删除的路径规则**　[lookup_dir_parent](kernel/fs/vfs_file.c) 去掉末尾斜杠，再查找父目录。中间分量可以是软链接，末级名称保留原义。若 `link` 指向目录，`mkdir link` 返回 `-E_EXISTS`，`rmdir link/` 返回 `-E_NOT_DIR`，而 `rmdir link/child` 会在目标目录中查找 `child`。根路径和末级的 `.`、`..` 均受保护，返回 `-E_INVAL`。

**创建目录**　一次 `sys_mkdir` 只创建最后一级。父目录缺失时返回 `-E_NOENT`，中间分量是普通文件时返回 `-E_NOT_DIR`。要逐级创建，可以按[示例](README.md#多级目录)给 `mkdir` 传入多个路径。

[ifat_mkdir](kernel/fs/ifat_inode.c) 在卷锁内查重，分配链接数为 2 的目录 inode。它与软链接共用 `init_ifat_entry_nolock`，先写入新目录的 `.` 和 `..`，再向父目录追加名称。追加成功后才增加父目录的链接数。若跨块追加失败，先恢复父目录原长度并释放新增块，再回收新目录的块链和 inode 槽位。

**切换和查询工作目录**　[change_dir](kernel/fs/vfs_path.c) 跟随软链接找到目标，`set_curr_dir` 确认类型为目录并取得新引用后，才替换文件管理器中的 `curr_dir`。旧引用在释放文件表锁后归还，查找或切换失败时原工作目录保持不变。独立的 `cd` 在当前 Shell 中执行，管道中的 `cd` 在子进程中执行。若指定重定向，`cd` 先按原工作目录打开并关闭重定向文件，保留 Shell 的标准描述符。

[do_getcwd](kernel/fs/sysfile.c) 通过 VFS 写入设备名前缀。iFAT 沿 `..` 向上查找，在父目录中按子目录 inode 编号找回名称，从后向前拼出卷内路径。因此 `pwd` 显示实际目录路径。含设备名前缀的路径超过 4095 字节时返回 `-E_TOO_BIG`。若路径在上限内，但有效的非空缓冲区放不下完整路径及结尾的 `\0`，则返回 `-E_NO_MEM`。

**删除空目录**　[ifat_rmdir](kernel/fs/ifat_inode.c) 在卷锁内查找末级名称并检查类型。目录记录紧密排列，长度超过 520 字节就表示还有其他项，返回 `-E_NOT_EMPTY`。空目录的链接数应为 2，父目录的链接数至少为 3。若空目录仍在活动 inode 表中，例如某个进程正在使用该工作目录、持有打开的目录描述符或通过它查找路径，删除会返回 `-E_BUSY`。

通过检查后，`del_ifat_dir_entry_nolock` 按[第 4.4 节](#44-描述符复制与删除)的规则移除父目录中的名称。只有写入和截断成功后，才将父目录的链接数减一并释放子目录的块链和 inode。整个过程沿用 iFAT v1 磁盘格式。

## 5. 同步、卸载与实现边界

文件数据和目录记录直接写入设备，inode 表与 FAT 驻留内存。`sys_fsync` 通过 [sync_ifat](kernel/fs/ifat_fs.c) 在卷锁内写回整卷的两张表。默认卷每次写回 5 个块，共 20 KiB。整表同步省去了脏块跟踪，代价是写回量随卷容量增长。

**最后一个名称已删除、文件仍打开时，内存和磁盘需要保留不同的状态。** 旧描述符仍要读写原块链，但[挂载校验](#3-挂载与一致性校验)会拒绝链接数为 0 的已分配 inode，也会拒绝没有 inode 引用的已分配块。

1. `sync_ifat` 扫描 inode 表。若所有已分配项都有链接，直接写回原表，无需额外分配。
2. 首次遇到已分配且 `nlinks == 0` 的项时，复制整张 inode 表和 FAT。对每个这样的 inode，只在副本中用 [free_ifat_blocks_nolock](kernel/fs/ifat_inode.c) 释放块链并清零 inode，原表和旧描述符保持可用。
3. 默认卷的副本需要 5 个连续物理页。分配失败时释放卷锁并返回 `-E_NO_MEM`。写回结束后，无论成功与否都释放副本和卷锁，设备错误原样返回。

用户进程全部退出后，[init_main](kernel/proc/proc.c) 解除启动根引用并释放文件管理器。[VFS](kernel/fs/vfs_dev.c) 先同步再卸载。同步失败时保留挂载并返回同步错误。仍有活动 inode 或无法取得卷锁时，卸载返回 `-E_BUSY`。只有成功卸载才释放卷资源并清除挂载记录。

- **持久性**　`fsync` 写入运行中的 Ramdisk，宿主机上的 `ifat.img` 保持原样。v1 没有日志、掉电恢复或自动修复机制。
- **容量与访问成本**　普通文件、子目录和软链接共用 254 个可分配槽位，可能先于数据块耗尽。目录查找按记录顺序逐项比较名称，随机定位的开销取决于沿链经过的块数。越过文件尾写入会实际分配中间块。
- **接口范围**　镜像工具仅向根目录导入普通文件。运行时可以逐级创建目录、切换工作目录和删除空目录。[用户接口](user/lib/syscall.h) 尚未提供 `ftruncate` 和 `rename`。标准输入输出设备与 [匿名管道](kernel/fs/pipe.c) 通过 VFS 访问，不占 iFAT 的 inode 槽位。

## 6. 回归验证

在仓库根目录执行 `make test` 可运行全部自动化用例。只验证 iFAT 和 Shell 时，可按[第 6.6 节](#66-自动化回归)选择用例。[第 6.7 节](#67-同步与-shell-专项验收)记录 `c025978` 上单独进行的 Shell 和 GDB 检查。以下各节按版本保留历史结果，定制镜像和设备故障注入仍需单独执行。

[第 6.5 节](#65-多级目录回归)记录多级目录的验证结果和复现方法。[第 6.4 节](#64-程序加载与文件操作回归)保留 `75de5c1` 的回归结果。第 6.1、6.2 节以 `4a901a0` 为基线，包含后续的追加写入、跨页互斥和目录写入错误码修正。初版测试环境为 RV64、GCC 14.2、QEMU 10.2.1 和 GDB 17.1。构建与运行均在独立副本中完成。

### 6.1 仓库内的用户程序

**11 个核心用例全部通过。** 每个用例独立构建镜像并启动 QEMU。除程序自身的通过标记外，还核对了内核的 `all file systems unmounted.` 和 `init check memory pass.`。

| 用例 | 验证内容 |
| --- | --- |
| [hello](user/hello.c)、[exit](user/exit.c)、[badarg](user/badarg.c)、[forktest](user/forktest.c) | 从文件系统加载用户程序、进程退出与回收、无效参数和进程创建 |
| [filetest](user/filetest.c)、[dirtest](user/dirtest.c) | 独占创建、属性、同步、重开、文件尾、路径解析、目录枚举和目录读取错误 |
| [seektest](user/seektest.c)、[trunctest](user/trunctest.c) | 跨块覆盖、越界定位、间隔补零、截断后已有描述符的偏移与数据 |
| [duptest](user/duptest.c)、[unlinktest](user/unlinktest.c) | 权限和偏移复制、槽位复用、删除后的访问及同名重建 |
| [fulltest](user/fulltest.c) | 空间耗尽、短写、失败时保留偏移、归还未使用的新块 |

单独验证文件读写可执行 `make test TEST=filetest`，在 `.cache/test/filetest.log` 中查看 `filetest pass.` 和上述两条内核输出。手动复现时执行 `make build-filetest`，再执行 `make qemu` 或 `make debug`。`build-*` 会清理编译产物并改写 `.vscode/launch.json` 中的用户程序路径。

### 6.2 专项验证

下表记录临时 GDB 调试、内存镜像和宿主机检查的实测结果。单独运行上节的用户程序只覆盖各自的断言。

| 项目 | 方法与结果 |
| --- | --- |
| 追加与并发 | 定位后追加、双描述符追加均读回 `AB`。验证了 `dup` 与 `fork` 继承追加标志。在写入分段之间强制调度，两次各 8193 字节的追加得到两个连续数据段，共 16386 字节。并发截断等待写入结束，共享描述符关闭后槽位延迟释放 |
| 错误路径 | 只读目录及其副本写入均返回 `-E_IS_DIR`，只读普通文件返回 `-E_INVAL`。模拟分配失败、无效用户页和磁盘满，检查返回值、偏移和后续写入 |
| 挂载校验 | 构造 64 组镜像。8 组合法镜像均可挂载，56 组损坏镜像均返回 `-E_INVAL`。覆盖超级块、FAT、inode、链长、共享块、重名、父子关系及链接数，每轮核对空闲页数 |
| 目录与容量 | 在预填镜像中分配最后一个 inode，枚举全部 256 个目录项，验证满表时的延迟回收与复用。保留 `hello` 并删除其余文件后，回收了 253 个测试 inode 和 16 个额外目录块。另验证跨块目录项的创建、删除和写入失败回滚，以及子目录路径还原 |
| 设备与重挂载 | 注入设备读写故障，检查创建、读写、截断和同步失败路径。持有活动 inode 时卸载返回 `-E_BUSY`。同步失败后仍可继续写入，重试卸载并重新挂载后读回 `ABCDEF`。另核对非零长度截断后保留的前缀和补零区 |
| 镜像与内存 | 逐字节核对 23 个构建镜像内的 ELF，检查 FAT 跨块边界、容量和非法输入。连续两轮执行 `test_swap`、`test_vmm`，每轮结束均恢复至 16384 个空闲物理页 |

初版验证中另有 9 个扩展程序正常结束。当时 `faultread`、`faultreadkernel` 和 `testbss` 的非法访存会触发内核 panic。后续已修复，当前结果见下节。

### 6.3 链接与 Shell 回归

- [linktest](user/linktest.c) 检查共享内容、链接数变化、删除后仍可访问的打开文件以及目录和重名错误。[symlinktest](user/symlinktest.c) 检查目标读取、悬空与循环链接、多级解析和并发创建删除。两者独立启动和在同一 Shell 内执行都通过。
- 在临时镜像中用 GDB 注入写入失败，检查硬链接和软链接跨块目录项的回滚。重新挂载后，原有名称仍可使用，失败的名称不可见，inode 表、FAT 和空闲内存均通过核对。
- [faultread](user/faultread.c)、[faultreadkernel](user/faultreadkernel.c) 和 [testbss](user/testbss.c) 分别在 `0x0`、`0xFAC00000` 和 `0x602008` 触发用户态访存异常。[异常处理器](kernel/trap/trap.c) 终止故障进程。同一个 Shell 随后成功运行 `hello`，退出后通过卸载和内存回收检查。

### 6.4 程序加载与文件操作回归

在 `75de5c1` 上，全部 29 个用户程序编译成功。**25 个程序分别作为启动程序运行，全部符合预期。** 其中包括第 6.1 节的 11 个用例、两个链接用例和三个预期触发访存异常的用例。每次启动均通过内存自测和哲学家同步测试，最后打印 `all file systems unmounted.`、`init check memory pass.` 和 `Bye Bye!`。

其余四个程序 `sh`、`ls`、`ln` 和 `readlink` 在同一 Shell 镜像中验证。下表同时列出修复过程中用 GDB 单独检查的失败路径。

| 验证方式 | 观察结果 |
| --- | --- |
| Shell 脚本与重定向 | 按 [README 示例](README.md#shell-使用) 生成 `my commands`。直接执行并重定向输出时，终端报告文件名，输出文件长度为 0。交给 `sh` 执行后看到 `hello pass.` |
| Shell 三级管道 | `readlink step \| sh \| sh` 将软链接目标 `ls hello` 交给第一个 Shell，再由第二个 Shell 运行 `hello` |
| GDB 模拟参数栈写入失败 | `do_execve` 返回 `-E_INVAL`，原地址空间、文件表和 `satp` 保持不变，空闲物理页数与 SLOB 空闲字节数均恢复到调用前的值 |
| GDB 模拟 inode 引用达到上限 | `dup_file` 和 `copy_fm` 均返回 `-E_MAX_OPEN`。已复制的引用被释放，预留槽位可再次使用 |
| GDB 检查读缓冲区边界 | 首地址不可写时，文件偏移和标准输入读位置均未改变。请求 4 字节而只有前 2 字节可写时，读取返回 2，文件偏移也只增加 2 |
| GDB 模拟 `readlink` 短写 | 将首次写入限制为 2 字节，下一次从偏移 2 继续写剩余 4 字节，终端收到完整的 `hello` 和换行 |

### 6.5 多级目录回归

在 `af1e56c` 上，`make build-sh` 成功打包 32 个用户程序。第 6.1 节的 11 个用例及 `linktest`、`symlinktest` 在同一 Shell 中全部通过。各次启动均通过内存自测和两组哲学家同步测试，退出时确认了 `all file systems unmounted.`、`init check memory pass.` 和 `Bye Bye!`。

- **独立运行**　在仓库根目录执行 `make build-dirtest`，再执行 `make qemu`，预期看到 `dirtest pass.`。[dirtest](user/dirtest.c) 中的 `test_subdir` 检查不同层级的同名文件、硬链接、相对路径、工作目录还原和逐级删除。`test_rmdot` 检查从目录内和父目录访问时均不能删除 `.`、`..`。
- **交互运行**　执行 `make build-sh` 和 `make qemu`，按 [README](README.md#shell-使用) 顺序运行目录、链接、脚本和管道示例，再输入 `dirtest`。实测 22 条示例命令的输出符合预期，包括删除正在使用的目录和非空目录时的两条报错，随后看到 `dirtest pass.`。

下表记录开发期间的专项检查。磁盘满和设备故障使用临时镜像，单独运行 `dirtest` 不会触发这些条件。

| 检查场景 | 观察结果 |
| --- | --- |
| 工作目录与引用 | 经软链接进入子目录后，`pwd` 显示实际路径。切换到普通文件或缺失路径失败，原工作目录保持不变。管道和子 Shell 中的 `cd` 不影响父 Shell。删除作为工作目录或被打开的空目录返回 `-E_BUSY`，释放引用后可删除 |
| 并发操作 | 两个进程在同一父目录创建同名目录，只有一个成功，另一个返回 `-E_EXISTS`。并发删除同名空目录时只有一个成功，另一个返回 `-E_NOENT` |
| 名称和 inode 上限 | 255 字节的名称可创建，256 字节返回 `-E_TOO_BIG`。含 32 个程序的初始镜像还能创建 222 个目录，槽位耗尽后返回 `-E_NO_SPACE`。删除一个目录即可复用槽位，全部清理后 inode 表、FAT 和根目录与初始镜像一致 |
| 跨块创建失败 | 父目录长 3900 字节且卷内只剩一个空闲块时，新目录用掉最后一块，父目录无法扩展。创建返回 `-E_NO_SPACE`，父目录长度和链接数保持不变，归还的块可用于其他目录。清理后 inode 表和 FAT 与初始镜像逐字节一致 |
| GDB 注入删除失败 | 分别在跨块覆盖的第二次写入和随后截短父目录时模拟设备写入失败。两次均保留原名称和末项。卸载后导出内存盘，将该镜像重新链接到内核再启动，挂载校验通过，两个目录都可访问 |

### 6.6 自动化回归

在 `c025978` 上，[测试脚本](tools/test.py) 的 QEMU 回归 **26/26 通过**。其中 25 个用例各自只打包一个启动程序，`sh` 用例打包全部 32 个用户程序。每个用例从初始镜像启动，前一个用例创建的文件和目录不会带入下一个用例。

单独复查文件操作、目录、链接和 Shell 时，执行 `python3 tools/test.py filetest dirtest seektest trunctest duptest unlinktest fulltest linktest symlinktest sh`。这 10 个用例已包含在本次全量回归中。此前以 `af1e56c` 为基线的全量和单独回归分别通过 26/26 和 10/10。用例选择、超时和日志说明见 [README](README.md#自动化测试)。

| 用例 | 脚本核对的内容 |
| --- | --- |
| 9 个文件系统程序 | 每个程序独立启动，检查启动路径和各自的通过标记。文件操作的断言见[第 6.1 节](#61-仓库内的用户程序)，链接检查见[第 6.3 节](#63-链接与-shell-回归) |
| `sh` | 在同一会话中按顺序核对 [README 的 22 条命令](README.md#shell-使用)。另用两次 `pwd` 检查返回父目录和根目录，用 `ls -l invalid-out` 确认加载失败后输出文件长度为 0，最后运行 `dirtest` |
| 每次退出 | 核对所有用户进程结束、`all file systems unmounted.`、`init check memory pass.` 和 `Bye Bye!`。即使程序已经打印通过标记，随后发生 panic 也会判为失败 |

完整回归还单独运行三个预期触发访存异常的程序。脚本核对故障进程号、异常类型和地址。`faultread` 与 `faultreadkernel` 分别读取 `0x0` 和 `0xFAC00000`。[testbss](user/testbss.c) 在越界写之前就打印 `testbss pass.`，脚本通过 `riscv64-unknown-elf-nm` 读取本次构建的 `bigarray` 地址和大小，确认写入异常发生在数组末尾之后 4096 字节处。

### 6.7 同步与 Shell 专项验收

在 `c025978` 的全程序镜像中启动 Shell。以下检查独立于 `make test`，各次会话退出时均通过文件系统卸载和内存回收检查。

**删除后同步**　在 [unlinktest](user/unlinktest.c) 删除 `unlinktest.tmp` 的最后一个名称、旧描述符仍打开时，用 GDB 调用 `ifat_fsync`，返回 0。此次文件占用 34 号 inode 和两个数据块。

| 同步后检查的位置 | inode 与 FAT 的实测值 |
| --- | --- |
| 当前挂载的内存表 | `nlinks` 为 0，首块为 255，块链为 255 → 256 → EOC |
| Ramdisk 上的表 | 34 号 inode 的类型和首块号均为 0，块 255、256 的 FAT 表项均为 0 |

保留原挂载，用 `mount_ifat` 从同一设备另建临时挂载，校验通过，随后 `unmount_ifat` 返回 0。继续执行原来的 `unlinktest`，旧描述符可读回原内容并再次写入，同名新文件的内容独立，最终打印 `unlinktest pass.`。

| 检查场景 | 操作与结果 |
| --- | --- |
| 多进程重定向 | 执行 `forktest > out`，再用 `ls -l out` 查看。文件长度从修复前的 15 字节恢复到 453 字节，与 32 条子进程输出及结束标记的总长度一致 |
| 嵌套脚本 | 用 `ls sh hello > cmds` 生成两行脚本。`sh cmds`、`sh < cmds` 和 `ls sh hello \| sh` 各输出一次 `hello pass.` |
| 单独提供标准输入 | 用 `ls sh > sub` 和 `ls hello > in` 准备命令和数据。`ls hello \| sh sub` 和 `sh sub < in` 各输出一次 `hello pass.` |
| 脚本退出状态 | GDB 在 `do_exit` 记录状态。脚本内容分别为 `ls absent`、`cd absent` 和 `hello \| ls absent` 时，`sh` 均返回 −16（`-E_NOENT`）。先执行失败的 `ls absent` 再执行 `hello` 时，脚本返回 0 |
| ELF 入口 | GDB 将加载器读到的 `hello` 入口地址改为奇数，Shell 报告 `sh: invalid executable hello`。随后正常执行同一文件，输出 `hello pass.` |
| 用户路径 | GDB 调用 `do_open`，传入前 4096 字节均非零的缓冲区时返回 `-E_TOO_BIG`，传入不可读地址时返回 `-E_INVAL` |

## 7. 设计来源与取舍

- **参考实现**　借鉴 [File-System 的 grow_inode](https://github.com/Flamel-NW/File-System/blob/752ca72ac84777ff2e245d1f94ac4f4b3aa7a201/starter-code/inode.c#L69) 用首块和后继数组组织文件的思路、[FAT 规范第 4.3 节](https://www.scs.stanford.edu/~zyedidia/docs/_other/fat.pdf#page=20) 用零值识别空闲项的约定，以及 [xv6 的 ialloc](https://github.com/mit-pdos/xv6-riscv/blob/riscv/kernel/fs.c#L201) 通过类型字段识别空闲 inode 的方法。
- **适配改写**　参考 RISC-V uCore Lab8 的 [sfs_do_mount](https://github.com/Liurunda/riscv64-ucore/blob/lab8/lab8/kern/fs/sfs/sfs_fs.c#L149) 和 [load_icode_read](https://github.com/Liurunda/riscv64-ucore/blob/lab8/lab8/kern/process/proc.c#L570)，用 Garret-OS 的设备、VFS 和内核文件接口完成挂载与 ELF 加载。启动验收沿用 [Lab8 hello](https://github.com/Liurunda/riscv64-ucore/blob/lab8/lab8/user/hello.c) 的通过标记。
- **额外设计**　iFAT v1 自行定义磁盘布局、保留值和定长目录项，镜像与 FAT32、uCore SFS 均不兼容。固定大小的 inode 表简化了分配和挂载校验。卷锁保护共享元数据，独立的 inode 写锁使一次系统调用中的多段写入保持连续。

多级目录沿用 [uCore Lab8 的 vfs_chdir](https://github.com/Liurunda/riscv64-ucore/blob/lab8/lab8/kern/fs/vfs/vfspath.c#L91) 先查找路径再切换工作目录的思路。创建流程参考 [xv6 的 create](https://github.com/mit-pdos/xv6-riscv/blob/f5b93ef12f7159f74f80f94729ee4faabe42c360/kernel/sysfile.c#L246)，按 iFAT 的规则将 `.` 计入链接数。目录测试改写自 xv6 的 [subdir](https://github.com/mit-pdos/xv6-riscv/blob/f5b93ef12f7159f74f80f94729ee4faabe42c360/user/usertests.c#L1523) 和 [rmdot](https://github.com/mit-pdos/xv6-riscv/blob/f5b93ef12f7159f74f80f94729ee4faabe42c360/user/usertests.c#L1828)，分别使用 `sys_unlink` 删除文件名、`sys_rmdir` 删除空目录，并检查 Garret-OS 的具体错误码。

自动化测试参考 [uCore Lab8 的 grade.sh](https://github.com/Liurunda/riscv64-ucore/blob/lab8/lab8/tools/grade.sh) 逐个启动 QEMU、设置超时和匹配输出的思路，按 Garret-OS 的启动日志、用户程序和异常信息改写判定条件。临时目录构建和逐条核对 Shell 交互是本项目的额外设计。
