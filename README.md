# Garret-OS

Garret-OS 是一个运行在 QEMU `virt` 上的 RV64 教学操作系统，参考了 [RISC-V uCore](https://github.com/Liurunda/riscv64-ucore/tree/lab8/lab8) 和 [xv6](https://github.com/mit-pdos/xv6-riscv)。内核使用 Sv39 分页，支持用户进程、Stride 调度和匿名管道。iFAT 文件系统通过 VirtIO Block 读写宿主机上的[持久盘](#持久盘与用户程序更新)，重启 QEMU 后可继续使用已同步的文件、目录和链接。通过 Shell 可以运行 ELF 程序和脚本，用重定向和多级管道处理文本。

[构建与运行](#构建与运行) · [自动化测试](#自动化测试) · [Shell 使用](#shell-使用) · [系统架构](#系统架构) · [进程、调度与时钟](#进程调度与时钟) · [内存管理](#内存管理) · [iFAT 文件系统](#ifat-文件系统) · [项目记录](#项目记录) · [问题记录](#问题记录)

## 构建与运行

在仓库根目录执行 `make build-sh`，构建成功后执行 `make qemu`。内核先运行内存自测和两组哲学家同步测试。看到 `$ ` 提示符后输入 `hello`，预期打印进程号和 `hello pass.`。

本项目在 Ubuntu 26.04 上验证。构建需要 GNU Make、Python 3 和 RISC-V 裸机交叉工具链，运行使用 `qemu-system-riscv64`。可用 `sudo apt install make python3 gcc-riscv64-unknown-elf binutils-riscv64-unknown-elf qemu-system-riscv gdb-multiarch` 安装构建、运行和调试工具。磁盘路径检查用到 `realpath -m`，重建时的编号备份用到 `mv -T --backup=numbered`。

| 构建命令 | 初始镜像内容 | 启动程序 | 默认持久盘 |
| --- | --- | --- | --- |
| `make build-sh` | [user/](user/) 下的全部用户程序 | 交互式 Shell | `disk.img` |
| `make build-all TEST=ls` | 全部用户程序 | `ls`，省略 `TEST` 时默认运行 `hello` | `disk.img` |
| `make build-hello` | 仅 `hello` | `hello`，可换成 `forktest` 等其他程序 | `disk-hello.img`，按程序名分盘 |

[内核 Makefile](Makefile) 和 [用户态 Makefile](user/Makefile) 均使用 C11、`lp64` 和 `-Werror`。`kernel/` 使用 `rv64imac_zicsr_zifencei`，工具链和运行环境需要支持 `fence.i`。`user/` 和共享库 `lib/` 使用 `rv64imac_zicsr`。[.clangd](.clangd) 按目录使用相同的指令集和 ABI，覆盖编译数据库中旧的 `-march` 和 `-mabi` 参数。

- **切换启动程序**　`build-*` 先清理产物，再生成 `ifat.img` 和内核 ELF `Garret-OS`，并更新 [.vscode/launch.json](.vscode/launch.json) 中的用户程序符号路径。
- **增量构建**　`make Garret-OS`、`make qemu` 和 `make debug` 沿用上次选择的启动程序和打包模式。编译器用 `-MMD -MP` 生成 `.d` 文件，修改头文件会重编译依赖它的对象。修改 [kernel.ld](kernel.ld) 或 [user.ld](user/user.ld) 会重新链接相应的 ELF。用户程序更新会重新生成 `ifat.img`，磁盘内容变化不会触发内核重新链接。
- **退出**　在交互式提示符下按 `Ctrl+C` 结束 Shell。正常回收后会看到 `all file systems unmounted.`、`init check memory pass.` 和 `Bye Bye!`。按 `Ctrl+A` 后再按 `x` 退出 QEMU。
- **调试**　在一个终端执行 `make debug`，另一个终端执行 `gdb-multiarch Garret-OS`，在 GDB 中依次执行 `target remote :1234` 和 `continue`。使用 VS Code 和 CodeLLDB 时，可参考 [launch.json](.vscode/launch.json) 和 [tasks.json](.vscode/tasks.json)。

### 持久盘与用户程序更新

`ifat.img` 是构建时生成的初始镜像。首次创建持久盘时，Makefile 将它完整复制到上表指定的文件。QEMU 将持久盘接入虚拟机，Garret-OS 把盘上的 iFAT 卷挂载到 `disk:`。

**`make clean` 和 `make build-*` 都保留已有持久盘。** 这会保留运行时创建的文件，也会保留盘上的旧版用户程序。重新编译 Shell 后，直接启动原卷仍会运行旧版 Shell。

| 目的 | 在宿主机上操作 |
| --- | --- |
| 继续使用原卷 | 执行 `make qemu`。`build-sh` 和 `build-all` 默认共用 `disk.img` |
| 保留原卷，试用新版程序 | 选择一个尚不存在的文件名，例如 `make qemu DISK_IMAGE=disk-demo.img`，用当前初始镜像创建独立的卷 |
| 备份并重建当前卷 | 先退出 QEMU，再执行 `make reset-disk`。若原卷为 `disk.img`，首次备份为 `disk.img.~1~`，以后依次编号。新卷只含初始镜像中的内容 |

自定义的 `DISK_IMAGE` 不会写入启动配置。使用同一自定义盘时，构建、运行、调试和重建都要传入相同路径。Makefile 会解析目录别名和软链接，拒绝将 `ifat.img` 用作持久盘。即使初始镜像尚未生成，这项检查也会生效。

**手动验证跨重启保存**　以下示例使用一块新盘，假定 `disk-demo.img` 尚不存在。

1. 在宿主机依次执行 `make build-sh DISK_IMAGE=disk-demo.img` 和 `make qemu DISK_IMAGE=disk-demo.img`。
2. 在 Garret-OS 的 `$ ` 提示符下输入 `echo saved >note`。等下一个提示符出现，确认没有同步错误，再按 `Ctrl+C`。看到 `all file systems unmounted.` 和 `Bye Bye!` 后，按 `Ctrl+A` 再按 `x` 退出 QEMU。
3. 在宿主机再次执行 `make qemu DISK_IMAGE=disk-demo.img`。进入 Shell 后输入 `cat note`，应读到 `saved`。即使两次启动之间执行了 `make clean DISK_IMAGE=disk-demo.img`，结果也相同。

若要重新开始这组示例，退出 QEMU 后执行 `make reset-disk DISK_IMAGE=disk-demo.img`。原来的 `note` 留在编号备份中。

## 自动化测试

在仓库根目录执行 `make test` 即可运行全部 **29 个用例**，无需预先构建镜像。其中 25 个用户程序各自独立启动，`sh` 在一次会话中逐条检查 68 行命令，另有 3 个用例验证[跨重启持久化与刷盘](#610-跨重启持久化与刷盘)。只跑这 3 项可执行 `python3 tools/test.py persist unmount flush`。

| 命令 | 用途 |
| --- | --- |
| `make test TEST=dirtest` | 单独运行目录测试 |
| `make test TEST=sh` | 单独运行 Shell 回归，检查目录、链接、脚本、管道、标准输出与标准错误的分流和合流，最后运行 `dirtest` |
| `make test TEST=persist` | 同一卷启动 4 次，在提示符处强制停止 QEMU，重启检查文件、链接、可执行程序和重定向的诊断 |
| `make test TEST=unmount` | 同一卷独立启动两次 `filetest`，检查卸载时写回的删除操作 |
| `make test TEST=flush` | 用 QEMU `blkdebug` 分别在 Shell 同步和卸载时注入 FLUSH 错误，检查报错和恢复 |
| `python3 tools/test.py --list` | 列出可选用例 |
| `python3 tools/test.py --timeout 120 dirtest sh` | 按指定顺序运行两个用例，将每次等待串口输出的超时上限调至 120 秒 |

[测试脚本](tools/test.py) 需要 Python 3.9 或更高版本，仅使用标准库。它将当前源码（含未提交的修改）复制到临时目录中构建，每个用例创建一块新盘，只有同一用例的多次启动共用该盘。工作区的持久盘、编译产物、启动配置和 `.vscode/launch.json` 均保留。独立程序从启动到退出默认限时 90 秒。Shell 启动、每条命令和退出分别计时。

构建和串口输出默认保存在 `.cache/test/<用例名>.log`，重跑会覆盖同名日志。Shell 输出不符时，脚本会报告命令序号、命令内容、预期匹配模式和实际收到的串口输出片段。可按[第 6.9 节](#69-标准错误与重定向)的序号定位 stderr 检查，并在 `.cache/test/sh.log` 中查看上下文。

构建失败、超时、panic 或输出不符时，脚本结束当前用例并继续运行后续用例。全部通过时退出码为 0，有失败时返回非零值。

### 验收记录

在 QEMU 10.2.1 上，`make test` 全量回归 **29/29 通过**。共启动 QEMU 34 次，全部通过内存自测、两组哲学家同步测试和 iFAT 挂载检查。31 次正常卸载并通过内存回收检查，`persist` 有 2 次按计划在提示符处停止 QEMU，`flush` 有 1 次按预期报告卸载失败。覆盖范围见 [iFAT 第 6.6 节](#66-自动化回归)。

- [priority](user/priority.c) 检查五个子进程是否都已回收且结果为正。`make test TEST=priority` 还核对取整后的工作量比例，实测为 1∶2∶3∶4∶5。
- [sleep](user/sleep.c) 连续休眠 10 次，每次 100 个滴答，本次实测共 10010 毫秒。脚本核对 10 次休眠的输出，实际耗时随调度变化。

下表保留 `c025978` 的历史专项检查记录，独立于当前的 `make test`。

| 验证方式 | 实测结果 |
| --- | --- |
| Shell 与 iFAT | `forktest > out` 的输出从修复前的 15 字节恢复到 453 字节。嵌套脚本、退出状态、ELF 入口、路径错误码和删除后同步的检查见 [iFAT 第 6.7 节](#67-同步与-shell-专项验收) |
| GDB 检查调度与时钟 | 将 `init` 的 `stride` 置于 64 位上限附近，调度后基准归零，`stride` 变为 2³⁰。模拟中断延迟 7 个周期后，内核一次计入 8 个滴答，将下一次中断设在原定期限之后 8 个周期 |
| GDB 检查内存管理 | 核对 4 KiB、2 MiB 和 1 GiB 叶子映射，未映射地址和未对齐的大页均翻译失败。初始化第二个 FIFO 队列后，原队列的首节点不变。[test_bit](kernel/lib/atomic.h) 在位偏移 63、64、127、128 处均读到预期值 |
| 用户程序以 `-O2` 编译 | [divzero](user/divzero.c) 直接执行 `divw`，确认除零结果为 −1。[matrix](user/matrix.c) 按模 2³² 进行无符号乘加，21 个子进程均正常退出并被父进程回收 |
| clangd 检查 | 分别检查 `kernel/driver/timer.c`、`user/divzero.c` 和 `lib/string.c`，三者的指令集与 ABI 均符合构建参数，诊断为 0 个错误 |

## Shell 使用

执行 `make build-sh` 和 `make qemu` 后，初始工作目录是 `disk:/`，镜像中的用户程序都放在这里。输入 `help` 查看命令列表，输入 `help grep` 查看单条命令的用法。以下示例可在同一次启动中按顺序执行。文件和链接会跨重启保留，重复练习时可[另选一块新盘](#持久盘与用户程序更新)，避免覆盖已有文件。

### 常用命令

| 命令 | 用法与限制 |
| --- | --- |
| [help](user/help.c)、[sh](user/sh.c) | `help [command]` 显示用法。`sh [command-file]` 从文件或标准输入读取命令 |
| [pwd](user/pwd.c)、[cd](user/sh.c)、[ls](user/ls.c) | 显示当前路径、切换目录或列出文件。`cd` 不带参数时回到启动根，`ls -al` 包含隐藏项并显示详情 |
| [mkdir](user/mkdir.c)、[rmdir](user/rmdir.c) | 按参数顺序创建目录或删除空目录。父目录必须已经存在 |
| [touch](user/touch.c)、[rm](user/rm.c) | `touch` 创建缺失的文件并保留已有内容，`-c` 跳过缺失项。iFAT v1 没有时间戳。`rm` 删除文件或链接，`-f` 忽略路径不存在的错误 |
| [cp](user/cp.c)、[mv](user/mv.c) | `cp 源 目标` 复制普通文件。`mv 源 目标` 在同一卷内改名或移动文件、链接和目录。给出多个源时，最后一个参数必须是目录 |
| [ln](user/ln.c)、[readlink](user/readlink.c) | `ln 目标 新名称` 创建硬链接，`ln -s 目标 新名称` 创建软链接，`readlink` 打印软链接保存的路径 |
| [echo](user/echo.c)、[cat](user/cat.c) | `echo -n` 省略末尾换行。`cat` 依次输出各个输入的内容 |
| [grep](user/grep.c) | `-i` 忽略 ASCII 大小写，`-n` 显示行号，`-v` 反选，`-F` 按字面匹配。默认支持 `^`、`.`、`*`、`$`，每行最多 64 KiB，换行符另计 |
| [wc](user/wc.c) | `-l`、`-w`、`-c` 分别统计换行符、单词和字节。默认依次输出三项，指定多个文件时另列合计 |

`cat`、`grep` 和 `wc` 省略文件名或遇到 `-` 时从标准输入读取。在终端输入数据后，按 `Ctrl+D` 结束读取。`ls`、`touch`、`cp`、`mv`、`rm`、`cat`、`grep` 和 `wc` 支持用 `--` 结束选项解析，例如 `touch -- -file`。

### 写入、筛选与备份

下面的例子把两行日志写入文件，统计以 `error` 开头的行，再复制、改名并核对备份。最后两步清理示例文件和目录。

| 在 Shell 中输入 | 预期行为 |
| --- | --- |
| `mkdir demo demo/archive` | 创建工作目录和备份目录 |
| `touch demo/log` | 创建空文件 |
| `echo "OK boot" > demo/log` | 写入第一行 |
| `echo "error disk" >> demo/log` | 在文件末尾追加第二行 |
| `cat demo/log \| grep -i "^error" \| wc -l` | 打印 `1` |
| `cp demo/log demo/archive` | 生成副本 `demo/archive/log` |
| `mv demo/archive/log demo/archive/previous` | 将副本改名为 `previous` |
| `wc demo/archive/previous` | 打印 `2 4 19 demo/archive/previous` |
| `rm demo/log demo/archive/previous` | 删除原文件和副本 |
| `rmdir demo/archive demo` | 先删除空子目录，再删除父目录 |

`cp` 和 `mv` 在处理多个源之前检查目标名称。如果 `a/x` 和 `b/x` 都要写到 `dst/x`，命令会报告 `duplicate target` 并停止，两个源和原目标都保留。单个源路径无效时，命令会报告该路径并继续处理其他有效源。具体的覆盖规则见 [iFAT 第 4.7 节](#47-复制与重命名)。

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

[mkdir](user/mkdir.c) 和 [rmdir](user/rmdir.c) 按参数顺序处理多个路径，某个路径出错后仍会继续处理后面的路径。创建时父目录必须已存在。删除前先清空目录，离开该目录并关闭仍指向它的描述符。详情见 [iFAT 多级目录管理](#46-多级目录管理)。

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

**脚本与标准输入**　`sh 文件名` 和 `sh < 文件名` 用独立描述符读取普通脚本文件，读取范围以打开时的文件长度为限。即使 `sh cmds >> cmds` 把输出追加到脚本自身，本次执行也不会读回新增内容。末行没有换行符时仍会执行。默认情况下，脚本中的命令从标准输入读到 EOF，嵌套的 `sh` 不会重复执行余下的行。要给命令提供数据，可用 `sh 文件名 < 数据文件` 或 `上游命令 | sh 文件名`。不带文件名的 `上游命令 | sh` 则直接从管道读取命令。

**退出状态**　命令失败后，Shell 仍会执行后续命令。正常读到文件末尾时，脚本返回最后一条非空命令的状态，空脚本返回 0。管道成功启动后，Shell 回收所有子进程并取末段的退出状态。创建管道或等待子进程失败时，该条命令的状态为相应错误码。脚本读取失败时，Shell 直接以读取错误码退出。

[ls](user/ls.c) 默认列出当前目录并跳过以点开头的名称。`-a` 包含隐藏项，`-l` 显示详细信息，可合并为 `-al`。`--` 结束选项解析。`ls -l` 保留末级软链接，查看指向目录的链接内容时在路径末尾加 `/`。

### 标准错误与重定向

命令从标准输入（`stdin`，0）读取数据，把正常结果写到标准输出（`stdout`，1），把参数错误、文件错误等诊断写到标准错误（`stderr`，2）。默认情况下，两路输出都显示在终端，管道只把上游的标准输出交给下游。

`<` 指定输入文件。将标准输出写入文件时，`>` 覆盖原内容，`>>` 在末尾追加，也可写成 `1>` 和 `1>>`。将标准错误写入文件时，用 `2>` 覆盖、`2>>` 追加。输出文件不存在时会创建。编号要紧挨 `>`，例如 `echo 2 >out` 会把数字 `2` 写入 `out`。

先执行 `echo ok >data`，并保持 `missing` 不存在。这样 `cat missing data` 会先报告 `cat: cannot open missing, error -16`，再输出一行 `ok`。按顺序执行下表中的命令即可观察两路输出各自的去向。

| 在 Shell 中输入 | 预期行为 |
| --- | --- |
| `cat missing data >out 2>err` | `out` 只有 `ok`，`err` 只有错误信息 |
| `cat missing 2>>err` | 追加一条错误信息，执行 `wc -l <err` 得到 `2` |
| `cat missing data >log 2>&1` | `log` 依次包含错误信息和 `ok` |
| `cat missing data 2>&1 >out` | 错误信息显示在终端，`out` 只有 `ok` |
| `cat missing data \| wc -l` | 错误信息显示在终端，下游只统计到 `1` 行 |
| `cat missing data 2>&1 \| wc -l` | 两路输出都进入管道，下游打印 `2` |
| `cat missing data 2>&1 >out \| wc -l` | 只有错误信息进入管道，下游打印 `1`，`out` 只有 `ok` |
| `echo notice 2>err 1>&2` | 标准输出跟随标准错误，`err` 中只剩 `notice` |

**重定向顺序**　Shell 先接好管道，再从左到右处理输出重定向。`2>&1` 将标准错误送到标准输出**当时**指向的文件、终端或管道。随后改变标准输出的去向不会影响标准错误。`1>&2` 的方向相反。每条命令对同一描述符只能显式重定向一次，复制的源编号只支持 `1` 和 `2`。

**输入文件打开失败**　Shell 会在截断标准输出文件前尝试打开输入文件。`cat >out 2>err <missing` 会保留 `out` 的原内容，并把诊断写入 `err`。若改成 `cat >out <missing 2>err`，报错时 `2>err` 尚未生效，诊断仍发往原来的标准错误。

**交互式 Shell**　[Shell](user/sh.c) 单独打开 `stdout:` 设备显示提示符和按键回显。运行 `sh 2>err` 后，输入 `cat missing`，再按 `Ctrl+C` 返回上层 Shell。执行 `cat err` 可以看到错误信息，文件里不会记录提示符、输入的命令或退格字符。

## 系统架构

| 模块 | 入口和职责 |
| --- | --- |
| 启动 | [entry.S](kernel/init/entry.S) 启用 Sv39 并切换到内核虚拟地址。[init_kernel](kernel/init/init.c) 初始化物理内存、异常入口、换页、调度、进程、文件系统和时钟 |
| 进程与调度 | [proc.c](kernel/proc/proc.c) 管理 `fork`、`exec`、`exit` 和 `wait`。[Stride 调度器](kernel/proc/stride_scheduler.c) 选择可运行进程。[等待队列](kernel/sync/wait.c)、信号量和管程协调阻塞与唤醒 |
| 异常与系统调用 | [用户库](user/lib/syscall.c) 通过 `ecall` 进入 [trap.c](kernel/trap/trap.c)。[系统调用表](kernel/syscall/syscall.c) 用 `a0` 接收调用号并返回 64 位结果，`a1` 至 `a5` 传递参数。不可恢复的用户态访存异常终止故障进程，父进程可继续运行 |
| 文件与设备 | [文件层](kernel/fs/file.c) 管理描述符。[VFS](kernel/fs/vfs_path.c) 管理工作目录并将磁盘路径交给 [iFAT](#ifat-文件系统)。[匿名管道](kernel/fs/pipe.c) 通过两个端点共享 512 字节环形缓冲区，不占磁盘目录项 |
| 块设备 | [init_ide](kernel/driver/ide.c) 将 `DEV_DISK` 接到 [VirtIO Block](kernel/driver/virtio_disk.c)，供 iFAT 使用。`DEV_SWAP` 使用独立的 [32 KiB 内存盘](kernel/driver/ramdisk.c)，仅供换页自测 |

### 标准流与用户态诊断

[user_main](kernel/proc/proc.c) 为首个用户进程打开 `stdin:` 和 `stdout:`，再用 `dup_file` 将标准输出复制到标准错误。[三个标准描述符](lib/unistd.h) 分别是 `FD_STDIN`（0）、`FD_STDOUT`（1）和 `FD_STDERR`（2）。两个输出最初指向同一终端，之后可以分别关闭或[重定向](#标准错误与重定向)。

[内核输出接口](kernel/lib/stdio.h) 直接使用控制台。[用户态输出接口](user/lib/stdio.c) 的 `putstr`、`put_i64` 和 `put_u64` 将正常结果写入标准输出。`puterr` 将消息写入标准错误，`write_error` 可拼接多段文本并附上错误码。[文件错误](user/lib/file.c)和[用户态断言](user/lib/assert.c)都使用这条诊断路径。

`write_error` 将不超过 `PIPE_BUF_SIZE`（512 字节）的诊断合成一次写入，利用[管道](kernel/fs/pipe.c)的小块写入原子性，避免多个进程的短消息交错。更长的诊断分段写出，段与段之间可能插入其他进程的输出。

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
| VirtIO Block 寄存器虚拟地址 | `[0xFFFFFFFF40000000, 0xFFFFFFFF40001000)` | [驱动](kernel/driver/virtio_disk.c) 单独映射物理地址 `0x10001000` 起的 4 KiB MMIO 页，仅内核可读写 |
| 初始空闲物理页 | `[0x84000000, 0x88000000)` | 从 `KERNEL_END_PA` 到 `DRAM_END_PA`，共 16384 页 |
| 用户虚拟地址 | `[0x00200000, 0x80000000)` | 由各进程的页表映射。顶部 1 MiB 为用户栈区，栈区最低一页为保护页 |

- **启动页表**　[entry.S](kernel/init/entry.S) 为 Sv39 根页表保留完整的 4 KiB，共 512 项。索引 2 和 510 分别建立 1 GiB 恒等映射和高地址直接映射，索引 511 留零。[test_page](kernel/mm/pmm.c) 根据根表叶子项逐页核对整个 DRAM 直接映射区的物理地址和权限。自测清理时先解除测试映射、刷新 TLB，再回收相应的物理页和页表。
- **内核分配**　[Best Fit](kernel/mm/best_fit_pmm.c) 管理连续物理页。[SLOB](kernel/mm/slob.c) 保留 `malloc(n)` 和 `free(ptr, n)` 接口，释放时传入原申请大小。最多 4064 字节的请求按 16 字节对齐，在页内首次适配。释放时合并相邻空闲块，整页空闲后归还物理页。更大的请求直接分配连续页。
- **创建映射**　[vm_map](kernel/mm/vmm.c) 先检查长度和用户地址边界，再按页向外对齐，检查整个区间是否与已有虚拟内存区域（VMA）重叠。相邻区域可以共存。零长度、越界或重叠返回 `-E_INVAL`，分配 VMA 失败返回 `-E_NO_MEM`。
- **查询映射**　[get_page](kernel/mm/pmm.c) 查询普通页时允许省略页表项输出。若提供输出指针，函数会写入末级页表项的地址，缺少对应页表时写入 `NULL`。只有有效映射才返回物理页对象。调试函数 `va2pa_mmu` 遇到叶子项即停止，按所在层级取虚拟地址的低 30、21 或 12 位作为页内偏移。
- **用户页**　[虚拟内存管理器](kernel/mm/vmm.c) 按读、写、取指检查 VMA 权限，为合法缺页分配清零的物理页。内核关闭全局 `SUM`，通过 `copy_from_user()` 和 `copy_to_user()` 逐页检查并复制用户数据。
- **换页**　每个地址空间独立维护 [FIFO 队列](kernel/mm/fifo_swap.c)。[换出](kernel/mm/swap.c)时先将页面写入交换设备，再将页表项改为换出记录，刷新 TLB 后才归还物理页。当前换页仅用于内存自测，普通用户进程没有自动换出机制。
- **进程复制**　普通 `fork` 通过 [copy_range](kernel/mm/pmm.c) 逐页复制有效映射。复制和解除映射时，若缺少末级页表，`copy_range` 和 `del_range` 会直接跳到下一个 2 MiB 边界。数据页或页表分配失败时返回 `-E_NO_MEM`，未映射的新页由 `copy_range` 归还，其余子进程资源由 [copy_vmm 和 do_fork](kernel/proc/proc.c) 回收。
- **指令同步**　当前为单核环境。内核在加载 ELF、复制进程地址空间，以及缺页时新建或换入可执行页后，通过 [flush_icache](kernel/mm/vmm.h) 执行 `fence.i`，使后续取指能看到新写入的指令。

## iFAT 文件系统

iFAT（Inode-based File Allocation Table）是 Garret-OS 用于加载用户程序和存放文件的文件系统。内核启动时将 iFAT v1 镜像挂载到 `disk:`，通过 VFS 按路径打开 ELF。用户程序可以在同一卷上管理多级目录、读写普通文件、创建硬链接和软链接。

[1. 镜像与执行](#1-从镜像构建到程序执行) · [2. 磁盘格式](#2-磁盘格式) · [3. 挂载校验](#3-挂载与一致性校验) · [4. 文件与目录操作](#4-文件与目录操作) · [5. 同步与卸载](#5-同步卸载与实现边界) · [6. 回归验证](#6-回归验证) · [7. 设计来源](#7-设计来源与取舍)

**目录项保存名称和 inode 编号，inode 记录文件属性和首块号，FAT 记录后续块号。** 同一 inode 可以有多个硬链接，共享一条块链。软链接有独立的 inode 和数据块，保存目标路径。inode 的类型字段和 FAT 表项分别标识空闲 inode 与空闲块，卷内无需额外的分配位图。

v1 面向能将整张 FAT 驻留内存的小卷。默认镜像为 16 MiB，除根目录外有 254 个可分配的 inode。重启 QEMU 时，内核从所选的[持久盘](#持久盘与用户程序更新)重新读取并校验卷上的元数据。

### 1. 从镜像构建到程序执行

| 阶段 | 实现与数据流 |
| --- | --- |
| 生成镜像 | [Makefile](Makefile) 按启动程序和打包模式选择 `user/*.out`，交给 [mkifat.py](tools/mkifat.py)。工具去掉文件名末尾的 `.out`，将普通文件写入根目录，在临时文件中完成镜像后再替换输出文件 |
| 准备持久盘 | 持久盘独立于[内核 ELF](kernel.ld)。创建新卷时，Makefile 先在目标目录把 `ifat.img` 复制到临时文件，再为完整副本建立目标硬链接，避免覆盖并发创建的卷 |
| 接入设备 | `make qemu` 和 `make debug` 将所选的 raw 镜像作为 `virtio-blk-device` 接到 `virtio-mmio-bus.0`，使用 `cache=writeback` 和 `werror=report`。[驱动](kernel/driver/virtio_disk.c) 通过 VirtIO MMIO v2 协商 `VERSION_1` 和 `FLUSH`，读取设备容量并初始化队列 0 |
| 挂载与启动 | [init_fs](kernel/fs/fs.c) 初始化 VFS，注册块设备 `disk`，调用 [mount_vfs_dev](kernel/fs/vfs_dev.c) 挂载 iFAT。[init_main](kernel/proc/proc.c) 通过 [set_bootfs](kernel/fs/vfs.c) 设置启动根和当前工作目录 |
| 加载 ELF | [do_execve](kernel/proc/proc.c) 以只读方式打开指定路径。`load_bin` 检查文件类型、ELF 头、程序头表和可加载段范围。`read_bin` 按偏移定位并读取。短读或可加载段按页对齐后重叠，均返回 `-E_INVAL_ELF` |

**设备初始化**　默认卷有 32768 个 512 字节扇区。启动时应先看到 `VirtIO disk: 32768 sectors, flush enabled.`，随后看到 `iFAT mounted on disk.`。缺少设备、磁盘只读或设备不支持 FLUSH 时，内核会在挂载前停止启动。当前驱动按启动时的容量访问磁盘，不支持运行中换盘或调整容量。

**块读写**　[磁盘设备层](kernel/fs/dev_disk.c) 把每个 4 KiB 块换算为 8 个扇区，每批最多传输 4 个块。读写和刷盘共用一个信号量，同一时刻只提交一个请求。[virtio_request](kernel/driver/virtio_disk.c) 在分离式队列中依次连接请求头、数据缓冲区和状态字节，FLUSH 省略数据段。驱动向设备提供物理地址，通知设备后轮询完成队列。挂载早于[时钟中断初始化](kernel/init/init.c)，因此超时检查直接读取硬件计时器。

**程序加载**　以 `make build-hello` 为例，构建目标选择 [hello](user/hello.c)，镜像中的路径为 `disk:/hello`。启动时 `user_main` 把相对路径 `hello` 交给 `kernel_execve`。加载器与用户程序共用 [文件层](kernel/fs/file.c) 的打开、定位、读取和关闭接口。

`make build-sh` 将全部用户程序打包，并将 [Shell](user/sh.c) 设为启动程序。`make build-all TEST=ls` 打包同一组程序，启动后由 [ls](user/ls.c) 列出根目录。两种构建都用 `make qemu` 启动，命令和管道示例见 [Shell 使用](#shell-使用)。

**只有新映像和参数栈都准备好，`exec` 才替换当前进程的地址空间。** 加载失败时，原程序可以继续处理错误。代价是加载期间新旧映像同时占用内存。

1. **保留原文件表**　`do_execve` 先把路径和参数复制到内核，再复制文件表。[close_files](kernel/fs/fs.c) 在副本中关闭编号从 3 起的描述符。标准输入、标准输出和标准错误保留各自的重定向或关闭状态。可执行文件在副本中打开，加载结束后无论成功与否都关闭。
2. **构造新映像**　`load_bin` 在分配新地址空间前检查入口是否按 2 字节对齐，避免写入 `sepc` 时丢失最低位。加载时还要求入口落在可执行段由文件提供的字节范围内。任一条件不满足都返回 `-E_INVAL_ELF`。加载器在新页表中映射程序段和用户栈，通过 [copy_to_vmm](kernel/mm/vmm.c) 写入参数字符串、`argc` 和 `argv`。普通系统调用的 `copy_to_user` 仍限于当前进程的地址空间。
3. **成功切换或失败返回**　[replace_curr_vmm](kernel/proc/proc.c) 切换页表、刷新 TLB 并释放对旧地址空间的引用。内核执行 `fence.i`，设置用户栈指针和入口地址，最后释放对旧文件表的引用。若打开或加载失败，内核回收已分配的新资源，恢复原文件表，向原程序返回错误码。

[Shell](user/sh.c) 用 `private_fd` 将脚本、管道端点、交互回显和 `cd` 的备份描述符放在 3 及以上，避免占用启动方已关闭的标准流。`runcmd` 在子进程中接入管道，再应用[显式重定向](#标准错误与重定向)，最后把原命令名交给 `exec`。若命令名不含 `/` 和 `:`、长度不超过 255 字节，且首次调用返回 `-E_NOENT`，Shell 会在名称前加 `/` 再试一次，保留原来的 `argv`。这条规则只用于 Shell 查找程序，内核始终按传入的路径执行。

最终加载失败时，子进程通过当前的标准错误报告出错的路径。重定向在 `exec` 前完成，文件创建和截断的效果会保留。例如 `absent >out 2>err` 在找不到程序时会留下空的 `out`，诊断写入 `err`。父进程通过 `wait_pipeline` 回收全部子进程，取管道末段的退出状态。脚本正常读到末尾时返回最后一条非空命令的状态，具体用法见 [Shell 使用](#链接脚本与管道)。

### 2. 磁盘格式

[内核结构定义](kernel/fs/ifat.h) 与 [镜像生成工具](tools/mkifat.py) 使用相同的磁盘布局。块号从 0 开始，块大小固定为 4096 字节，多字节整数均为小端无符号数。每块可容纳 1024 个 FAT 表项。设卷共 N 块，FAT 占 F = ⌈N / 1024⌉ 块，数据区首块 D = 2 + F。

| 区域 | 块号 | 内容 |
| --- | --- | --- |
| 超级块 | 0 | 前 16 字节依次为 ASCII 标识 `iFAT`、版本 1、块大小、总块数，各占 4 字节，其余字节为 0 |
| inode 表 | 1 | 256 项，每项 16 字节。0 号保留，1 号为根目录，2～255 号可分配 |
| FAT | 2 至 D−1 | 每项 4 字节，直接用磁盘块号作下标 |
| 数据区 | D 至 N−1 | 普通文件、目录和软链接的块链。`mkifat.py` 从 D 开始分配根目录 |

默认卷有 4096 块，FAT 位于块 2～5，inode 表和 FAT 共占 20 KiB。只含 `.` 和 `..` 的根目录占用块 6，剩余 4089 个空闲块。以仅装入 `hello` 的镜像为例，若 ELF 占 6 块，卷内就剩余 4083 个空闲块。

#### 2.1 磁盘 inode

| 字节偏移 | 类型 | 字段 | 约束 |
| ---: | --- | --- | --- |
| 0 | u64 | `size` | 普通文件、目录或软链接目标的字节长度 |
| 8 | u32 | `first_block` | 空文件为 0，非空文件指向数据区 |
| 12 | u16 | `type` | 0 表示空闲，已分配项使用 [S_IFREG、S_IFDIR 或 S_IFLNK](lib/stat.h) |
| 14 | u16 | `nlinks` | 指向该 inode 的目录项数，包含目录中的 `.` 和 `..` 所贡献的链接 |

分配时从 2 号开始查找空闲槽位，回收时将整项清零。每个文件的链长等于 ⌈size / 4096⌉。`fstat` 返回的 `st_blocks` 以 4096 字节的文件系统块为单位。空文件占一个 inode，不占数据块。

软链接沿用 v1 的 16 字节 inode 布局。目标长度为 1～4095 字节，恰好占用一个数据块，`size` 只计路径字节。挂载时检查链长和目标内容，拒绝长度越界或目标中含零字节的镜像。挂载不解析路径，允许目标暂时不存在，也允许存在循环链接。

#### 2.2 FAT 与块定位

| 表项值 | 含义 |
| --- | --- |
| 0 | 空闲数据块 |
| D 至 N−1 | 同一条链的下一块 |
| `0xFFFFFFFE` | 元数据块或 FAT 尾部超出卷容量的表项 |
| `0xFFFFFFFF` | 链尾（EOC） |

[块管理逻辑](kernel/fs/ifat_inode.c) 顺序扫描数据区，把空闲块暂标为链尾，清零并成功写入设备后再接入文件。写零失败时将该表项恢复为空闲。释放尾链时，保留部分的末块改为 EOC。释放全链时，首块号恢复为 0。

从首块定位逻辑块 k 需要沿链前进 k 次。每个活动 inode 缓存最近一次定位的逻辑块号与磁盘块号，访问更大的逻辑块号时可从缓存位置继续，访问更早的块时从首块重新查找。截断改变长度后缓存失效。

#### 2.3 目录项

目录紧密排列 260 字节的定长记录。每项前 4 字节为 inode 编号，后 256 字节存放以零结尾的名称。名称非空，区分大小写，同一目录内唯一，最长 [255 字节](lib/unistd.h)，禁止包含 `/` 和 `:`。

前两项固定为 `.` 和 `..`，分别指向自身和父目录。根目录的这两项都指向 1 号 inode。空目录长 520 字节。记录允许跨块，例如序号 15 的记录从字节偏移 3900 开始，前 196 字节位于第一块，后 64 字节位于第二块。

**目录的链接数等于 2 加上直接子目录数。** 非根目录的两个基础链接来自父目录中的名称和自身的 `.`，根目录则来自自身的 `.` 和 `..`。每个直接子目录的 `..` 再贡献一次链接。普通文件和软链接只增加所在目录的记录数，不改变该目录的链接数。

### 3. 挂载与一致性校验

[mount_ifat](kernel/fs/ifat_fs.c) 为卷分配临时块缓冲区，读取超级块，再用一段连续内存载入 inode 表和 FAT。只有以下检查全部通过，VFS 才会保存挂载结果。

1. **卷边界**　检查标识、版本、块大小和超级块保留区。要求 D < N，N 同时受设备块数和 `0xFFFFFFFE` 两个上限约束。元数据区和 FAT 尾部的无效项必须标为保留。
2. **inode 与块链**　检查空闲项是否清零、已分配项的类型和链接数是否合法、1 号 inode 是否为目录。按文件长度限定遍历次数，要求每个块号都在数据区内，最后一步恰好到达 EOC。两条合法链一旦相交就会共享链尾，因此记录各链尾即可发现共享块。所有链长之和还必须等于 FAT 中已分配的数据块数。
3. **目录树**　[check_ifat_dirs_nolock](kernel/fs/ifat_inode.c) 从根目录广度优先遍历，核对名称、目标 inode、`.`、`..` 和父子关系。临时哈希表检查同目录重名，父目录表防止目录被重复访问。最后逐个核对实际链接数与 `nlinks`，拒绝不可达的已分配 inode。

格式错误返回 `-E_INVAL`，内存不足返回 `-E_NO_MEM`，设备错误向上传递。挂载失败时释放已分配的资源。校验覆盖元数据与目录结构，普通文件内容没有校验和。

### 4. 文件与目录操作

[用户库](user/lib/syscall.c) 通过 [系统调用表](kernel/syscall/syscall.c) 进入内核。[sysfile.c](kernel/fs/sysfile.c) 处理用户路径和缓冲区，[文件层](kernel/fs/file.c) 管理描述符与偏移，VFS 解析路径后通过 [inode 操作表](kernel/fs/inode.h) 调用 iFAT。文件和目录的数据最终经[磁盘设备层](kernel/fs/dev_disk.c)和 [VirtIO Block 驱动](kernel/driver/virtio_disk.c)读写持久盘。

#### 4.1 路径、创建与枚举

[VFS 路径解析](kernel/fs/vfs_lookup.c) 支持四种起点。相对路径从当前工作目录开始，`/` 从启动根开始，`:/` 从当前卷的根目录开始，`disk:/` 显式指定设备。路径上限为 4095 字节。中间分量和以斜杠结尾的目标必须是目录。[get_root](kernel/fs/fs.h) 通过输出参数交回根 inode，返回值保留 [get_ifat_root](kernel/fs/ifat_fs.c) 遇到的具体错误，例如 `-E_NO_MEM` 或 `-E_MAX_OPEN`。

[copy_path](kernel/fs/sysfile.c) 按页复制用户路径，最多读取 4096 字节，包含结尾的 `\0`。若这 4096 字节均可读但没有终止符，返回 `-E_TOO_BIG`（−12）。若找到终止符前就遇到不可读的用户页，返回 `-E_INVAL`（−3）。路径已在本页结束时，无需下一页可读。

[打开文件](kernel/fs/vfs_file.c) 时，只有指定 `O_CREATE` 且末级名称缺失才创建普通文件。iFAT 在卷锁内复查名称，分配 inode 并向目录末尾追加记录。创建失败时恢复原目录长度并归还新增资源。指定 `O_CREATE` 和 `O_EXCL` 时，已有同名项返回 `-E_EXISTS`。

`sys_get_dir_entry` 使用调用者保存的 [dirent.offset](lib/dirent.h) 作为下一项的序号。从 0 开始，每成功读取一项加一，到末尾返回 `-E_NOENT`。删除可能改变目录项顺序。

创建和删除目录时，VFS 只解析到父目录。末级名称和末尾斜杠的处理见[第 4.6 节](#46-多级目录管理)。

#### 4.2 读写、定位与截断

| 操作 | 行为 |
| --- | --- |
| 读取 | 对可写的用户缓冲区，最多读到文件尾，起始偏移已达或超过文件尾时返回 0 |
| 普通写入 | 整块数据直接写入，局部覆盖对已有块执行读改写。跨过文件尾时按实际写入量更新长度 |
| 定位 | `SEEK_SET`、`SEEK_CUR` 和 `SEEK_END` 分别以文件头、当前偏移和文件尾为基准。成功返回 0，失败保留原偏移。单独定位不分配数据块 |
| 越过文件尾写入 | 清零旧文件末块的未用部分，分配并清零间隔内的块。若首个用户字节写入前失败，释放新增块并保留原长度 |
| 截断 | 以可写方式打开并指定 `O_TRUNC` 时，文件长度归零。对已打开的可写普通文件，可用 [sys_ftruncate](user/lib/syscall.h) 按字节设置长度。缩短时清零保留块的尾部并释放尾链，扩展时补零。调整长度不会改动已有描述符的偏移 |

[`do_read` 和 `do_write`](kernel/fs/sysfile.c) 使用一页内核缓冲区分段传输。零长度请求直接返回 0。非空缓冲区的请求长度超过 `INT32_MAX` 时返回 `-E_TOO_BIG`。中途出错时，系统调用优先返回已传输的字节数。没有传输数据时返回相应错误。数据块或磁盘 inode 槽位耗尽时的错误码均为 [`-E_NO_SPACE`](lib/errno.h)。

**读取前先确认用户缓冲区可写。** 每段开始时，`prepare_user_output` 在地址空间锁内逐页检查写权限，按需补页，算出从目标地址起连续可写的字节数。`do_read` 随后释放锁，再调用 [read_file](kernel/fs/file.c)，避免等待输入时占用地址空间锁。

- 首字节无法写入时返回 `-E_INVAL`，文件偏移保持不变，标准输入和管道中的数据也不会被取走。
- 跨页时若只有前缀可写，内核最多读取这部分，返回实际传输量。普通文件的偏移只增加实际读出的字节数。
- [管道](kernel/fs/pipe.c) 每次系统调用只读一批，最多 512 字节。读到可用数据后立即返回，避免为了填满缓冲区再次阻塞。

对于有效缓冲区和非零长度请求，直接读写只读目录描述符均返回 `-E_IS_DIR`。写入只读普通文件、已关闭或无效的描述符返回 `-E_INVAL`。以只读方式指定 `O_TRUNC` 时，VFS 在查找路径前返回 `-E_INVAL`。

#### 4.3 追加与并发写入

**每次追加都从当时的文件尾开始。同一 inode 上的写入和截断互斥，互斥范围覆盖一次 `write` 的全部分段。** 例如向空文件追加 `A`，再定位到 0 并追加 `B`，最终内容为 `AB`。两个独立打开的追加描述符按相同顺序写入也得到 `AB`。

同一卷中，[active_inodes](kernel/fs/ifat.h) 按编号保存活动 inode。多次打开同一文件时，各描述符引用同一个内存 inode，共享文件长度、块定位缓存和写锁。

1. [open_file](kernel/fs/file.c) 将 `O_APPEND` 保存到 [file.append](kernel/fs/file.h)，并把初始偏移设为文件尾。`seek` 可以调整后续读取的位置，追加标志保持不变。
2. [do_write](kernel/fs/sysfile.c) 在分段循环前调用 `acquire_file_write`。它先在文件表锁内增加描述符引用，再释放文件表锁，随后获取 [inode.write_sem](kernel/fs/inode.h)。[truncate_inode](kernel/fs/inode.h) 使用同一把锁。
3. 每段写入通过 [iobuf.append](kernel/fs/iobuf.h) 传递追加标志。标志生效时，[io_ifat_inode_nolock](kernel/fs/ifat_inode.c) 在卷锁内读取当前文件长度，以此为写入起点。实际写入数据后，文件层将描述符偏移设为本段结束位置。
4. 所有分段结束或中途失败时，`release_file_write` 释放 inode 写锁和描述符引用。即使另一进程关闭了共享描述符，正在写入的槽位也会保留到最后一个引用释放。

卷锁保护 inode 表、FAT、活动 inode 和临时块缓冲区。分段之间可以释放卷锁，同一 inode 的写锁仍由当前写入持有。这个约束防止写入交错，读取者仍可能观察到已完成的部分。空间不足或用户缓冲区出错时也可能出现短写。

[Shell](user/sh.c) 处理 `>`、`>>`、`2>` 和 `2>>` 时都指定 `O_WRONLY | O_CREATE | O_APPEND`。覆盖写法 `>` 和 `2>` 额外指定 `O_TRUNC`，在打开时截断一次。即使程序随后执行 `seek`，下一次写入仍会追加。

启动时，若继承的标准输出或标准错误指向可写普通文件，Shell 会调用 [sys_set_append](user/lib/syscall.h) 开启追加。系统调用 [SYS_SET_APPEND](lib/unistd.h)（113）由 [set_file_append](kernel/fs/file.c) 在 inode 写锁内切换该描述符的追加标志，保留当前偏移和已有副本的状态。随后 `fork` 和 `2>&1` 都会复制追加标志。即使启动方没有设置 `O_APPEND`，管道各段写入同一份错误日志时也不会相互覆盖。

#### 4.4 描述符复制与删除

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

#### 4.5 硬链接与软链接

| 命令 | [用户接口](user/lib/syscall.h) | 目录项与数据 |
| --- | --- | --- |
| [ln hello alias](user/ln.c) | `sys_link` | 为 `hello` 的 inode 增加一个名称 `alias`。两者共享文件内容、长度和链接数 |
| [ln -s alias hi](user/ln.c) | `sys_symlink` | 创建独立的软链接 `hi`，保存路径 `alias`。目标的链接数不变 |
| [readlink hi](user/readlink.c) | `sys_readlink` | 读取目标文本 `alias`。缓冲区不足时只复制能容纳的前缀，返回实际字节数，不追加 `\0` |

命令行工具 [readlink](user/readlink.c) 在目标文本后追加换行，再写入标准输出。若 `sys_write` 只写出一部分，工具从剩余字节继续写。写入返回负值时原样返回错误，返回 0 时以 `-E_UNSPECIFIED` 退出，避免无限重试。

**硬链接**　[link_vfs_file](kernel/fs/vfs_file.c) 要求源 inode 与新名称的父目录属于同一个文件系统，跨卷返回 `-E_XDEV`。若源路径末级是软链接，硬链接指向软链接本身。[ifat_link](kernel/fs/ifat_inode.c) 在卷锁内检查源仍有名称，拒绝目录、重名和链接数溢出，分别返回 `-E_IS_DIR`、`-E_EXISTS` 和 `-E_MAX_LINKS`。目录项追加成功后才递增 `nlinks`。新增名称可能使目录扩展，但无需复制源文件或分配新 inode。

**软链接**　[ifat_symlink](kernel/fs/ifat_inode.c) 先分配 inode，写完目标路径后再追加目录项。任何一步失败都会回收本次新分配的块和 inode。[路径解析器](kernel/fs/vfs_lookup.c) 将目标和剩余路径拼接。相对目标从链接所在目录继续查找，带根目录或设备前缀的目标按对应起点解析。一次路径查找最多展开 10 个软链接，超过时返回 `-E_LOOP`。拼接结果超过 4095 字节时返回 `-E_TOO_BIG`。

通常 `open` 和 `exec` 跟随软链接。`O_CREATE` 可以通过悬空链接创建目标文件，配合 `O_EXCL` 时遇到已有链接返回 `-E_EXISTS`。`O_RDONLY | O_NOFOLLOW` 可打开末级软链接本身，读取其内容和属性。中间分量仍会展开，末尾的 `/` 要求解析到目录。[ls -l](user/ls.c) 利用该规则显示 `hi -> alias`，也能列出悬空或循环链接。

#### 4.6 多级目录管理

| Shell 命令 | [用户接口](user/lib/syscall.h) | [系统调用号](lib/unistd.h) | VFS 入口 |
| --- | --- | --- | --- |
| [mkdir](user/mkdir.c) | `sys_mkdir` | `SYS_MKDIR`（126） | [make_vfs_dir](kernel/fs/vfs_file.c) |
| [cd](user/sh.c) | `sys_chdir` | `SYS_CHDIR`（120） | [change_dir](kernel/fs/vfs_path.c) |
| [pwd](user/pwd.c) | `sys_getcwd` | `SYS_GETCWD`（121） | [get_curr_dir_path](kernel/fs/vfs_path.c) |
| [rmdir](user/rmdir.c) | `sys_rmdir` | `SYS_RMDIR`（127） | [remove_vfs_dir](kernel/fs/vfs_file.c) |

`mkdir`、`chdir`、`rmdir` 和 `unlink` 共用 [do_path](kernel/fs/sysfile.c)。它在地址空间锁内将用户路径复制到一页内核内存，释放锁后调用 VFS，返回前释放临时页。

**创建与删除的路径规则**　[lookup_dir_parent](kernel/fs/vfs_file.c) 去掉末尾斜杠，再查找父目录。中间分量可以是软链接，末级名称保留原义。若 `link` 指向目录，`mkdir link` 返回 `-E_EXISTS`，`rmdir link/` 返回 `-E_NOT_DIR`，而 `rmdir link/child` 会在目标目录中查找 `child`。根路径和末级的 `.`、`..` 均受保护，返回 `-E_INVAL`。

**创建目录**　一次 `sys_mkdir` 只创建最后一级。父目录缺失时返回 `-E_NOENT`，中间分量是普通文件时返回 `-E_NOT_DIR`。要逐级创建，可以按[示例](#多级目录)给 `mkdir` 传入多个路径。

[ifat_mkdir](kernel/fs/ifat_inode.c) 在卷锁内查重，分配链接数为 2 的目录 inode。它与软链接共用 `init_ifat_entry_nolock`，先写入新目录的 `.` 和 `..`，再向父目录追加名称。追加成功后才增加父目录的链接数。若跨块追加失败，先恢复父目录原长度并释放新增块，再回收新目录的块链和 inode 槽位。

**切换和查询工作目录**　[change_dir](kernel/fs/vfs_path.c) 跟随软链接找到目标，`set_curr_dir` 确认类型为目录并取得新引用后，才替换文件管理器中的 `curr_dir`。旧引用在释放文件表锁后归还，查找或切换失败时原工作目录保持不变。

独立的 `cd` 在当前 Shell 中执行，管道中的 `cd` 在子进程中执行。[run_cd](user/sh.c) 在切换目录前按原工作目录处理重定向，逐个备份要改动的标准描述符，并记录原先关闭的槽位。无论重定向或切换目录是否成功，返回前都会恢复这些描述符的原有状态。

[do_getcwd](kernel/fs/sysfile.c) 通过 VFS 写入设备名前缀。iFAT 沿 `..` 向上查找，在父目录中按子目录 inode 编号找回名称，从后向前拼出卷内路径。因此 `pwd` 显示实际目录路径。含设备名前缀的路径超过 4095 字节时返回 `-E_TOO_BIG`。若路径在上限内，但有效的非空缓冲区放不下完整路径及结尾的 `\0`，则返回 `-E_NO_MEM`。

**删除空目录**　[ifat_rmdir](kernel/fs/ifat_inode.c) 在卷锁内查找末级名称并检查类型。目录记录紧密排列，长度超过 520 字节就表示还有其他项，返回 `-E_NOT_EMPTY`。空目录的链接数应为 2，父目录的链接数至少为 3。若空目录仍在活动 inode 表中，例如某个进程正在使用该工作目录、持有打开的目录描述符或通过它查找路径，删除会返回 `-E_BUSY`。

通过检查后，`del_ifat_dir_entry_nolock` 按[第 4.4 节](#44-描述符复制与删除)的规则移除父目录中的名称。只有写入和截断成功后，才将父目录的链接数减一并释放子目录的块链和 inode。整个过程沿用 iFAT v1 磁盘格式。

#### 4.7 复制与重命名

[cp](user/cp.c) 和 [mv](user/mv.c) 共用[目标路径处理逻辑](user/lib/file.c)。目标是目录时，命令将源的末级名称拼到该目录下。批量操作会先排除无效源并检查其余源是否重名。通过检查后逐项处理，后续某一项失败不会撤销此前已完成的操作。

**复制普通文件**　`cp` 先用 `O_CREATE | O_EXCL` 区分新建和已有的目标，再用 `sys_fstat` 核对源和目标。如果两个路径经硬链接或软链接指向同一文件，命令会在写入前返回 `-E_INVAL`。长度不同时，`cp` 在复制前调用 [sys_ftruncate](user/lib/syscall.c) 调整目标长度。[扩展块链](kernel/fs/ifat_inode.c)时若空间不足，iFAT 归还新增块，已有目标的原长度和内容保留。实际写入开始后发生的错误可能留下部分更新。

**清理失败的复制**　只有本次新建的目标需要清理。`cp` 在关闭目标描述符前调用 `sys_unlink_if_same`。[文件层](kernel/fs/file.c) 保持该描述符的引用，[ifat_unlink](kernel/fs/ifat_inode.c) 在同一次卷锁保护下核对目录项指向的活动 inode 并删除名称。若另一个进程已用新文件替换目标，内核返回 `-E_NOENT`，保留替换后的文件。普通 `rm` 仍使用 `sys_unlink`。

**同卷重命名**　`mv` 通过 [sys_rename](user/lib/syscall.h) 调用 [rename_vfs_file](kernel/fs/vfs_file.c)。VFS 分别查找新旧父目录，跨卷返回 `-E_XDEV`。`mv` 会跟随指向目录的目标软链接。单个普通文件可以替换末级的悬空或循环软链接，父目录中的链接仍须能正常解析。

[ifat_rename](kernel/fs/ifat_inode.c) 在卷锁内查找新旧名称、修改目录项并处理失败回滚。

- 新旧名称指向同一 inode 时直接成功。同一目录内改为未占用的名称时复用原槽位，卷已满也无需分配新块。
- 普通文件或软链接可以替换另一个非目录项。成功后，被替换 inode 的链接数减一，旧描述符仍能访问原内容。内核在释放卷锁后归还被替换 inode 的引用。
- 移动目录时不能覆盖已有目录，也不能移入自身或后代。跨目录移动会更新 `..` 和两个父目录的链接数。若删除旧名称失败，内核尝试恢复原父目录关系和目标目录项。恢复失败时发出警告并返回 `-E_UNSPECIFIED`。

### 5. 同步、卸载与实现边界

**对单个文件调用 `sys_fsync` 会同步整个 iFAT 卷。** 文件数据和目录记录直接写入设备，inode 表与 FAT 驻留内存。[sync_ifat](kernel/fs/ifat_fs.c) 在卷锁内写回两张表，再经 [IOCTL_FLUSH](kernel/fs/dev_disk.c) 发出 [VIRTIO_BLK_T_FLUSH](kernel/driver/virtio_disk.c) 请求。只有写回和刷盘都完成才返回成功。默认卷每次写回 5 个元数据块，共 20 KiB。整表同步省去了脏块跟踪，代价是写回量随卷容量增长。

**交互式 Shell**　在显示下一个提示符前，[sh](user/sh.c) 会对启动卷根目录 `/` 调用 `sys_fsync`。同一输入行中用分号分隔的命令和管道全部结束后，Shell 只同步一次。即使解析失败，诊断也可能已写入重定向的标准错误文件，因此仍要同步。空行和非交互脚本不触发这次逐行同步。若看到 `sh: cannot sync /`，本次同步失败，后续非空交互行结束时会再次尝试。

**最后一个名称已删除、文件仍打开时，内存和磁盘需要保留不同的状态。** 旧描述符仍要读写原块链，但[挂载校验](#3-挂载与一致性校验)会拒绝链接数为 0 的已分配 inode，也会拒绝没有 inode 引用的已分配块。

1. `sync_ifat` 扫描 inode 表。若所有已分配项都有链接，直接写回原表，无需额外分配。
2. 首次遇到已分配且 `nlinks == 0` 的项时，复制整张 inode 表和 FAT。对每个这样的 inode，只在副本中用 [free_ifat_blocks_nolock](kernel/fs/ifat_inode.c) 释放块链并清零 inode，原表和旧描述符保持可用。
3. 默认卷的副本需要 5 个连续物理页。分配失败时释放卷锁并返回 `-E_NO_MEM`。写回结束后，无论成功与否都释放副本和卷锁，设备错误原样返回。

**正常退出**　用户进程全部退出后，[init_main](kernel/proc/proc.c) 解除启动根引用并释放文件管理器。[VFS](kernel/fs/vfs_dev.c) 先同步再卸载。同步失败时保留挂载并返回同步错误。仍有活动 inode 或无法取得卷锁时，卸载返回 `-E_BUSY`。只有成功卸载才释放卷资源并清除挂载记录。

**卸载失败**　内核打印 `unmount_vfs_devs returned` 和错误码，随后通过 `cleanup_vfs` 对仍挂载的卷再尝试一次同步。即使重试成功，内核也保留原错误。成功和失败两条路径都会打印 `Bye Bye!`，判断卸载成功应检查 `all file systems unmounted.`。

- **持久性**　同步成功后，用同一持久盘重启 QEMU 可读回修改。iFAT v1 没有日志、掉电恢复或自动修复机制。若在数据、目录项和元数据尚未全部写回时中断，可能丢失修改，甚至无法通过下次挂载校验。
- **容量与访问成本**　普通文件、子目录和软链接共用 254 个可分配槽位，可能先于数据块耗尽。目录查找按记录顺序逐项比较名称，随机定位的开销取决于沿链经过的块数。越过文件尾写入会实际分配中间块。
- **接口范围**　镜像工具仅向根目录导入普通文件。运行时可以逐级创建目录、切换工作目录、移动目录和删除空目录。标准输入输出设备与[匿名管道](kernel/fs/pipe.c)通过 VFS 访问，不占 iFAT 的 inode 槽位。

### 6. 回归验证

在仓库根目录执行 `make test` 可运行全部自动化用例。只验证 iFAT 和 Shell 时，可按[第 6.6 节](#66-自动化回归)选择用例。定制镜像、终端按键回显和 GDB 检查需单独执行。

- [第 6.10 节](#610-跨重启持久化与刷盘)说明如何分别验证提示符前同步、卸载写回和 VirtIO FLUSH 错误处理。
- [第 6.9 节](#69-标准错误与重定向)列出已纳入 `sh` 的 42 条 stderr 检查，并保留 `64e7063` 的专项验证记录。
- [第 6.8 节](#68-常用命令与追加重定向)记录 `25b6abf` 的常用命令和失败清理检查。
- [第 6.7 节](#67-同步与-shell-专项验收)记录 `c025978` 的同步和脚本检查。

[第 6.5 节](#65-多级目录回归)记录多级目录的验证结果和复现方法。[第 6.4 节](#64-程序加载与文件操作回归)保留 `75de5c1` 的回归结果。第 6.1、6.2 节以 `4a901a0` 为基线，包含后续的追加写入、跨页互斥和目录写入错误码修正。初版测试环境为 RV64、GCC 14.2、QEMU 10.2.1 和 GDB 17.1。构建与运行均在独立副本中完成。

#### 6.1 仓库内的用户程序

**11 个核心用例全部通过。** 每个用例独立构建镜像并启动 QEMU。除程序自身的通过标记外，还核对了内核的 `all file systems unmounted.` 和 `init check memory pass.`。

| 用例 | 验证内容 |
| --- | --- |
| [hello](user/hello.c)、[exit](user/exit.c)、[badarg](user/badarg.c)、[forktest](user/forktest.c) | 从文件系统加载用户程序、进程退出与回收、无效参数和进程创建 |
| [filetest](user/filetest.c)、[dirtest](user/dirtest.c) | 独占创建、属性、同步、重开、文件尾、路径解析、目录枚举和目录读取错误 |
| [seektest](user/seektest.c)、[trunctest](user/trunctest.c) | 跨块覆盖、越界定位、间隔补零、截断后已有描述符的偏移与数据 |
| [duptest](user/duptest.c)、[unlinktest](user/unlinktest.c) | 权限和偏移复制、槽位复用、删除后的访问及同名重建 |
| [fulltest](user/fulltest.c) | 空间耗尽、短写、失败时保留偏移、归还未使用的新块 |

单独验证文件读写可执行 `make test TEST=filetest`，在 `.cache/test/filetest.log` 中查看 `filetest pass.` 和上述两条内核输出。手动复现时执行 `make build-filetest`，再执行 `make qemu` 或 `make debug`。`build-*` 会清理编译产物并改写 `.vscode/launch.json` 中的用户程序路径。

#### 6.2 专项验证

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

#### 6.3 链接与 Shell 回归

- [linktest](user/linktest.c) 检查共享内容、链接数变化、删除后仍可访问的打开文件以及目录和重名错误。[symlinktest](user/symlinktest.c) 检查目标读取、悬空与循环链接、多级解析和并发创建删除。两者独立启动和在同一 Shell 内执行都通过。
- 在临时镜像中用 GDB 注入写入失败，检查硬链接和软链接跨块目录项的回滚。重新挂载后，原有名称仍可使用，失败的名称不可见，inode 表、FAT 和空闲内存均通过核对。
- [faultread](user/faultread.c)、[faultreadkernel](user/faultreadkernel.c) 和 [testbss](user/testbss.c) 分别在 `0x0`、`0xFAC00000` 和 `0x602008` 触发用户态访存异常。[异常处理器](kernel/trap/trap.c) 终止故障进程。同一个 Shell 随后成功运行 `hello`，退出后通过卸载和内存回收检查。

#### 6.4 程序加载与文件操作回归

在 `75de5c1` 上，全部 29 个用户程序编译成功。**25 个程序分别作为启动程序运行，全部符合预期。** 其中包括第 6.1 节的 11 个用例、两个链接用例和三个预期触发访存异常的用例。每次启动均通过内存自测和哲学家同步测试，最后打印 `all file systems unmounted.`、`init check memory pass.` 和 `Bye Bye!`。

其余四个程序 `sh`、`ls`、`ln` 和 `readlink` 在同一 Shell 镜像中验证。下表同时列出修复过程中用 GDB 单独检查的失败路径。

| 验证方式 | 观察结果 |
| --- | --- |
| Shell 脚本与重定向 | 按 [脚本示例](#链接脚本与管道) 生成 `my commands`。直接执行并重定向输出时，终端报告文件名，输出文件长度为 0。交给 `sh` 执行后看到 `hello pass.` |
| Shell 三级管道 | `readlink step \| sh \| sh` 将软链接目标 `ls hello` 交给第一个 Shell，再由第二个 Shell 运行 `hello` |
| GDB 模拟参数栈写入失败 | `do_execve` 返回 `-E_INVAL`，原地址空间、文件表和 `satp` 保持不变，空闲物理页数与 SLOB 空闲字节数均恢复到调用前的值 |
| GDB 模拟 inode 引用达到上限 | `dup_file` 和 `copy_fm` 均返回 `-E_MAX_OPEN`。已复制的引用被释放，预留槽位可再次使用 |
| GDB 检查读缓冲区边界 | 首地址不可写时，文件偏移和标准输入读位置均未改变。请求 4 字节而只有前 2 字节可写时，读取返回 2，文件偏移也只增加 2 |
| GDB 模拟 `readlink` 短写 | 将首次写入限制为 2 字节，下一次从偏移 2 继续写剩余 4 字节，终端收到完整的 `hello` 和换行 |

#### 6.5 多级目录回归

在 `af1e56c` 上，`make build-sh` 成功打包 32 个用户程序。第 6.1 节的 11 个用例及 `linktest`、`symlinktest` 在同一 Shell 中全部通过。各次启动均通过内存自测和两组哲学家同步测试，退出时确认了 `all file systems unmounted.`、`init check memory pass.` 和 `Bye Bye!`。

- **独立运行**　在仓库根目录执行 `make build-dirtest`，再执行 `make qemu`，预期看到 `dirtest pass.`。[dirtest](user/dirtest.c) 中的 `test_subdir` 检查不同层级的同名文件、硬链接、相对路径、工作目录还原和逐级删除。`test_rmdot` 检查从目录内和父目录访问时均不能删除 `.`、`..`。
- **交互运行**　执行 `make build-sh` 和 `make qemu`，按顺序运行[多级目录](#多级目录)和[链接、脚本与管道](#链接脚本与管道)的示例，再输入 `dirtest`。实测 22 条示例命令的输出符合预期，包括删除正在使用的目录和非空目录时的两条报错，随后看到 `dirtest pass.`。

下表记录 `af1e56c` 使用内存盘时的专项检查。磁盘满和设备故障使用临时镜像，单独运行 `dirtest` 不会触发这些条件。

| 检查场景 | 观察结果 |
| --- | --- |
| 工作目录与引用 | 经软链接进入子目录后，`pwd` 显示实际路径。切换到普通文件或缺失路径失败，原工作目录保持不变。管道和子 Shell 中的 `cd` 不影响父 Shell。删除作为工作目录或被打开的空目录返回 `-E_BUSY`，释放引用后可删除 |
| 并发操作 | 两个进程在同一父目录创建同名目录，只有一个成功，另一个返回 `-E_EXISTS`。并发删除同名空目录时只有一个成功，另一个返回 `-E_NOENT` |
| 名称和 inode 上限 | 255 字节的名称可创建，256 字节返回 `-E_TOO_BIG`。含 32 个程序的初始镜像还能创建 222 个目录，槽位耗尽后返回 `-E_NO_SPACE`。删除一个目录即可复用槽位，全部清理后 inode 表、FAT 和根目录与初始镜像一致 |
| 跨块创建失败 | 父目录长 3900 字节且卷内只剩一个空闲块时，新目录用掉最后一块，父目录无法扩展。创建返回 `-E_NO_SPACE`，父目录长度和链接数保持不变，归还的块可用于其他目录。清理后 inode 表和 FAT 与初始镜像逐字节一致 |
| GDB 注入删除失败 | 分别在跨块覆盖的第二次写入和随后截短父目录时模拟设备写入失败。两次均保留原名称和末项。卸载后导出内存盘，将该镜像重新链接到内核再启动，挂载校验通过，两个目录都可访问 |

#### 6.6 自动化回归

[测试脚本](tools/test.py) 每次启动都核对内存自测、两组哲学家同步测试、VirtIO 磁盘容量、FLUSH 协商结果、iFAT 挂载和启动程序。`sh`、`persist` 和 `flush` 打包全部 41 个用户程序，`unmount` 复用单程序镜像中的 `filetest`。用例选择、超时和日志说明见[自动化测试](#自动化测试)。

只复查文件系统和 Shell 时，执行 `python3 tools/test.py filetest dirtest seektest trunctest duptest unlinktest fulltest linktest symlinktest sh persist unmount flush`。这 13 个用例均包含在全量回归中。

| 用例 | 脚本核对的内容 |
| --- | --- |
| 9 个文件系统程序 | 每个程序独立启动，检查启动路径和各自的通过标记。文件操作的断言见[第 6.1 节](#61-仓库内的用户程序)，链接检查见[第 6.3 节](#63-链接与-shell-回归) |
| `sh` 第 1–25 条 | 按顺序核对[多级目录](#多级目录)和[链接、脚本与管道](#链接脚本与管道)中的 22 条命令。另用两次 `pwd` 检查返回父目录和根目录，用 `ls -l invalid-out` 确认加载失败后输出文件长度为 0 |
| `sh` 第 26–67 条 | 核对 [stderr 重定向、合流顺序和错误处理](#69-标准错误与重定向)，包括终端输出、文件内容和管道下游读到的行数 |
| `sh` 第 68 条 | 运行 `dirtest`，核对 `dirtest pass.`，随后发送 `Ctrl+C` 退出 Shell |
| [`persist`、`unmount`、`flush`](#610-跨重启持久化与刷盘) | 共启动 8 次 QEMU，分别验证跨重启读回、卸载时独立写回和两条刷盘错误路径 |
| 每次正常退出 | 核对所有用户进程结束、`all file systems unmounted.`、`init check memory pass.` 和 `Bye Bye!`。即使程序已经打印通过标记，随后发生 panic 也会判为失败 |

完整回归还单独运行三个预期触发访存异常的程序。脚本核对故障进程号、异常类型和地址。`faultread` 与 `faultreadkernel` 分别读取 `0x0` 和 `0xFAC00000`。[testbss](user/testbss.c) 在越界写之前就打印 `testbss pass.`，脚本通过 `riscv64-unknown-elf-nm` 读取本次构建的 `bigarray` 地址和大小，确认写入异常发生在数组末尾之后 4096 字节处。

**历史记录**　在 `fe0d488` 基础上扩展 stderr 检查后，全量回归通过 26/26，Shell 命令检查通过 68/68。此前 `64e7063`、`25b6abf` 和 `c025978` 的全量回归也都通过了 26/26，三个版本的 `sh` 镜像分别含 41、41 和 32 个用户程序。以 `af1e56c` 为基线的全量和单独回归分别通过 26/26 和 10/10。

#### 6.7 同步与 Shell 专项验收

以下检查在 `c025978` 的全程序镜像中完成，当时 iFAT 使用内存盘。这些检查独立于 `make test`，各次会话退出时均通过文件系统卸载和内存回收检查。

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

#### 6.8 常用命令与追加重定向

在 `25b6abf` 上，另用 QEMU 完成 37 组 Shell 交互检查和 40 组针对修复场景的检查。下表列出代表性结果。复查常用命令时可从[写入、筛选与备份](#写入筛选与备份)开始，这组示例独立于 `make test TEST=sh`。

| 检查场景 | 操作与结果 |
| --- | --- |
| 追加与脚本 | `cat f >> f` 只追加一次原内容。用 `echo "echo touch marker" > cmds` 生成脚本，执行 `sh cmds >> cmds` 后文件多出一行 `touch marker`，没有创建 `marker`。经硬链接、软链接或标准输入读取脚本时也未执行追加内容 |
| 诊断与管道 | `cat -x \| wc -l`、`grep \| wc -l`、`wc -z \| wc -l`、`help nonexistent \| wc -l` 均在终端报告错误，下游输出 `0`。`help grep \| wc -l` 输出 `2` |
| 批量操作 | 两个源文件同名时，`cp`、`mv` 保留两个源和已有目标。`cp missing/ hello dst` 报告缺失的源，随后复制的 `dst/hello` 可正常执行 |
| 移动与链接 | `mv` 可以用普通文件替换末级循环软链接，目标链接指向目录时仍将文件移入该目录。移动非空目录后，子目录中的 `pwd` 显示新路径 |
| 空间耗尽 | 写满卷后，复制到较小的已有文件时扩展失败，原内容保留。复制到新名称时清理了本次创建的空文件。释放空间后，复制的 `hello` 可以运行 |

**GDB 单独验证清理时机**　在 `cp` 独占创建目标后，让 `truncate_file` 返回 `-E_NO_SPACE`。未替换目标时，新建文件被清理。另一次在 `unlink_file_if_same` 入口暂停，调用 `rename_vfs_file` 将另一个文件移到目标路径，再恢复执行。`cp` 仍报告原来的空间不足错误，替换后的文件及其内容保留。随后 `filetest`、`dirtest`、文件系统卸载和内存回收检查均通过。

#### 6.9 标准错误与重定向

**自动化回归**　执行 `make test TEST=sh` 即可运行下表中的 **42 条检查**，本次全部通过。序号对应 [tools/test.py](tools/test.py) 中 `SHELL` 的输入顺序，每行输入计一条，包含准备数据和读回文件的命令。手动复查可参考[标准错误与重定向](#标准错误与重定向)。

| 命令序号 | 检查场景 | 核对内容 |
| --- | --- | --- |
| 26–35 | 分流、覆盖与追加 | 执行 `cat missing data >out 2>err` 后，终端没有输出，`out` 只有 `ok`，`err` 只有诊断。`2>>` 保留旧诊断，`1>&2` 将正常输出送到错误文件。`cat -x` 的用法也写入标准错误 |
| 36–43 | 合流顺序与管道 | `>log 2>&1` 将诊断和 `ok` 依次写入文件，`2>&1 >log` 让诊断留在终端。将 `cat missing data` 接到 `wc -l` 时，默认只传递 `ok`（1 行），`2>&1` 传递两路输出（2 行），`2>&1 >pipe-out` 只传递诊断（1 行） |
| 44–50 | 解析错误 | `echo hi 2> 2>log` 报告 `sh: missing redirection path`。缺少目标、重复重定向和无效的 `2>&3` 都不会截断已有文件。带引号的 `"2"` 仍可作为文件名 |
| 51–59 | 打开文件失败 | `cat >out 2>err <missing` 保留 `out`，诊断写入 `err`。把 `2>err` 移到 `<missing` 之后，诊断留在终端，`err` 保留原内容。另检查错误文件所在目录缺失时的报错 |
| 60–67 | 描述符恢复与继承 | `cd` 失败后，后续命令的正常输出和诊断都恢复到终端。找不到可执行文件时，Shell 将诊断写入指定文件。从管道读取命令的子 Shell 也会将标准错误传给子命令 |

[run_shell](tools/test.py) 先核对命令回显，再对去掉提示符的输出做完整匹配。预期静默时，多出一个空行也判为失败。重定向后另发命令读回文件，避免把提前显示在终端的诊断误当成文件内容。

**单独验证测试脚本**　用扩展后的脚本检查尚未实现 stderr 的 `64fb2b3`，第 27 条命令触发了预期中的失败，终端出现 `sh: duplicate redirection`。另在内存中回放通过的串口日志，每次替换一条命令的输出，脚本识别了 **14/14** 组错误，包括多余空行、诊断丢失和合流顺序颠倒。这些验证不计入 `make test`。

**历史专项验证**　在 `64e7063` 上，另用 QEMU 验证 Shell 命令和终端交互，分别通过 **62/62** 和 **22/22** 条检查。终端按键回显仍需单独验证。运行 `sh 2>err`，输入一条 `echo` 命令并用退格改正末字母，终端显示更正后的结果。退出子 Shell 后，`wc -c err` 输出 `0 err`。

**GDB 专项检查**　在内核 [do_execve](kernel/proc/proc.c) 入口模拟启动方传给 `sh` 的描述符状态。以下检查均通过，各次退出均核对了文件系统卸载和内存回收。

| 启动条件 | 操作与实测结果 |
| --- | --- |
| 关闭描述符 2 | 用两行脚本分别执行 `sh script` 和 `sh <script`，两次都依次打印 `first`、`second` |
| 关闭描述符 2，从管道读取命令 | `cd sub 2>err; pwd` 能切换到已有的 `sub` 目录。执行 `cd missing >o 2>e; echo next` 时，`e` 只有 `cd` 的诊断，`next` 仍显示在终端 |
| 清除标准输出的追加标志 | `infile` 含一行 `ok`。脚本执行 `cat missing infile 2>&1` 后，输出文件中依次保留完整诊断和 `ok`。执行 `cd wrong 2>&1; echo after` 也能保留两行 |
| 清除标准错误的追加标志 | 脚本执行 `cat aa \| cat bb` 时，两个文件都不存在。错误日志完整保留两条诊断，先后顺序随调度变化 |

另用 GDB 检查 [set_file_append](kernel/fs/file.c)。切换追加标志后，当前偏移仍为 1，先前创建的描述符副本仍开启追加。对管道、终端、只读和已关闭的描述符设置追加标志均返回 `-E_INVAL`。

#### 6.10 跨重启持久化与刷盘

执行 `python3 tools/test.py persist unmount flush`，可在 `.cache/test/` 下分别查看 `persist.log`、`unmount.log` 和 `flush.log`。每个用例只构建一次，每次启动都运行新的 QEMU 进程。日志中的阶段标题标明本轮要检查的行为。

**`persist` 检查提示符前同步。** 四次启动共执行 20 行命令。第 2、3 次在收到提示符后直接停止 QEMU，跳过退出时的整卷同步，避免卸载写回掩盖问题。

| 启动次序 | 操作和预期结果 |
| --- | --- |
| 1 | 创建 `saved/data`、硬链接 `hard` 和相对软链接 `saved/soft`，把 `hello` 复制为 `saved/app`，正常卸载 |
| 2 | 三个路径都能读到 `first`，普通文件的链接数为 2，`saved/app` 能运行。在同一行通过 `hard` 追加 `second`、把 `saved/data` 改名为 `saved/moved` 并删除 `hard` |
| 3 | `saved/moved` 有两行内容，共 13 字节，链接数为 1。旧名和 `hard` 都已消失，软链接仍保存 `data` 但目标已不存在。将 `keep` 写入 `err`，运行 `sh 2>>err`，在内层 Shell 输入 `echo hi 2>&3` 触发解析错误 |
| 4 | `cat err` 依次打印 `keep` 和 `sh: invalid output descriptor`，随后正常卸载 |

**`unmount` 单独检查卸载写回。** [filetest](user/filetest.c) 创建并写入 `filetest.tmp`，调用 `sys_fsync` 后又删除它，退出前没有再次同步。脚本直接以 `filetest` 为启动程序，避开 Shell 的逐行同步。第二次启动必须成功挂载同一卷，并通过程序开头检查文件不存在的断言。两轮都要打印 `filetest pass.` 并正常卸载。

**`flush` 检查实际的刷盘请求和错误传递。** 启动日志中的 `flush enabled.` 只表明协商成功。同一宿主机上的两次 QEMU 启动可能共享文件页缓存，单靠重启读回无法确认驱动发出了 FLUSH。[测试脚本](tools/test.py) 通过 QEMU `blkdebug` 在每次启动的首个 `flush_to_disk` 事件上注入一次 `EIO`，只匹配 `flush` 请求。

| 注入时机 | 预期结果 |
| --- | --- |
| Shell 写入后 | `echo first >retry` 后出现 `sh: cannot sync /, error -1`。下一条命令追加 `second` 时同步恢复，`cat retry` 读到两行，退出时正常卸载 |
| 卸载时 | 第二次启动后直接按 `Ctrl+C`，让卸载发出首个 FLUSH。内核打印 `unmount_vfs_devs returned -1` 并退出 `init`，不能出现卸载成功或内存检查通过的标记 |

**额外验证**　在临时副本中跳过卸载同步，`unmount` 第 2 次挂载失败，`flush` 也检出了错误的卸载成功标记。让驱动跳过 FLUSH 并直接返回成功，`flush` 第 1 次启动时缺少预期的 Shell 报错。换回解析失败时不触发同步的 Shell，`persist` 第 4 次启动只读到 `keep`。这些反例独立于日常回归。以上验证覆盖 QEMU 进程重启和设备报错，未模拟宿主机突然断电。

### 7. 设计来源与取舍

- **参考实现**　借鉴 [File-System 的 grow_inode](https://github.com/Flamel-NW/File-System/blob/752ca72ac84777ff2e245d1f94ac4f4b3aa7a201/starter-code/inode.c#L69) 用首块和后继数组组织文件的思路、[FAT 规范第 4.3 节](https://www.scs.stanford.edu/~zyedidia/docs/_other/fat.pdf#page=20) 用零值识别空闲项的约定，以及 [xv6 的 ialloc](https://github.com/mit-pdos/xv6-riscv/blob/riscv/kernel/fs.c#L201) 通过类型字段识别空闲 inode 的方法。
- **适配改写**　参考 RISC-V uCore Lab8 的 [sfs_do_mount](https://github.com/Liurunda/riscv64-ucore/blob/lab8/lab8/kern/fs/sfs/sfs_fs.c#L149) 和 [load_icode_read](https://github.com/Liurunda/riscv64-ucore/blob/lab8/lab8/kern/process/proc.c#L570)，用 Garret-OS 的设备、VFS 和内核文件接口完成挂载与 ELF 加载。启动验收沿用 [Lab8 hello](https://github.com/Liurunda/riscv64-ucore/blob/lab8/lab8/user/hello.c) 的通过标记。
- **额外设计**　iFAT v1 自行定义磁盘布局、保留值和定长目录项，镜像与 FAT32、uCore SFS 均不兼容。固定大小的 inode 表简化了分配和挂载校验。卷锁保护共享元数据，独立的 inode 写锁使一次系统调用中的多段写入保持连续。

多级目录沿用 [uCore Lab8 的 vfs_chdir](https://github.com/Liurunda/riscv64-ucore/blob/lab8/lab8/kern/fs/vfs/vfspath.c#L91) 先查找路径再切换工作目录的思路。创建流程参考 [xv6 的 create](https://github.com/mit-pdos/xv6-riscv/blob/f5b93ef12f7159f74f80f94729ee4faabe42c360/kernel/sysfile.c#L246)，按 iFAT 的规则将 `.` 计入链接数。目录测试改写自 xv6 的 [subdir](https://github.com/mit-pdos/xv6-riscv/blob/f5b93ef12f7159f74f80f94729ee4faabe42c360/user/usertests.c#L1523) 和 [rmdot](https://github.com/mit-pdos/xv6-riscv/blob/f5b93ef12f7159f74f80f94729ee4faabe42c360/user/usertests.c#L1828)，分别使用 `sys_unlink` 删除文件名、`sys_rmdir` 删除空目录，并检查 Garret-OS 的具体错误码。

[VirtIO Block 驱动](kernel/driver/virtio_disk.c) 参考 [VirtIO 1.2 第 4.2、5.2 节](https://docs.oasis-open.org/virtio/virtio/v1.2/virtio-v1.2.html) 的 MMIO 接口和块请求格式，沿用 [xv6 的 virtio_disk_rw](https://github.com/mit-pdos/xv6-riscv/blob/riscv/kernel/virtio_disk.c) 组织描述符链的思路。针对 Garret-OS 的内存布局和启动顺序，驱动单独映射寄存器页，串行提交并轮询请求。整卷同步和卸载都通过设备接口等待 FLUSH 完成。

自动化测试参考 [uCore Lab8 的 grade.sh](https://github.com/Liurunda/riscv64-ucore/blob/lab8/lab8/tools/grade.sh) 逐个启动 QEMU、设置超时和匹配输出的思路，按 Garret-OS 的启动日志、用户程序和异常信息改写判定条件。临时目录构建、逐条核对 Shell 交互、同一卷跨重启验证和 FLUSH 故障注入是本项目的额外设计。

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
