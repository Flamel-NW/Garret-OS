# Garret-OS

Garret-OS 是一个运行在 QEMU `virt` 上的 RV64 教学操作系统，参考了 [RISC-V uCore](https://github.com/Liurunda/riscv64-ucore/tree/lab8/lab8) 和 [xv6](https://github.com/mit-pdos/xv6-riscv)。内核使用 Sv39 分页，支持用户进程、Stride 调度、匿名管道和 [iFAT 文件系统](iFAT.md)。从 Shell 可以运行 ELF 程序、重定向输入输出、组合多级管道、管理多级目录和文件链接。

## 构建与运行

在仓库根目录执行 `make build-sh`，构建成功后执行 `make qemu`。内核先运行内存自测和两组哲学家同步测试。看到 `$ ` 提示符后输入 `hello`，预期打印进程号和 `hello pass.`。

本项目在 Ubuntu 26.04 上验证。构建需要 GNU Make、Python 3 和 RISC-V 裸机交叉工具链，运行使用 `qemu-system-riscv64`。可用 `sudo apt install make python3 gcc-riscv64-unknown-elf binutils-riscv64-unknown-elf qemu-system-riscv gdb-multiarch` 安装构建、运行和调试工具。

| 构建命令 | 镜像内容 | 启动程序 |
| --- | --- | --- |
| `make build-sh` | [user/](user/) 下的全部用户程序 | 交互式 Shell |
| `make build-hello` | 仅 `hello` | `hello`，可将目标名换成 `forktest` 等其他程序 |
| `make build-all TEST=ls` | 全部用户程序 | `ls`，省略 `TEST` 时默认运行 `hello` |

[内核 Makefile](Makefile) 和 [用户态 Makefile](user/Makefile) 均使用 C11、`lp64` 和 `-Werror`。`kernel/` 使用 `rv64imac_zicsr_zifencei`，工具链和运行环境需要支持 `fence.i`。`user/` 和共享库 `lib/` 使用 `rv64imac_zicsr`。[.clangd](.clangd) 按目录使用相同的指令集和 ABI，覆盖编译数据库中旧的 `-march` 和 `-mabi` 参数。

- **切换启动程序**　`build-*` 先清理产物，再生成 `ifat.img` 和内核 ELF `Garret-OS`，并更新 [.vscode/launch.json](.vscode/launch.json) 中的用户程序符号路径。
- **增量构建**　`make Garret-OS`、`make qemu` 和 `make debug` 沿用上次选择的启动程序和打包模式。编译器用 `-MMD -MP` 生成 `.d` 文件，修改头文件会重编译依赖它的对象。修改 [kernel.ld](kernel.ld) 或 [user.ld](user/user.ld) 会重新链接相应的 ELF。镜像内的用户程序更新后，构建系统会重新打包镜像并链接内核。
- **退出**　在交互式提示符下按 `Ctrl+C` 结束 Shell。正常回收后会看到 `all file systems unmounted.`、`init check memory pass.` 和 `Bye Bye!`。按 `Ctrl+A` 后再按 `x` 退出 QEMU。
- **调试**　在一个终端执行 `make debug`，另一个终端执行 `gdb-multiarch Garret-OS`，在 GDB 中依次执行 `target remote :1234` 和 `continue`。使用 VS Code 和 CodeLLDB 时，可参考 [launch.json](.vscode/launch.json) 和 [tasks.json](.vscode/tasks.json)。
- **文件保存**　`disk:` 是内存盘。重启 QEMU 会重新加载内核中打包的初始镜像，运行时创建的文件、目录和链接不会写回宿主机。

## 自动化测试

在仓库根目录执行 `make test` 即可运行全部 26 个用例，无需预先构建镜像。脚本为 25 个用户程序分别启动 QEMU，再启动一次交互式 Shell，按顺序执行[下方示例](#shell-使用)。每次启动都检查内存自测和两组哲学家同步测试，结束时核对文件系统卸载和内存回收。

| 命令 | 用途 |
| --- | --- |
| `make test TEST=dirtest` | 单独运行目录测试 |
| `make test TEST=sh` | 检查目录、链接、脚本、重定向和管道，最后在 Shell 中运行 `dirtest` |
| `python3 tools/test.py --list` | 列出可选用例 |
| `python3 tools/test.py --timeout 120 dirtest sh` | 按指定顺序运行两个用例，将每次等待串口输出的超时上限调至 120 秒 |

[测试脚本](tools/test.py) 需要 Python 3.9 或更高版本，仅使用标准库。它将当前源码（含未提交的修改）复制到临时目录中构建，保留工作区的编译产物、启动配置和 `.vscode/launch.json`。独立程序从启动到退出默认限时 90 秒。Shell 启动、每条命令和退出分别计时。

构建和串口输出默认保存在 `.cache/test/<用例名>.log`，重跑会覆盖同名日志。构建失败、超时、panic 或输出不符时，脚本报告失败并继续运行后续用例。全部通过时退出码为 0，有失败时返回非零值。

### 验收记录

在 `c025978` 上，QEMU 自动化回归 **26/26 通过**。每个用例都通过了启动自测、两组哲学家同步测试、文件系统卸载和内存回收检查。

- [priority](user/priority.c) 检查五个子进程是否都已回收且结果为正。`make test TEST=priority` 还核对取整后的工作量比例，实测为 1∶2∶3∶4∶5。
- [sleep](user/sleep.c) 连续休眠 10 次，每次 100 个滴答，实测共 10010 毫秒。脚本核对 10 次休眠的输出，实际耗时随调度变化。

下列专项检查单独完成，不计入上述 26 个用例。

| 验证方式 | 实测结果 |
| --- | --- |
| Shell 与 iFAT | `forktest > out` 的输出从修复前的 15 字节恢复到 453 字节。嵌套脚本、退出状态、ELF 入口、路径错误码和删除后同步的检查见 [iFAT 第 6.7 节](iFAT.md#67-同步与-shell-专项验收) |
| GDB 检查调度与时钟 | 将 `init` 的 `stride` 置于 64 位上限附近，调度后基准归零，`stride` 变为 2³⁰。模拟中断延迟 7 个周期后，内核一次计入 8 个滴答，将下一次中断设在原定期限之后 8 个周期 |
| GDB 检查内存管理 | 核对 4 KiB、2 MiB 和 1 GiB 叶子映射，未映射地址和未对齐的大页均翻译失败。初始化第二个 FIFO 队列后，原队列的首节点不变。[test_bit](kernel/lib/atomic.h) 在位偏移 63、64、127、128 处均读到预期值 |
| 用户程序以 `-O2` 编译 | [divzero](user/divzero.c) 直接执行 `divw`，确认除零结果为 −1。[matrix](user/matrix.c) 按模 2³² 进行无符号乘加，21 个子进程均正常退出并被父进程回收 |
| clangd 检查 | 分别检查 `kernel/driver/timer.c`、`user/divzero.c` 和 `lib/string.c`，三者的指令集与 ABI 均符合构建参数，诊断为 0 个错误 |

## Shell 使用

以下示例可在全新启动的 `build-sh` 镜像中按顺序执行。初始工作目录是 `disk:/`，镜像中的用户程序都放在这里。

### 多级目录

| 在 Shell 中输入 | 预期行为 |
| --- | --- |
| `mkdir work work/src` | 先创建 `work`，再在其中创建 `src` |
| `cd work/src` | 进入新建的子目录 |
| `pwd` | 打印 `disk:/work/src` |
| `ls -al` | 只列出 `.` 和 `..`，链接数分别为 2 和 3 |
| `hello` | 从启动根目录找到程序，输出 `hello pass.` |
| `rmdir /work/src` | 当前目录仍在使用，报告 `error -15`（`-E_BUSY`） |
| `cd ..` | 回到 `disk:/work` |
| `cd` | 不带参数时回到启动根目录 `disk:/` |
| `rmdir work` | 目录中还有 `src`，报告 `error -24`（`-E_NOT_EMPTY`） |
| `rmdir work/src work` | 先删除空子目录，再删除父目录 |

[mkdir](user/mkdir.c) 和 [rmdir](user/rmdir.c) 按参数顺序处理多个路径，某个路径出错后仍会继续处理后面的路径。创建时父目录必须已存在。删除前先清空目录，离开该目录并关闭仍指向它的描述符。详情见 [iFAT 多级目录管理](iFAT.md#46-多级目录管理)。

[Shell](user/sh.c) 内建的 `cd` 会改变后续命令的工作目录。切换失败时保留原目录。管道中的 `cd` 只影响对应的子进程。通过软链接进入目录后，[pwd](user/pwd.c) 显示目标目录的实际路径。

**命令查找**　外部命令名不含 `/` 和 `:` 时，Shell 先在当前目录查找，收到 `-E_NOENT` 后再到启动根目录查找。因此在空子目录中输入 `hello` 可以运行 `/hello`，输入 `./hello` 则只查找当前目录。文件参数和重定向路径没有这条查找规则，要查看根目录中的程序可用 `ls /hello`。

### 链接、脚本与管道

| 在 Shell 中输入 | 预期行为 |
| --- | --- |
| `ls -al` | 包含以点开头的名称，按目录项顺序显示类型、链接数、块数、字节数和名称 |
| `ln hello alias` | 创建硬链接，`hello` 和 `alias` 指向同一个 inode |
| `ln -s alias hi` | 创建保存目标路径 `alias` 的软链接 |
| `readlink hi` | 打印 `alias` |
| `ls -l hello alias hi` | 前两个名称的链接数都是 2，最后一行显示 `hi -> alias` |
| `hi` | 经软链接和硬链接找到并运行 `hello` |
| `ls hello > "my commands"` | 将一行 `hello` 写入文件，双引号保留文件名中的空格 |
| `"my commands" > invalid-out` | 直接执行文本文件时，终端显示 `sh: invalid executable my commands`，`invalid-out` 为空 |
| `sh "my commands"` | 从命令文件逐行执行 |
| `sh < "my commands"` | 从重定向的标准输入读取并执行同一条命令 |
| `ls hello \| sh` | 将上游输出的程序名交给下游 Shell 执行 |
| `ln -s "ls hello" step; readlink step \| sh \| sh` | 先创建软链接，再通过三级管道依次输出命令、列出 `hello` 并运行它 |

Shell 在双引号外用分号分隔顺序执行的命令，用竖线连接并发运行的进程。输入行最多保留 4095 字节，每条命令最多有 32 个参数，含程序名。当前不支持后台作业。

**脚本与标准输入**　`sh 文件名` 和 `sh < 文件名` 用独立描述符读取普通脚本文件。默认情况下，脚本中的命令从标准输入读到 EOF，嵌套的 `sh` 不会重复执行脚本余下的行。要给命令提供数据，可用 `sh 文件名 < 数据文件` 或 `上游命令 | sh 文件名`。不带文件名的 `上游命令 | sh` 则直接从管道读取命令。

**重定向**　`<` 和 `>` 优先于管道连接。执行外部命令时，`>` 先创建或截断文件，之后每次写入都从当时的文件尾开始。这样即使 `fork` 后各进程的[文件偏移相互独立](iFAT.md#43-追加与并发写入)，也不会覆盖彼此的输出。若[加载程序失败](iFAT.md#1-从镜像构建到程序执行)，子进程恢复原标准输出并报告错误，已创建或截断的文件仍会保留。

**退出状态**　命令失败后，Shell 仍会执行后续命令。正常读到文件末尾时，脚本返回最后一条非空命令的状态，空脚本返回 0。管道成功启动后，Shell 回收所有子进程并取末段的退出状态。创建管道或等待子进程失败时，该条命令的状态为相应错误码。脚本读取失败时，Shell 直接以读取错误码退出。

[ls](user/ls.c) 默认列出当前目录并跳过以点开头的名称。`-a` 包含隐藏项，`-l` 显示详细信息，可合并为 `-al`。`--` 结束选项解析。`ls -l` 保留末级软链接，查看指向目录的链接内容时在路径末尾加 `/`。

## 系统架构

| 模块 | 入口和职责 |
| --- | --- |
| 启动 | [entry.S](kernel/init/entry.S) 启用 Sv39 并切换到内核虚拟地址。[init_kernel](kernel/init/init.c) 初始化物理内存、异常入口、换页、调度、进程、文件系统和时钟 |
| 进程与调度 | [proc.c](kernel/proc/proc.c) 管理 `fork`、`exec`、`exit` 和 `wait`。[Stride 调度器](kernel/proc/stride_scheduler.c) 选择可运行进程。[等待队列](kernel/sync/wait.c)、信号量和管程协调阻塞与唤醒 |
| 异常与系统调用 | [用户库](user/lib/syscall.c) 通过 `ecall` 进入 [trap.c](kernel/trap/trap.c)。[系统调用表](kernel/syscall/syscall.c) 用 `a0` 接收调用号并返回 64 位结果，`a1` 至 `a5` 传递参数。不可恢复的用户态访存异常终止故障进程，父进程可继续运行 |
| 文件与设备 | [文件层](kernel/fs/file.c) 管理描述符，标准输入为 0，标准输出为 1。[VFS](kernel/fs/vfs_path.c) 管理工作目录并将磁盘路径交给 [iFAT](iFAT.md)。[匿名管道](kernel/fs/pipe.c) 通过两个端点共享 512 字节环形缓冲区，不占磁盘目录项 |

[内核输出接口](kernel/lib/stdio.h) 和 [用户态输出接口](user/lib/stdio.h) 提供 `putstr`、`put_i64` 和 `put_u64`。内核直接使用控制台，用户程序通过文件描述符输出，因此可接入管道或重定向到文件。

## 进程、调度与时钟

- **创建与回收**　[进程总数上限](kernel/proc/proc.h) 为 4096，计入 `idle`、`init` 和尚未回收的僵尸进程。达到上限时，`fork` 返回 `-E_NO_FREE_PROC`。[get_proc](kernel/proc/proc.c) 按 PID 查找对应的哈希桶，进程被回收时才从桶中移除。新内核线程首次进入 C 函数时，栈指针保持 16 字节对齐。`init` 收养孤儿进程，回收所有子进程后才能退出。
- **终止请求**　[do_kill](kernel/proc/proc.c) 拒绝终止 `idle` 和 `init`，返回 `-E_INVAL`。对普通进程，内核设置退出标志，并唤醒处于可中断等待的进程。子进程首次进入用户态前，以及[陷阱处理](kernel/trap/trap.c)返回用户态前，内核都会检查该标志。即使请求在调度期间到达，进程也会在恢复用户代码前以 `-E_KILLED` 退出。
- **优先级**　`sys_set_priority` 接收 64 位无符号值。内核将 0 调整为 1，将超过 [BIG_STRIDE](kernel/proc/stride_scheduler.h) 的值限制为 2³⁰。调度器选择 `stride` 最小的进程，每次将其 `stride` 增加 `BIG_STRIDE / priority`，步长至少为 1。优先级越高，步长越小，进程通常能获得更多 CPU 时间。
- **调度顺序**　[Stride 调度器](kernel/proc/stride_scheduler.c) 直接比较 64 位无符号计数。新建或唤醒的进程入队时，`stride` 至少为上次选中进程时的最小值，避免补领此前的时间片。接近溢出时，所有在队进程减去同一基准，保持相对顺序。
- **时间单位**　[sys_gettime](user/lib/syscall.h) 返回 64 位毫秒数，每个时钟滴答计 10 毫秒。`sys_sleep` 的参数和[定时器](kernel/proc/schedule.h)的剩余时间均为 64 位滴答数。因此 `sys_sleep(100)` 约休眠 1 秒，实际恢复执行的时间还取决于调度。
- **延迟中断**　[时钟驱动](kernel/driver/timer.c) 从上一次预定期限推算下一次中断时间。中断延迟时，内核一次补齐经过的滴答数。[run_timers](kernel/proc/schedule.c) 同步扣减当前进程的时间片，唤醒所有到期进程。若终止请求已唤醒休眠进程，到期时只移除定时器，避免重复唤醒。

## 内存管理

[启动日志](kernel/debug/debug.c) 直接读取[内存布局常量](kernel/mm/memlayout.h)。页大小为 4 KiB，以下区间均包含起点、不包含终点。`VA_PA_OFFSET` 只适用于 DRAM 直接映射。

| 区域 | 地址范围 | 用途 |
| --- | --- | --- |
| DRAM 物理地址 | `[0x80000000, 0x88000000)` | 共 128 MiB，内核从物理地址 `0x80200000` 启动 |
| DRAM 直接映射虚拟地址 | `[0xFFFFFFFF80000000, 0xFFFFFFFF88000000)` | 内核通过高地址访问物理内存 |
| 初始空闲物理页 | `[0x84000000, 0x88000000)` | 从 `KERNEL_END_PA` 到 `DRAM_END_PA`，共 16384 页 |
| 用户虚拟地址 | `[0x00200000, 0x80000000)` | 由各进程的页表映射。顶部 1 MiB 为用户栈区，栈区最低一页为保护页 |

- **启动页表**　[entry.S](kernel/init/entry.S) 为 Sv39 根页表保留完整的 4 KiB，共 512 项。索引 2 和 510 分别建立 1 GiB 恒等映射和高地址直接映射。索引 511 留零，避免与后续链接的 iFAT 镜像重叠。[test_page](kernel/mm/pmm.c) 根据根表叶子项逐页核对整个 DRAM 直接映射区的物理地址和权限。自测清理时先解除测试映射、刷新 TLB，再回收相应的物理页和页表。
- **内核分配**　[Best Fit](kernel/mm/best_fit_pmm.c) 管理连续物理页。[SLOB](kernel/mm/slob.c) 保留 `malloc(n)` 和 `free(ptr, n)` 接口，释放时传入原申请大小。最多 4064 字节的请求按 16 字节对齐，在页内首次适配。释放时合并相邻空闲块，整页空闲后归还物理页。更大的请求直接分配连续页。
- **创建映射**　[vm_map](kernel/mm/vmm.c) 先检查长度和用户地址边界，再按页向外对齐，检查整个区间是否与已有虚拟内存区域（VMA）重叠。相邻区域可以共存。零长度、越界或重叠返回 `-E_INVAL`，分配 VMA 失败返回 `-E_NO_MEM`。
- **查询映射**　[get_page](kernel/mm/pmm.c) 查询普通页时允许省略页表项输出。若提供输出指针，函数会写入末级页表项的地址，缺少对应页表时写入 `NULL`。只有有效映射才返回物理页对象。调试函数 `va2pa_mmu` 遇到叶子项即停止，按所在层级取虚拟地址的低 30、21 或 12 位作为页内偏移。
- **用户页**　[虚拟内存管理器](kernel/mm/vmm.c) 按读、写、取指检查 VMA 权限，为合法缺页分配清零的物理页。内核关闭全局 `SUM`，通过 `copy_from_user()` 和 `copy_to_user()` 逐页检查并复制用户数据。
- **换页**　每个地址空间独立维护 [FIFO 队列](kernel/mm/fifo_swap.c)。[换出](kernel/mm/swap.c)时先将页面写入交换设备，再将页表项改为换出记录，刷新 TLB 后才归还物理页。当前换页仅用于内存自测，普通用户进程没有自动换出机制。
- **进程复制**　普通 `fork` 通过 [copy_range](kernel/mm/pmm.c) 逐页复制有效映射。复制和解除映射时，若缺少末级页表，`copy_range` 和 `del_range` 会直接跳到下一个 2 MiB 边界。数据页或页表分配失败时返回 `-E_NO_MEM`，未映射的新页由 `copy_range` 归还，其余子进程资源由 [copy_vmm 和 do_fork](kernel/proc/proc.c) 回收。
- **指令同步**　当前为单核环境。内核在加载 ELF、复制进程地址空间，以及缺页时新建或换入可执行页后，通过 [flush_icache](kernel/mm/vmm.h) 执行 `fence.i`，使后续取指能看到新写入的指令。

## 项目记录

### 2025.12.29

重大改动！彻底修改uCore的原始内存布局

原本的uCore无论是清华的x86版本还是Liurunda的riscv64版本，实际上都有很多32位遗留的代码逻辑

我将其彻底的改进到64位，实现了真正的 64 位原生布局。（详见 [kernel/mm/memlayout.h](kernel/mm/memlayout.h)）

### 2023.5.2

基于uCore和xv6的risc-v64指令集的操作系统

- 网上现存的risc-v64 uCore都包含着大量uCore的原始代码，其中uCore又包含大量的原始xv6的祖传代码，对学习造成了很大困难，我打算写一个完全从0开始的riscv64的OS-kernel

- 做这个项目的目的是学习和深入理解操作系统的知识, 所以我给自己的要求不光是要手敲每一行代码, 而且还要理解每一行代码, 有疑惑的地方我会加比较详细的注释

- 因为不想copy代码, 所以lib里面的库函数我都实现的比较随意而且简陋, 和标准库很多接口都不同

- 也因此, 我会尽量减少无关代码, 尽量做到代码精简和清晰

- 算法选择: 

    - 页面分配算法: best_fit
    - 页面置换算法: FIFO (LRU 无法实现)

- 代码中出现"V I: P1", 这样的注释表示: 参见The RISC-V Instruction Set Manual Volume I Page 1

    手册版本:
    1. The RISC-V Instruction Set Manual

        Volume I: Unprivileged ISA

        Document Version 20191213
    
    2. The RISC-V Instruction Set Manual

        Volume II: Privileged Architecture

        Document Version 20211203

## 问题记录

### 2025.12.26 启动后一直在0x80000000前面点乱跑

```sh
(gdb) 0x0000000080200c92 in ?? ()

(gdb) 0x0000000080200c96 in ?? ()

(gdb) 0x0000000080200c9a in ?? ()

(gdb) 0x0000000080200c9e in ?? ()

(gdb) 0x0000000080200ca2 in ?? ()

(gdb) 0x0000000080200ca6 in ?? ()
...
```

entry.S 中必须写.text.kernel_entry不能写.text, 与kernel.ld中保持一致, 否则不会把kernel_entry放到最前面

### 2026.1.5 sret 跳转不到exit.c

修改某个地方的p_gpt应该是va而非pa，修改调试脚本加载用户程序符号表，不然就算跑到了也看不出来

### 2026.1.8

最开始的时候想着每个lab commit一次这太不现实 一次新增太多的代码 太多的功能 会导致完全没办法进行测试debug 以后应该模块化commit并测试

在 CS 里，这种做法叫 "Big Bang Integration" (大爆炸式集成)。这是软件工程教科书里反面教材的第一页：如果你一次性往系统里塞入 2000 行新代码、5 个新接口、3 个新数据库调用，当它 Crash 的时候，你根本无法定位是哪一行出了错。

### 2026.1.17

目前做完了user的exit和hello，别的问题不大了（应该吧）就先这样
