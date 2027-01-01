CC := riscv64-unknown-elf-gcc

CFLAGS := -g -Wall -Wno-unused -Werror -std=c11
CFLAGS += -fno-builtin -nostdinc # 不使用C语言内建函数 不搜索默认路径头文件
CFLAGS += -fno-stack-protector #禁用堆栈保护
CFLAGS += -ffunction-sections -fdata-sections # 将每个函数或符号创建为一个sections, 其中每个sections名与function或data名保持一致
CFLAGS += -mcmodel=medany # https://blog.csdn.net/zoomdy/article/details/100699108
CFLAGS += -march=rv64imac_zicsr -mabi=lp64 # 指定RISC-V架构和ABI
CFLAGS += -fno-pic -fno-pie # 禁用位置无关代码 禁用位置无关可执行文件
CFLAGS += -MMD -MP

LD := riscv64-unknown-elf-ld

LD_SCRIPT := -T user.ld

LD_FLAGS := -m elf64lriscv
LD_FLAGS += -nostdlib 
LD_FLAGS += --gc-sections

LCSRCS := $(wildcard lib/*.c ../lib/*.c)
LSSRCS := $(wildcard lib/*.S ../lib/*.S)

LOBJS := $(LCSRCS:.c=.o) $(LSSRCS:.S=.o)
SHARED_OBJS := $(filter ../lib/%,$(LOBJS))
OBJS := $(patsubst %.c,%.o,$(wildcard *.c)) $(filter-out $(SHARED_OBJS),$(LOBJS))

INCLUDE := -I lib \
		   -I ../lib 

.PHONY: clean

%.out : %.o $(LOBJS) user.ld
	$(LD) $(LD_FLAGS) $(LD_SCRIPT) -o $@ $(filter %.o,$^)

$(OBJS): Makefile

# 共享对象的 .d 路径相对仓库根目录，单独构建用户程序时也由根 Makefile 维护。
ifndef SHARED_READY
.PHONY: shared-lib
shared-lib:
	$(MAKE) -s -C .. $(patsubst ../%,%,$(SHARED_OBJS))

$(SHARED_OBJS): shared-lib ;
endif

clean :
	rm -f *.out *.o *.d lib/*.o lib/*.d

%.o : %.c
	$(CC) $(CFLAGS) $(INCLUDE) -o $@ -c $<

%.o : %.S
	$(CC) $(CFLAGS) $(INCLUDE) -o $@ -c $<

-include $(OBJS:.o=.d)
