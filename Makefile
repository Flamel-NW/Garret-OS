CC := riscv64-unknown-elf-gcc

CFLAGS := -g -Wall -Wno-unused -Werror -std=c11
CFLAGS += -fno-builtin -nostdinc # 不使用C语言内建函数 不搜索默认路径头文件
CFLAGS += -fno-stack-protector #禁用堆栈保护
CFLAGS += -ffunction-sections -fdata-sections # 将每个函数或符号创建为一个sections, 其中每个sections名与function或data名保持一致
CFLAGS += -mcmodel=medany # https://blog.csdn.net/zoomdy/article/details/100699108
CFLAGS += -mabi=lp64
CFLAGS += -fno-pic -fno-pie # 禁用位置无关代码 禁用位置无关可执行文件
CFLAGS += -MMD -MP
CFLAGS += $(DEFS)

LD := riscv64-unknown-elf-ld

LD_SCRIPT := -T kernel.ld

LD_FLAGS := -m elf64lriscv
LD_FLAGS += -nostdlib 
LD_FLAGS += --gc-sections  # 配合-ffunction-sections -fdata-sections, 不连接未使用的函数和符号sections, 从而减小可执行文件大小

QEMU := qemu-system-riscv64

QEMU_FLAGS := -machine virt -nographic -global virtio-mmio.force-legacy=false
QEMU_DEBUG_FLAGS := -s -S -monitor telnet:127.0.0.1:1235,server,nowait

TARGET := Garret-OS

PYTHON ?= python3

INCLUDE := -I lib \
		   -I kernel/lib \
		   -I kernel/debug \
		   -I kernel/proc \
		   -I kernel/mm \
		   -I kernel/driver \
		   -I kernel/sync \
		   -I kernel/trap \
           -I kernel/syscall \
           -I kernel/fs

CSRCS := $(filter-out user/%, $(wildcard */*.c */*/*.c))
SSRCS := $(filter-out user/%, $(wildcard */*.S */*/*.S))

OBJS := $(CSRCS:.c=.o) $(SSRCS:.S=.o)

UPROGS := $(basename $(notdir $(wildcard user/*.c)))
USER_CONFIG := .cache/user-programs
LAST_CONFIG := $(file <$(USER_CONFIG))

# qemu 和 debug 沿用上次构建的启动程序和打包模式。
TEST ?= $(or $(firstword $(LAST_CONFIG)),hello)
BOOT := $(TEST)
USER_MODE ?= $(or $(word 2,$(LAST_CONFIG)),single)
ifeq ($(USER_MODE),all)
UBINS := $(addprefix user/,$(addsuffix .out,$(UPROGS)))
DISK_IMAGE ?= disk.img
else
UBINS := user/$(BOOT).out
DISK_IMAGE ?= disk-$(BOOT).img
endif
# 即使 ifat.img 尚未生成，也要识别指向它的软链接和目录别名。
DISK_PATH := $(shell realpath -m -- "$(DISK_IMAGE)")
IFAT_PATH := $(shell realpath -m -- ifat.img)
ifeq ($(and $(DISK_PATH),$(IFAT_PATH)),)
$(error 无法解析 DISK_IMAGE 或 ifat.img 的路径)
endif
ifeq ($(DISK_PATH),$(IFAT_PATH))
$(error ifat.img 是构建时生成的初始镜像，请为 DISK_IMAGE 选择其他路径)
endif
QEMU_FLAGS += -drive file=$(DISK_IMAGE),if=none,format=raw,id=disk0,cache=writeback,werror=report
QEMU_FLAGS += -device virtio-blk-device,drive=disk0,bus=virtio-mmio-bus.0
CONFIG := $(BOOT) $(USER_MODE) $(UBINS)
CHECK_BOOT = $(if $(and $(filter 1,$(words $(BOOT))),$(filter $(UPROGS),$(BOOT))),,\
                  $(error Invalid user program: $(BOOT)))

.PHONY: clean qemu debug test user-programs reset-disk

# build-sh 和 build-all 打包全部用户程序，其他 build-* 只打包指定程序。
# clean 也按新配置检查持久盘，避免切换模式时先删除被引用的初始镜像。
build-all: TEST := hello
build-%: BOOT = $(if $(filter all,$*),$(TEST),$*)
build-%: USER_MODE = $(if $(filter sh all,$*),all,single)
build-%:
	$(CHECK_BOOT)
	$(V)$(MAKE) clean TEST=$(BOOT) USER_MODE=$(USER_MODE)
	$(V)$(MAKE) $(TARGET) TEST=$(BOOT) USER_MODE=$(USER_MODE)
	$(V)sed -i -E "s#target modules add user/[^\" ]+\\.out#target modules add user/$(BOOT).out#g" .vscode/launch.json
	$(V)sed -i -E "s#target modules load --file user/[^\" ]+\\.out --slide 0x0#target modules load --file user/$(BOOT).out --slide 0x0#g" .vscode/launch.json

# 磁盘独立于内核，QEMU 写入镜像不会触发重新链接。
$(TARGET) : $(OBJS) kernel.ld | $(DISK_IMAGE)
	$(LD) $(LD_FLAGS) $(LD_SCRIPT) -o $@ $(OBJS)

$(OBJS): Makefile
# 内核用 fence.i 同步新写入的指令，共享库保持用户程序的指令集要求。
$(filter kernel/%,$(OBJS)): CFLAGS += -march=rv64imac_zicsr_zifencei
$(filter-out kernel/%,$(OBJS)): CFLAGS += -march=rv64imac_zicsr
kernel/proc/proc.o : $(USER_CONFIG)
kernel/proc/proc.o : CFLAGS += -DTEST='"$(BOOT)"'

# 启动程序或镜像文件列表变化时，同步更新内核入口和镜像。
ifneq ($(LAST_CONFIG),$(CONFIG))
.PHONY: $(USER_CONFIG)
endif
$(USER_CONFIG):
	$(CHECK_BOOT)
	$(V)mkdir -p $(@D)
	$(V)echo "$(CONFIG)" > $@

# 先编译与内核共用的 lib/*.o，再由同一个子 make 处理所有用户程序。
user-programs: $(filter lib/%.o,$(OBJS))
	$(V)$(MAKE) -s -C user SHARED_READY=1 $(notdir $(UBINS))

# 空配方让 make 在子 make 返回后重新检查各 ELF 的时间戳。
$(UBINS): user-programs ;

ifat.img : tools/mkifat.py $(UBINS) $(USER_CONFIG) Makefile
	$(V)$(PYTHON) $< $@ $(UBINS)

# ifat.img 仅用作初始镜像。全程序模式共用一块持久盘，单程序模式按程序隔离。
# clean、build-* 和用户 ELF 更新都保留已有卷，避免误删运行时创建的文件。
# 先在同一目录完成复制，再用硬链接创建新卷以免覆盖并发创建的文件。
# 只有 reset-disk 可以替换已有卷，并为原卷保留编号备份。
$(DISK_IMAGE) reset-disk : ifat.img
	@set -e; \
	if test "$@" != reset-disk && test -e "$@"; then \
		echo "保留已有磁盘 $@。使用新用户程序可另选 DISK_IMAGE，或执行 make reset-disk 备份并重建。"; \
		exit 0; \
	fi; \
	tmp=$$(mktemp "$(DISK_IMAGE).XXXXXX"); \
	trap 'rm -f "$$tmp"' EXIT; \
	cp "$<" "$$tmp"; \
	if test "$@" = reset-disk; then \
		mv -vT --backup=numbered "$$tmp" "$(DISK_IMAGE)"; \
	else \
		ln -T "$$tmp" "$(DISK_IMAGE)"; \
	fi

qemu : $(TARGET)
	$(QEMU) $(QEMU_FLAGS) \
		-kernel $(TARGET)

# make test 默认跑全部用例，只有显式传入 TEST 时才选择单个用例。
test:
	$(PYTHON) tools/test.py $(if $(filter command line,$(origin TEST)),"$$TEST")

debug : $(TARGET)
	$(QEMU) $(QEMU_FLAGS) $(QEMU_DEBUG_FLAGS) \
		-kernel $(TARGET)

clean :
	$(V)$(MAKE) -C user clean
	rm -f $(OBJS) $(OBJS:.o=.d) $(TARGET) ifat.img

%.o : %.c
	$(CC) $(CFLAGS) $(INCLUDE) -o $@ -c $<

%.o : %.S
	$(CC) $(CFLAGS) $(INCLUDE) -o $@ -c $<

-include $(OBJS:.o=.d)


# IMG_TARGET := garret.img

# 下面的是南开的uCore-OS-riscv64的运行方法, 实测不好使
# 讨论之后猜测可能是我的这个版本的OpenSBI无法通过addr参数指定起始地址
# elf格式可以运行因为可以读取起始地址, 而bin文件读不出来

# OBJCOPY := riscv64-unknown-elf-objcopy

# OBJCOPY_FLAGS := -S # 不从源文件拷贝符号信息和 relocation 信息.
# OBJCOPY_FLAGS += -O binary # 指定输入目标为二进制文件

# $(IMG_TARGET) : $(TARGET)
# 	$(OBJCOPY) $^ $(OBJCOPY_FLAGS) $@

# qemu : $(IMG_TARGET)
# 	$(QEMU) $(QEMU_FLAGS) \
# 		-device loader,file=$(IMG_TARGET),addr=0x80200000
# # https://stackoverflow.com/questions/58420670/qemu-bios-vs-kernel-vs-device-loader-file

# debug : $(IMG_TARGET)
# 	$(QEMU) $(QEMU_FLAGS) $(QEMU_DEBUG_FLAGS) \
# 		-device loader,file=$(IMG_TARGET),addr=0x80200000
