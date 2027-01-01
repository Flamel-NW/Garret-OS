.text
.global user_entry
user_entry:
    # load_bin() 在栈顶用 8 字节存放 argc，紧接着是 argv 数组。
    ld a0, 0(sp)
    addi a1, sp, 8
    call user_main
1:  j 1b
