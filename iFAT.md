# Garret-OS iFAT v1 文件系统实现报告

iFAT（Inode-based File Allocation Table）是 Garret-OS 用于加载用户程序和存放普通文件的文件系统。内核启动时将 iFAT 镜像挂载到 `disk:`，通过 VFS 按路径打开 ELF。用户程序随后在同一卷上创建、读写、截断和删除文件。

**目录项保存名称和 inode 编号，inode 记录文件属性和首块号，FAT 记录后续块号。** 同一 inode 可以有多个硬链接，共享一条块链。软链接有独立的 inode 和数据块，保存目标路径。inode 的类型字段和 FAT 表项分别标识空闲 inode 与空闲块，卷内无需额外的分配位图。

v1 面向能将整张 FAT 驻留内存的小卷。默认镜像为 16 MiB，除根目录外有 254 个可分配的 inode。在同一次启动中，卸载并重新挂载同一卷后仍可读回已同步的数据。重新启动 QEMU 会重新载入内核中的初始镜像。

## 1. 从镜像构建到程序执行

| 阶段 | 实现与数据流 |
| --- | --- |
| 生成镜像 | [Makefile](Makefile) 将 `user/*.out` 交给 [mkifat.py](tools/mkifat.py)。工具去掉文件名末尾的 `.out`，将普通文件写入根目录，在临时文件中完成镜像后再替换输出文件 |
| 接入设备 | 链接器把 `ifat.img` 作为二进制数据放入内核的[可写数据段](kernel.ld)。[Ramdisk](kernel/driver/ramdisk.c) 用镜像起止地址初始化 `DEV_DISK`，每 512 字节对应一个扇区。独立的 `DEV_SWAP` 使用 [32 KiB 缓冲区](kernel/driver/ide.h) |
| 挂载与启动 | [init_fs](kernel/fs/fs.c) 初始化 VFS，注册块设备 `disk`，调用 [mount_vfs_dev](kernel/fs/vfs_dev.c) 挂载 iFAT。[init_main](kernel/proc/proc.c) 通过 [set_bootfs](kernel/fs/vfs.c) 设置启动根和当前工作目录 |
| 加载 ELF | [do_execve](kernel/proc/proc.c) 以只读方式打开指定路径。`load_bin` 检查文件类型、ELF 头、程序头表、可加载段范围和入口地址。`read_bin` 按偏移定位并读取，短读返回 `-E_INVAL_ELF`。加载结束后，`do_execve` 在成功和失败路径上都关闭描述符 |

以 `make build-hello` 为例，构建目标选择 [hello](user/hello.c)，镜像中的路径为 `disk:/hello`。启动时 `user_main` 把相对路径 `hello` 交给 `kernel_execve`。加载器与用户程序共用 [文件层](kernel/fs/file.c) 的打开、定位、读取和关闭接口。

`make build-sh` 将全部用户程序打包并启动 [Shell](user/sh.c)。`make build-all TEST=ls` 打包同一组程序，启动后由 [ls](user/ls.c) 列出根目录。命令和管道示例见 [README](README.md#shell-使用)。

## 2. 磁盘格式

[内核结构定义](kernel/fs/ifat.h) 与 [镜像生成工具](tools/mkifat.py) 使用相同的磁盘布局。块号从 0 开始，块大小固定为 4096 字节，多字节整数均为小端无符号数。每块可容纳 1024 个 FAT 表项。设卷共 N 块，FAT 占 F = ⌈N / 1024⌉ 块，数据区首块 D = 2 + F。

| 区域 | 块号 | 内容 |
| --- | --- | --- |
| 超级块 | 0 | 前 16 字节依次为 ASCII 标识 `iFAT`、版本 1、块大小、总块数，各占 4 字节，其余字节为 0 |
| inode 表 | 1 | 256 项，每项 16 字节。0 号保留，1 号为根目录，2～255 号可分配 |
| FAT | 2 至 D−1 | 每项 4 字节，直接用磁盘块号作下标 |
| 数据区 | D 至 N−1 | 普通文件、目录和软链接的块链。`mkifat.py` 从 D 开始分配根目录 |

默认卷有 4096 块，FAT 位于块 2～5，inode 表和 FAT 共占 20 KiB。只含 `.` 和 `..` 的根目录占用块 6，剩余 4089 个空闲块。本次仅装入 `hello` 的镜像中，ELF 占 6 块，剩余 4083 块。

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

## 3. 挂载与一致性校验

[mount_ifat](kernel/fs/ifat_fs.c) 为卷分配临时块缓冲区，读取超级块，再用一段连续内存载入 inode 表和 FAT。只有以下检查全部通过，VFS 才会保存挂载结果。

1. **卷边界**　检查标识、版本、块大小和超级块保留区。要求 D < N，N 同时受设备块数和 `0xFFFFFFFE` 两个上限约束。元数据区和 FAT 尾部的无效项必须标为保留。
2. **inode 与块链**　检查空闲项是否清零、已分配项的类型和链接数是否合法、1 号 inode 是否为目录。按文件长度限定遍历次数，要求每个块号都在数据区内，最后一步恰好到达 EOC。两条合法链一旦相交就会共享链尾，因此记录各链尾即可发现共享块。所有链长之和还必须等于 FAT 中已分配的数据块数。
3. **目录树**　[check_ifat_dirs_nolock](kernel/fs/ifat_inode.c) 从根目录广度优先遍历，核对名称、目标 inode、`.`、`..` 和父子关系。临时哈希表检查同目录重名，父目录表防止目录被重复访问。最后逐个核对实际链接数与 `nlinks`，拒绝不可达的已分配 inode。

格式错误返回 `-E_INVAL`，内存不足返回 `-E_NO_MEM`，设备错误向上传递。挂载失败时释放已分配的资源。校验覆盖元数据与目录结构，普通文件内容没有校验和。

## 4. 文件与目录操作

[用户库](user/lib/syscall.c) 通过 [系统调用表](kernel/syscall/syscall.c) 进入内核。[sysfile.c](kernel/fs/sysfile.c) 处理用户路径和缓冲区，[文件层](kernel/fs/file.c) 管理描述符与偏移，VFS 解析路径后通过 [inode 操作表](kernel/fs/inode.h) 调用 iFAT。文件和目录的数据最终经 [块设备](kernel/fs/dev_disk.c) 读写 Ramdisk。

### 4.1 路径、创建与枚举

[VFS 路径解析](kernel/fs/vfs_lookup.c) 支持四种起点。相对路径从当前工作目录开始，`/` 从启动根开始，`:/` 从当前卷的根目录开始，`disk:/` 显式指定设备。路径上限为 4095 字节。中间分量和以斜杠结尾的目标必须是目录。

[打开文件](kernel/fs/vfs_file.c) 时，只有指定 `O_CREATE` 且末级名称缺失才创建普通文件。iFAT 在卷锁内复查名称，分配 inode 并向目录末尾追加记录。创建失败时恢复原目录长度并归还新增资源。指定 `O_CREATE` 和 `O_EXCL` 时，已有同名项返回 `-E_EXISTS`。

`sys_get_dir_entry` 使用调用者保存的 [dirent.offset](lib/dirent.h) 作为下一项的序号。从 0 开始，每成功读取一项加一，到末尾返回 `-E_NOENT`。删除可能改变目录项顺序。

`sys_getcwd` 通过 [get_curr_dir_path](kernel/fs/vfs_path.c) 还原路径。VFS 写入设备名前缀，iFAT 沿 `..` 向上查找，在父目录中按子目录 inode 编号找回名称，从后向前拼出卷内路径。

### 4.2 读写、定位与截断

| 操作 | 行为 |
| --- | --- |
| 读取 | 最多读到文件尾，起始偏移已达或超过文件尾时返回 0 |
| 普通写入 | 整块数据直接写入，局部覆盖对已有块执行读改写。跨过文件尾时按实际写入量更新长度 |
| 定位 | `SEEK_SET`、`SEEK_CUR` 和 `SEEK_END` 分别以文件头、当前偏移和文件尾为基准。成功返回 0，失败保留原偏移。单独定位不分配数据块 |
| 越过文件尾写入 | 清零旧文件末块的未用部分，分配并清零间隔内的块。若首个用户字节写入前失败，释放新增块并保留原长度 |
| 截断 | 以可写方式打开并指定 `O_TRUNC` 时，文件长度归零，其他描述符保留原偏移。内核还支持非零长度截断，缩短时清零保留块的尾部并释放尾链，扩展时补零 |

`do_read` 和 `do_write` 使用一页内核缓冲区分段传输。零长度请求直接返回 0。非零请求超过 `INT32_MAX` 时返回 `-E_TOO_BIG`。中途出错时，系统调用优先返回已传输的字节数。没有传输数据时返回相应错误。数据块或 inode 耗尽时的错误码均为 [`-E_NO_SPACE`](lib/errno.h)。

对于有效缓冲区和非零长度请求，直接读写只读目录描述符均返回 `-E_IS_DIR`。写入只读普通文件、已关闭或无效的描述符返回 `-E_INVAL`。以只读方式指定 `O_TRUNC` 时，VFS 在查找路径前返回 `-E_INVAL`。

### 4.3 追加与并发写入

**每次追加都从当时的文件尾开始。同一 inode 上的写入和截断互斥，互斥范围覆盖一次 `write` 的全部分段。** 例如向空文件追加 `A`，再定位到 0 并追加 `B`，最终内容为 `AB`。两个独立打开的追加描述符按相同顺序写入也得到 `AB`。

同一卷中，[active_inodes](kernel/fs/ifat.h) 按编号保存活动 inode。多次打开同一文件时，各描述符引用同一个内存 inode，共享文件长度、块定位缓存和写锁。

1. [open_file](kernel/fs/file.c) 将 `O_APPEND` 保存到 [file.append](kernel/fs/file.h)，并把初始偏移设为文件尾。`seek` 可以调整后续读取的位置，追加标志保持不变。
2. [do_write](kernel/fs/sysfile.c) 在分段循环前调用 `acquire_file_write`。它先在文件表锁内增加描述符引用，再释放文件表锁，随后获取 [inode.write_sem](kernel/fs/inode.h)。[truncate_inode](kernel/fs/inode.h) 使用同一把锁。
3. 每段写入通过 [iobuf.append](kernel/fs/iobuf.h) 传递追加标志。标志生效时，[io_ifat_inode_nolock](kernel/fs/ifat_inode.c) 在卷锁内读取当前文件长度，以此为写入起点。实际写入数据后，文件层将描述符偏移设为本段结束位置。
4. 所有分段结束或中途失败时，`release_file_write` 释放 inode 写锁和描述符引用。即使另一进程关闭了共享描述符，正在写入的槽位也会保留到最后一个引用释放。

卷锁保护 inode 表、FAT、活动 inode 和临时块缓冲区。分段之间可以释放卷锁，同一 inode 的写锁仍由当前写入持有。这个约束防止写入交错，读取者仍可能观察到已完成的部分。空间不足或用户缓冲区出错时也可能出现短写。

### 4.4 描述符复制与删除

[dup_fd_entry](kernel/fs/file.c) 复制读写权限、追加标志和当前偏移。新旧描述符引用同一 inode，此后分别维护偏移。普通 `fork` 通过 [dup_fm](kernel/fs/fs.c) 复制文件表。[copy_fm](kernel/proc/proc.c) 收到 `CLONE_FS` 时则共享整个文件表和工作目录。

[SYS_UNLINK](lib/unistd.h) 经 `do_unlink`、`unlink_vfs_file` 到达 [ifat_unlink](kernel/fs/ifat_inode.c)。删除普通文件或软链接的名称时，用末项填补被删位置，再截短目录并减少对应 inode 的链接数。删除末项时直接截短。删除软链接不影响它指向的文件。覆盖或截断失败时尝试恢复原记录，恢复也失败时发出警告并返回 `-E_UNSPECIFIED`。

目录项删除后，旧描述符仍可访问原文件，同名新文件可使用另一个 inode。最后一个内存引用释放时，`ifat_reclaim` 从活动表中移除 inode。此时若 `nlinks` 也为 0，才释放数据块链并清空磁盘 inode 槽位。

### 4.5 硬链接与软链接

| 命令 | [用户接口](user/lib/syscall.h) | 目录项与数据 |
| --- | --- | --- |
| [ln hello alias](user/ln.c) | `sys_link` | 为 `hello` 的 inode 增加一个名称 `alias`。两者共享文件内容、长度和链接数 |
| [ln -s alias hi](user/ln.c) | `sys_symlink` | 创建独立的软链接 `hi`，保存路径 `alias`。目标的链接数不变 |
| [readlink hi](user/readlink.c) | `sys_readlink` | 读取目标文本 `alias`。缓冲区不足时只复制能容纳的前缀，返回实际字节数，不追加 `\0` |

**硬链接**　[link_vfs_file](kernel/fs/vfs_file.c) 要求源 inode 与新名称的父目录属于同一个文件系统，跨卷返回 `-E_XDEV`。若源路径末级是软链接，硬链接指向软链接本身。[ifat_link](kernel/fs/ifat_inode.c) 在卷锁内检查源仍有名称，拒绝目录、重名和链接数溢出，分别返回 `-E_IS_DIR`、`-E_EXISTS` 和 `-E_MAX_LINKS`。目录项追加成功后才递增 `nlinks`。新增名称可能使目录扩展，但无需复制源文件或分配新 inode。

**软链接**　[ifat_symlink](kernel/fs/ifat_inode.c) 先分配 inode，写完目标路径后再追加目录项。任何一步失败都会回收本次新分配的块和 inode。[路径解析器](kernel/fs/vfs_lookup.c) 将目标和剩余路径拼接。相对目标从链接所在目录继续查找，带根目录或设备前缀的目标按对应起点解析。一次路径查找最多展开 10 个软链接，超过时返回 `-E_LOOP`。拼接结果超过 4095 字节时返回 `-E_TOO_BIG`。

通常 `open` 和 `exec` 跟随软链接。`O_CREATE` 可以通过悬空链接创建目标文件，配合 `O_EXCL` 时遇到已有链接返回 `-E_EXISTS`。`O_RDONLY | O_NOFOLLOW` 可打开末级软链接本身，读取其内容和属性。中间分量仍会展开，末尾的 `/` 要求解析到目录。[ls -l](user/ls.c) 利用该规则显示 `hi -> alias`，也能列出悬空或循环链接。

## 5. 同步、卸载与实现边界

文件数据和目录记录直接写入设备，inode 表与 FAT 驻留内存。`sys_fsync` 通过 [sync_ifat](kernel/fs/ifat_fs.c) 写回整卷的两张表。默认卷每次写回 5 个块，共 20 KiB。整表同步省去了脏块跟踪，代价是写回量随卷容量增长。

用户进程全部退出后，[init_main](kernel/proc/proc.c) 解除启动根引用并释放文件管理器。[VFS](kernel/fs/vfs_dev.c) 先同步再卸载。同步失败时保留挂载并返回设备错误。仍有活动 inode 或无法取得卷锁时，卸载返回 `-E_BUSY`。只有成功卸载才释放卷资源并清除挂载记录。

- **持久性**　`fsync` 写入运行中的 Ramdisk，宿主机上的 `ifat.img` 保持原样。v1 没有日志、掉电恢复或自动修复机制。
- **容量与访问成本**　普通文件、子目录和软链接共用 254 个可分配槽位，可能先于数据块耗尽。目录查找按记录顺序逐项比较名称，随机定位的开销取决于沿链经过的块数。越过文件尾写入会实际分配中间块。
- **接口范围**　镜像工具仅向根目录导入普通文件。运行时可遍历已有子目录、还原路径、创建硬链接和软链接。[用户接口](user/lib/syscall.h) 尚未提供 `mkdir`、`rmdir`、`chdir`、`ftruncate` 和 `rename`。标准输入输出设备与 [匿名管道](kernel/fs/pipe.c) 通过 VFS 访问，不占 iFAT 的 inode 槽位。

## 6. 回归验证

第 6.1、6.2 节记录以 `4a901a0` 为基线的初版验证，包含后续的追加写入、跨页互斥和目录写入错误码修正。测试环境为 RV64、GCC 14.2、QEMU 10.2.1 和 GDB 17.1。构建与运行均在独立副本中完成。

### 6.1 仓库内的用户程序

**11 个核心用例全部通过。** 每个用例独立构建镜像并启动 QEMU。除程序自身的通过标记外，还核对了内核的 `all file systems unmounted.` 和 `init check memory pass.`。

| 用例 | 验证内容 |
| --- | --- |
| [hello](user/hello.c)、[exit](user/exit.c)、[badarg](user/badarg.c)、[forktest](user/forktest.c) | 从文件系统加载用户程序、进程退出与回收、无效参数和进程创建 |
| [filetest](user/filetest.c)、[dirtest](user/dirtest.c) | 独占创建、属性、同步、重开、文件尾、路径解析、目录枚举和目录读取错误 |
| [seektest](user/seektest.c)、[trunctest](user/trunctest.c) | 跨块覆盖、越界定位、间隔补零、截断后已有描述符的偏移与数据 |
| [duptest](user/duptest.c)、[unlinktest](user/unlinktest.c) | 权限和偏移复制、槽位复用、删除后的访问及同名重建 |
| [fulltest](user/fulltest.c) | 空间耗尽、短写、失败时保留偏移、归还未使用的新块 |

复现单个用例时，在仓库根目录执行 `make build-filetest`，再执行 `make qemu`，预期依次看到 `filetest pass.` 和上述两条内核输出。其他用例替换目标名即可。调试时使用 `make debug`。`build-*` 会清理编译产物并改写 `.vscode/launch.json` 中的用户程序路径。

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

## 7. 设计来源与取舍

- **参考实现**　借鉴 [File-System 的 grow_inode](https://github.com/Flamel-NW/File-System/blob/752ca72ac84777ff2e245d1f94ac4f4b3aa7a201/starter-code/inode.c#L69) 用首块和后继数组组织文件的思路、[FAT 规范第 4.3 节](https://www.scs.stanford.edu/~zyedidia/docs/_other/fat.pdf#page=20) 用零值识别空闲项的约定，以及 [xv6 的 ialloc](https://github.com/mit-pdos/xv6-riscv/blob/riscv/kernel/fs.c#L201) 通过类型字段识别空闲 inode 的方法。
- **适配改写**　参考 RISC-V uCore Lab8 的 [sfs_do_mount](https://github.com/Liurunda/riscv64-ucore/blob/lab8/lab8/kern/fs/sfs/sfs_fs.c#L149) 和 [load_icode_read](https://github.com/Liurunda/riscv64-ucore/blob/lab8/lab8/kern/process/proc.c#L570)，用 Garret-OS 的设备、VFS 和内核文件接口完成挂载与 ELF 加载。启动验收沿用 [Lab8 hello](https://github.com/Liurunda/riscv64-ucore/blob/lab8/lab8/user/hello.c) 的通过标记。
- **额外设计**　iFAT v1 自行定义磁盘布局、保留值和定长目录项，镜像与 FAT32、uCore SFS 均不兼容。固定大小的 inode 表简化了分配和挂载校验。卷锁保护共享元数据，独立的 inode 写锁使一次系统调用中的多段写入保持连续。
