# Garret-OS

Garret-OS 是一个运行在 QEMU `virt` 上的 RV64 教学操作系统，参考了 [RISC-V uCore](https://github.com/Liurunda/riscv64-ucore/tree/lab8/lab8) 和 [xv6](https://github.com/mit-pdos/xv6-riscv)。内核使用 Sv39 分页，支持用户进程、Stride 调度、匿名管道和 [iFAT 文件系统](iFAT.md)。从 Shell 可以运行 ELF 程序、重定向输入输出、组合多级管道和管理文件链接。

## 构建与运行

在仓库根目录执行 `make build-sh`，构建成功后执行 `make qemu`。内核先运行内存自测和两组哲学家同步测试。看到 `$ ` 提示符后输入 `hello`，预期打印进程号和 `hello pass.`。

本项目在 Ubuntu 26.04 上验证。构建需要 GNU Make、Python 3 和 RISC-V 裸机交叉工具链，运行使用 `qemu-system-riscv64`。可用 `sudo apt install make python3 gcc-riscv64-unknown-elf binutils-riscv64-unknown-elf qemu-system-riscv gdb-multiarch` 安装构建、运行和调试工具。

| 构建命令 | 镜像内容 | 启动程序 |
| --- | --- | --- |
| `make build-sh` | [user/](user/) 下的全部用户程序 | 交互式 Shell |
| `make build-hello` | 仅 `hello` | `hello`，可将目标名换成 `forktest` 等其他程序 |
| `make build-all TEST=ls` | 全部用户程序 | `ls`，省略 `TEST` 时默认运行 `hello` |

[内核 Makefile](Makefile) 和 [用户态 Makefile](user/Makefile) 使用 C11、`rv64imac_zicsr` 和 `lp64`。`build-*` 会先清理产物，再生成 `ifat.img` 和内核 ELF `Garret-OS`，同时更新 [.vscode/launch.json](.vscode/launch.json) 中的用户程序符号路径。`make qemu` 和 `make debug` 沿用上次构建的启动程序和打包模式。

- **退出**　在交互式提示符下按 `Ctrl+C` 结束 Shell。正常回收后会看到 `all file systems unmounted.`、`init check memory pass.` 和 `Bye Bye!`。按 `Ctrl+A` 后再按 `x` 退出 QEMU。
- **调试**　在一个终端执行 `make debug`，另一个终端执行 `gdb-multiarch Garret-OS`，在 GDB 中依次执行 `target remote :1234` 和 `continue`。使用 VS Code 和 CodeLLDB 时，可参考 [launch.json](.vscode/launch.json) 和 [tasks.json](.vscode/tasks.json)。
- **文件保存**　`disk:` 是内存盘。重启 QEMU 会重新加载内核中打包的初始镜像，运行时创建的文件和链接不会写回宿主机。

## Shell 使用

以下示例可在全新启动的 `build-sh` 镜像中按顺序执行。命令名就是可执行文件的路径，例如 `hello` 和 `disk:/hello` 在初始工作目录中指向同一程序。

| 在 Shell 中输入 | 预期行为 |
| --- | --- |
| `ls -al` | 包含以点开头的名称，按目录项顺序显示类型、链接数、块数、字节数和名称 |
| `ln hello alias` | 创建硬链接，`hello` 和 `alias` 指向同一个 inode |
| `ln -s alias hi` | 创建保存目标路径 `alias` 的软链接 |
| `readlink hi` | 打印 `alias` |
| `ls -l hello alias hi` | 前两个名称的链接数都是 2，最后一行显示 `hi -> alias` |
| `hi` | 经软链接和硬链接找到并运行 `hello` |
| `ls hello > "my commands"` | 将一行 `hello` 写入文件，双引号保留文件名中的空格 |
| `sh "my commands"` | 从命令文件逐行执行 |
| `sh < "my commands"` | 从重定向的标准输入读取并执行同一条命令 |
| `ls hello \| sh` | 将上游输出的程序名交给下游 Shell 执行 |
| `ln -s "ls hello" step; readlink step \| sh \| sh` | 先创建软链接，再通过三级管道依次输出命令、列出 `hello` 并运行它 |

[Shell](user/sh.c) 在双引号外用分号分隔顺序执行的命令，用竖线连接并发运行的进程。`<` 和 `>` 优先于管道连接，`>` 会创建或截断文件。输入行最多保留 4095 字节，每条命令最多有 32 个参数，含程序名。当前没有后台作业和内建 `cd`。

[ls](user/ls.c) 默认列出当前目录并跳过以点开头的名称。`-a` 包含隐藏项，`-l` 显示详细信息，可合并为 `-al`。`--` 结束选项解析。`ls -l` 保留末级软链接，查看指向目录的链接内容时在路径末尾加 `/`。

## 系统架构

| 模块 | 入口和职责 |
| --- | --- |
| 启动 | [entry.S](kernel/init/entry.S) 启用 Sv39 并切换到内核虚拟地址。[init_kernel](kernel/init/init.c) 初始化物理内存、异常入口、换页、调度、进程、文件系统和时钟 |
| 进程与调度 | [proc.c](kernel/proc/proc.c) 管理 `fork`、`exec`、`exit` 和 `wait`。[Stride 调度器](kernel/proc/stride_scheduler.c) 选择可运行进程。[等待队列](kernel/sync/wait.c)、信号量和管程协调阻塞与唤醒 |
| 异常与系统调用 | [用户库](user/lib/syscall.c) 通过 `ecall` 进入 [trap.c](kernel/trap/trap.c)。[系统调用表](kernel/syscall/syscall.c) 用 `a0` 接收调用号并返回结果，`a1` 至 `a5` 传递参数。不可恢复的用户态访存异常终止故障进程，父进程可继续运行 |
| 文件与设备 | [文件层](kernel/fs/file.c) 管理描述符，标准输入为 0，标准输出为 1。VFS 把磁盘路径交给 [iFAT](iFAT.md)，[匿名管道](kernel/fs/pipe.c) 通过两个端点共享 512 字节环形缓冲区，不占磁盘目录项 |

[内核输出接口](kernel/lib/stdio.h) 和 [用户态输出接口](user/lib/stdio.h) 提供 `putstr`、`put_i64` 和 `put_u64`。内核直接使用控制台，用户程序通过文件描述符输出，因此可接入管道或重定向到文件。

## 内存管理

- **地址空间**　[内存布局](kernel/mm/memlayout.h) 规定页大小为 4 KiB。物理内存范围为 `[0x80000000, 0x88000000)`，内核从物理地址 `0x80200000` 启动。`VA_PA_OFFSET` 只用于 DRAM 直接映射。用户地址范围为 `[0x00200000, 0x80000000)`，顶部 1 MiB 为用户栈区，最低一页为保护页。
- **内核分配**　[Best Fit](kernel/mm/best_fit_pmm.c) 管理连续物理页。[SLOB](kernel/mm/slob.c) 保留 `malloc(n)` 和 `free(ptr, n)` 接口，释放时传入原申请大小。最多 4064 字节的请求按 16 字节对齐，在页内首次适配。释放时合并相邻空闲块，整页空闲后归还物理页。更大的请求直接分配连续页。
- **用户页**　[虚拟内存管理器](kernel/mm/vmm.c) 按读、写、取指检查 VMA 权限，为合法缺页分配清零的物理页。内核关闭全局 `SUM`，通过 `copy_from_user()` 和 `copy_to_user()` 逐页检查并复制用户数据。当前 [FIFO 换页](kernel/mm/fifo_swap.c) 用于内存自测，普通用户进程没有自动换出机制。
- **进程复制**　普通 `fork` 通过 [copy_range](kernel/mm/pmm.c) 逐页复制有效映射。数据页分配失败时返回 `-E_NO_MEM`。创建页表失败时，`copy_range` 先归还未映射的新页。两条路径都由 [copy_vmm 和 do_fork](kernel/proc/proc.c) 回收已建立的子进程资源。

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
