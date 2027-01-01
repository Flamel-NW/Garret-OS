"""在临时副本中构建 Garret-OS，逐个启动 QEMU 并检查串口输出。"""

import argparse
import os
from pathlib import Path
import re
import select
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory
import time


ROOT = Path(__file__).resolve().parents[1]
LOG_DIR = ROOT / ".cache" / "test"
CASES = (
    "hello", "exit", "badarg", "forktest", "forktree", "yield", "spin", "waitkill",
    "sleep", "sleepkill", "priority", "matrix", "divzero", "faultread",
    "faultreadkernel", "testbss", "filetest", "dirtest", "seektest", "trunctest",
    "duptest", "unlinktest", "fulltest", "linktest", "symlinktest", "sh", "persist",
    "unmount", "flush",
)

# 对照 RISC-V uCore Lab8 tools/grade.sh 的 default_check，使用本项目的自测标记。
BOOT = (
    "pmm test succeed!", "test_page() succeed!", "test_swap() succeed!",
    "test_vma_struct() succeed!", "test_page_fault() succeed!", "test_vmm succeed!",
    "test_phi succeed!", "iFAT mounted on disk.",
)
SHUTDOWN = (
    "all user-mode processes have quit.", "all file systems unmounted.",
    "init check memory pass.", "Bye Bye!",
)

# README 的 Shell 示例。匹配去掉命令回显和提示符后的完整输出，空串表示终端无输出。
HELLO = r"Hello world!\.\nI am process \d+\.\nhello pass\."
CAT_MISSING = "cat: cannot open missing, error -16"
REDIRECT_MISSING = "sh: cannot redirect missing, error -16"
SHELL = (
    ("mkdir work work/src", ""),
    ("cd work/src", ""),
    ("pwd", "disk:/work/src"),
    ("ls -al", r"d +2 +1 +520 \.\nd +3 +1 +780 \.\."),
    ("hello", HELLO),
    ("rmdir /work/src", "rmdir: cannot remove /work/src, error -15"),
    ("cd ..", ""),
    ("pwd", "disk:/work"),
    ("cd", ""),
    ("pwd", "disk:/"),
    ("rmdir work", "rmdir: cannot remove work, error -24"),
    ("rmdir work/src work", ""),
    ("ls -al", r"d +2 +\d+ +\d+ \.\nd +2 +\d+ +\d+ \.\.(?:\nr +1 +\d+ +\d+ \S+)+"),
    ("ln hello alias", ""),
    ("ln -s alias hi", ""),
    ("readlink hi", "alias"),
    ("ls -l hello alias hi", r"r +2 +(\d+) +(\d+) hello\nr +2 +\1 +\2 alias\nl +1 +1 +5 hi -> alias"),
    ("hi", HELLO),
    ('ls hello > "my commands"', ""),
    ('"my commands" > invalid-out', "sh: invalid executable my commands"),
    ("ls -l invalid-out", r"r +1 +0 +0 invalid-out"),
    ('sh "my commands"', HELLO),
    ('sh < "my commands"', HELLO),
    ("ls hello | sh", HELLO),
    ('ln -s "ls hello" step; readlink step | sh | sh', HELLO),

    # 分别核对终端和文件，避免把泄漏到终端的诊断误当成文件内容。
    ("echo ok >data", ""),
    ("cat missing data >out 2>err", ""),
    ("cat out", "ok"),
    ("cat err", CAT_MISSING),
    ("cat absent 2>>err", ""),
    ("cat err", f"{CAT_MISSING}\ncat: cannot open absent, error -16"),
    ("echo notice 2>err 1>&2", ""),
    ("cat err", "notice"),
    ("cat -x 2>err", ""),
    ("cat err", r"usage: cat \[--\] \[file \.\.\.\]"),

    # 先接入管道，再按顺序重定向。2>&1 复制当时的标准输出。
    ("cat missing data >log 2>&1", ""),
    ("cat log", f"{CAT_MISSING}\nok"),
    ("cat missing data 2>&1 >log", CAT_MISSING),
    ("cat log", "ok"),
    ("cat missing data | wc -l", f"{CAT_MISSING}\n1"),
    ("cat missing data 2>&1 | wc -l", "2"),
    ("cat missing data 2>&1 >pipe-out | wc -l", "1"),
    ("cat pipe-out", "ok"),

    # 解析失败时不能截断已有文件。带引号的数字仍可用作文件名。
    ("echo keep >2; echo 2 >log", ""),
    ("echo hi 2> 2>log", "sh: missing redirection path"),
    ("echo hi 2>log 2>>log", "sh: duplicate redirection"),
    ("echo hi >log 2>&3", "sh: invalid output descriptor"),
    ("cat 2 log", "keep\n2"),
    ('cat missing 2>"2"', ""),
    ("cat 2", CAT_MISSING),

    # 输入打开失败要保留 out，只有 <missing 之前的 2>err 能接收诊断。
    ("echo saved >out; echo old >err", ""),
    ("cat >out <missing 2>err", REDIRECT_MISSING),
    ("cat out err", "saved\nold"),
    ("cat >out 2>err <missing", ""),
    ("cat out", "saved"),
    ("cat err", REDIRECT_MISSING),
    ("cat 2>err >out <absent", ""),
    ("cat out err", "saved\nsh: cannot redirect absent, error -16"),
    ("echo hi 2>missing/err", "sh: cannot redirect missing/err, error -16"),

    # 内建 cd 失败后恢复两路输出，外部命令加载失败时仍使用当前的 stderr。
    ("cd missing >out 2>err", ""),
    ("echo next; cat missing", f"next\n{CAT_MISSING}"),
    ("wc -c out", "0 out"),
    ("cat err", "sh: cannot cd missing, error -16"),
    ("absent 2>err", ""),
    ("cat err", "sh: cannot execute absent, error -16"),
    ('echo "cat missing data" | sh 2>err', "ok"),
    ("cat err", CAT_MISSING),

    ("dirtest", r"dirtest pass\."),
)

# 额外设计：同一块临时 VirtIO 盘跨多次 QEMU 启动，检查提示符前同步。
# 每轮给出阶段名、是否在提示符处直接停止 QEMU、命令及其完整预期输出。
PERSIST = (
    ("创建文件并正常卸载", False, (
        ("mkdir saved", ""),
        ("echo first >saved/data", ""),
        ("ln saved/data hard", ""),
        ("ln -s data saved/soft", ""),
        ("cp hello saved/app", ""),
    )),
    ("重启读回，修改后在提示符处停止 QEMU", True, (
        ("cat saved/data hard saved/soft", "first\nfirst\nfirst"),
        ("readlink saved/soft", "data"),
        ("ls -l saved/data hard", r"r +2 +1 +6 saved/data\nr +2 +1 +6 hard"),
        ("saved/app", HELLO),
        # 合并到一行，避免下一条命令的同步掩盖本次漏写。
        ("echo second >>hard; mv saved/data saved/moved; rm hard", ""),
    )),
    ("核对追加、改名和删除，在内层 Shell 解析失败后停止 QEMU", True, (
        ("cat saved/moved", "first\nsecond"),
        ("ls -l saved/moved", r"r +1 +1 +13 saved/moved"),
        ("cat saved/data", "cat: cannot open saved/data, error -16"),
        ("cat hard", "cat: cannot open hard, error -16"),
        ("readlink saved/soft", "data"),
        ("cat saved/soft", "cat: cannot open saved/soft, error -16"),
        # 外层 Shell 还在等待子进程，此时只有内层能同步写入 err 的诊断。
        ("echo keep >err", ""),
        ("sh 2>>err", ""),
        ("echo hi 2>&3", ""),
    )),
    ("重启读回解析失败时重定向的诊断", False, (
        ("cat err", "keep\nsh: invalid output descriptor"),
    )),
)

# 额外设计：每次启动只让第一次刷盘返回 EIO，普通数据读写不受影响。
FLUSH_ERROR = """[inject-error]
event = "flush_to_disk"
iotype = "flush"
errno = "5"
once = "on"
immediately = "on"
"""


def copy_sources(build):
    # 包含本地未提交的源码，不带入旧目标文件、启动配置或调试器配置。
    for name in ("Makefile", "kernel.ld"):
        shutil.copy2(ROOT / name, build / name)
    for name in ("kernel", "lib", "user", "tools"):
        shutil.copytree(ROOT / name, build / name,
                        ignore=shutil.ignore_patterns("*.o", "*.d", "*.out", "__pycache__"))


def read_until(proc, log, marker, timeout, stage):
    # Shell 的提示符没有换行，按字节读取。持续输出也不能延长超时。
    deadline = time.monotonic() + timeout
    data = bytearray()
    while marker not in data:
        remaining = deadline - time.monotonic()
        if remaining <= 0 or not select.select([proc.stdout], [], [], remaining)[0]:
            raise RuntimeError(f"{stage} 超时（{timeout} 秒）")
        chunk = os.read(proc.stdout.fileno(), 8192)
        if not chunk:
            raise RuntimeError(f"{stage} 期间 QEMU 提前退出")
        log.write(chunk)
        data.extend(chunk.replace(b"\r", b""))
        # panic 分多次写串口，等文件位置和下一行原因都写入日志再结束。
        if b"panic at file:" in data or b"assertion failed:" in data:
            error = re.search(rb"(?:\w+ panic at file: [^\n]*\n|assertion failed: )[^\n]*\n", data)
            if error:
                raise RuntimeError(f"{stage} 期间发生 {error[0].decode(errors='replace').strip()}")
        if len(data) > 1024 * 1024:
            raise RuntimeError(f"{stage} 串口输出超过 1 MiB")
    return data.decode(errors="replace")


def run_shell(proc, log, timeout, commands):
    for i, (command, pattern) in enumerate(commands, 1):
        proc.stdin.write((command + "\n").encode())
        proc.stdin.flush()
        reply = read_until(proc, log, b"\n$ ", timeout, command)
        echo, _, output = reply.removesuffix("$ ").partition("\n")
        # 预期静默时，多出一个空行也应判为失败。
        if pattern:
            output = output.removesuffix("\n")
        if echo != command or not re.fullmatch(pattern, output):
            raise RuntimeError(f"第 {i} 条命令 {command!r} 输出不符，预期匹配 {pattern!r}，"
                               f"实际收到 {reply[:300]!r}")


def require_lines(output, expected):
    lines = set(output.splitlines())
    for line in expected:
        if line not in lines:
            raise RuntimeError(f"缺少输出 {line!r}")


def check_boot(name, output, build):
    require_lines(output, BOOT)
    sectors = (build / "disk.img").stat().st_size // 512
    require_lines(output, [f"VirtIO disk: {sectors} sectors, flush enabled."])
    for group in ("sem", "cond"):
        require_lines(output, (f"No.{i} g_phi_{group} quit" for i in range(5)))
    match = re.search(rf'^kernel_execve: pid = (\d+), path = "{name}"$', output, re.MULTILINE)
    if not match:
        raise RuntimeError(f"未启动指定程序 {name}")
    return match[1]


def check_program(name, pid, output, build):
    # testbss 在越界写之前就打印 pass，必须再核对内核报告的异常类型和地址。
    faults = {"faultread": ("D", 0), "faultreadkernel": ("D", 0xFAC00000)}
    if name == "testbss":
        require_lines(output, ["Making sure bss works right...",
                               "Yes, good.  Now doing a wild write off the end...", "testbss pass."])
        symbols = subprocess.check_output(
            ["riscv64-unknown-elf-nm", "-P", "-S", "user/testbss.out"], cwd=build, text=True)
        array = re.search(r"^bigarray \w (\w+) (\w+)$", symbols, re.MULTILINE)
        if not array:
            raise RuntimeError("找不到 testbss 的 bigarray 符号")
        addr, size = (int(field, 16) for field in array.groups())
        faults[name] = ("F", addr + size + 1024 * 4)

    killed = [line for line in output.splitlines() if "killed by kernel." in line]
    if name in faults:
        cause, addr = faults[name]
        expected = (rf"pid = {pid}, scause = 0x{cause}, stval = 0x{addr:X}, "
                    r"sepc = 0x[0-9A-F]+, errno = -3, killed by kernel\.")
        if len(killed) != 1 or not re.fullmatch(expected, killed[0]):
            raise RuntimeError(f"预期访存异常 scause=0x{cause}, stval=0x{addr:X}，实际为 {killed}")
        return
    if killed:
        raise RuntimeError(killed[0])

    if name == "waitkill":
        require_lines(output, ["wait child 1.", "child 1.", "child 2.",
                               "waitkill parent pass.", "waitkill child1 pass."])
        return

    require_lines(output, [f"{name} pass."])
    if name == "hello":
        require_lines(output, ["Hello world!.", f"I am process {pid}."])
    elif name == "yield":
        require_lines(output, [f"Hello, I am process {pid}.", f"All done in process {pid}."])
        require_lines(output, (f"Back in process {pid}, iteration {i}." for i in range(5)))
    elif name == "badarg":
        require_lines(output, ["fork ok."])
    elif name == "exit":
        child = re.search(r"^I am parent, fork a child pid (\d+)$", output, re.MULTILINE)
        if not child:
            raise RuntimeError("缺少子进程号")
        require_lines(output, ["I am the child.", f"waitpid {child[1]} ok."])
    elif name == "spin":
        require_lines(output, ["I am the child. spinning ...", "sys_kill returns 0", "wait returns 0"])
    elif name == "divzero":
        require_lines(output, ["value is -1 (should be -1 in RISC-V)."])
    elif name == "forktest":
        require_lines(output, (f"I am child {i}" for i in range(32)))
    elif name == "forktree":
        # 与 Lab8 一样检查整棵树，进程号和子进程调度顺序不固定。
        paths = re.findall(r"^PID = \d+: I am '([01]*)'$", output, re.MULTILINE)
        if sorted(paths) != sorted(bin(i)[3:] for i in range(1, 32)):
            raise RuntimeError("forktree 未生成完整的四层子进程树")
    elif name == "priority":
        require_lines(output, ["stride sched correct result: 1 2 3 4 5"])
    elif name == "sleep":
        require_lines(output, (f"sleep {i} * 100 slices." for i in range(1, 11)))


def run_qemu(name, build, log, timeout, commands=SHELL, *, stop_at_prompt=False,
             inject_flush_error=False, expect_unmount_error=False):
    disk = "blkdebug:flush-error.conf:disk.img" if inject_flush_error else "disk.img"
    cmd = ["qemu-system-riscv64", "-machine", "virt", "-nographic", "-monitor", "none",
           "-global", "virtio-mmio.force-legacy=false",
           "-drive", f"file={disk},if=none,format=raw,id=disk0,cache=writeback,werror=report",
           "-device", "virtio-blk-device,drive=disk0,bus=virtio-mmio-bus.0",
           "-kernel", "Garret-OS"]
    with subprocess.Popen(cmd, cwd=build, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT) as proc:
        try:
            if name == "sh":
                boot = read_until(proc, log, b"\n$ ", timeout, "等待 Shell")
                check_boot(name, boot, build)
                run_shell(proc, log, timeout, commands)
                if stop_at_prompt:
                    # 跳过 Ctrl+C，避免卸载时再次刷盘。
                    return
                proc.stdin.write(b"\x03")
                proc.stdin.flush()
            output = read_until(proc, log, b"Bye Bye!\n", timeout, "等待内核退出")
            if name != "sh":
                pid = check_boot(name, output, build)
                check_program(name, pid, output, build)
            if expect_unmount_error:
                # 失败后 cleanup_vfs 会再同步一次，不能误报卸载或内存检查成功。
                expected = ["all user-mode processes have quit.", "unmount_vfs_devs returned -1",
                            "init proc exit.", "Bye Bye!"]
                if output.strip().splitlines() != expected:
                    raise RuntimeError(f"卸载时应报告 FLUSH 失败，实际收到 {output[:300]!r}")
            else:
                require_lines(output, SHUTDOWN)
        finally:
            # 内核输出 Bye Bye! 后仍运行 idle。失败、超时和中断也要回收 QEMU。
            if stop_at_prompt:
                proc.kill()
            else:
                proc.terminate()
            try:
                proc.wait(timeout=2)
            except subprocess.TimeoutExpired:
                proc.kill()


def run_case(name, build, log, timeout):
    # 每个用例只准备一次磁盘。各轮之间不清理、不重新构建。
    program = {"persist": "sh", "unmount": "filetest", "flush": "sh"}.get(name, name)
    mode = "all" if program == "sh" else "single"
    (build / "disk.img").unlink(missing_ok=True)
    result = subprocess.run(["make", "-s", "Garret-OS", f"TEST={program}", f"USER_MODE={mode}",
                             "DISK_IMAGE=disk.img"],
                            cwd=build, stdout=log, stderr=subprocess.STDOUT)
    if result.returncode:
        raise RuntimeError(f"构建失败（退出码 {result.returncode}）")

    def boot(label, **options):
        log.write(f"\n=== {label} ===\n".encode())
        try:
            run_qemu(program, build, log, timeout, **options)
        except (RuntimeError, OSError) as error:
            raise RuntimeError(f"{label} {error}") from error

    if name == "persist":
        for i, (stage, stop_at_prompt, commands) in enumerate(PERSIST, 1):
            boot(f"第 {i} 次启动（{stage}）", commands=commands, stop_at_prompt=stop_at_prompt)
    elif name == "unmount":
        # 额外设计：filetest 在 fsync 后删除文件，只有卸载能写回这次删除的元数据。
        boot("独立运行 filetest，删除 filetest.tmp 后正常卸载")
        boot("重启同一卷，由 filetest 检查 filetest.tmp 不存在")
    elif name == "flush":
        (build / "flush-error.conf").write_text(FLUSH_ERROR, encoding="ascii")
        boot("提示符前 FLUSH 失败，下一条命令重新同步", inject_flush_error=True, commands=(
            ("echo first >retry", "sh: cannot sync /, error -1"),
            ("echo second >>retry", ""),
            ("cat retry", "first\nsecond"),
        ))
        # 不执行任何命令，确保这次启动的首个 FLUSH 来自卸载。
        boot("卸载时 FLUSH 失败", commands=(), inject_flush_error=True, expect_unmount_error=True)
    else:
        run_qemu(program, build, log, timeout)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cases", nargs="*",
                        help="用例名，默认全部运行。sh 检查 Shell 交互，persist 检查跨重启持久化，"
                             "unmount 检查卸载写回，flush 检查 VirtIO 刷盘错误")
    parser.add_argument("--list", action="store_true", help="列出可选用例")
    parser.add_argument("--timeout", type=int, default=90, help="每次启动、Shell 命令或退出的超时秒数")
    args = parser.parse_args()
    if args.list:
        print(" ".join(CASES))
        return 0
    if args.timeout <= 0:
        parser.error("--timeout 必须为正数")
    cases = args.cases or CASES
    for name in cases:
        if name not in CASES:
            parser.error(f"未知用例 {name}，用 --list 查看可选用例")

    LOG_DIR.mkdir(parents=True, exist_ok=True)
    print(f"日志目录 {LOG_DIR}")
    failed = []
    with TemporaryDirectory(prefix="garret-test-") as tmp:
        build = Path(tmp)
        copy_sources(build)
        for i, name in enumerate(cases, 1):
            start = time.monotonic()
            path = LOG_DIR / f"{name}.log"
            print(f"[{i}/{len(cases)}] {name} ... ", end="", flush=True)
            try:
                with path.open("wb", buffering=0) as log:
                    run_case(name, build, log, args.timeout)
            except (RuntimeError, subprocess.CalledProcessError, BrokenPipeError) as error:
                failed.append(name)
                print(f"FAIL  {error}，详见 {path}")
            else:
                print(f"PASS  {time.monotonic() - start:.1f}s")
    print(f"通过 {len(cases) - len(failed)}/{len(cases)}")
    if failed:
        print("失败用例 " + " ".join(failed))
        return 1
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        sys.exit(130)
    except OSError as error:
        sys.exit(str(error))
