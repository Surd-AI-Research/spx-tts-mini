// Signed INT8 dot products. The input and weight rows are 16-byte aligned.
    .text
    .p2align 2
    .global spx_dot_rows_s8
    .type spx_dot_rows_s8, @function
spx_dot_rows_s8:
    addi t1, a3, -1
1:
    mv t5, a0
    mv t6, a2
    esp.zero.xacc
    esp.vld.128.ip q0, t5, 16
    beqz t1, 3f
    .balign 4
    .option push
    .option norvc
    esp.lp.setup 0, t1, 2f
    esp.vld.128.ip q1, t6, 16
2:  esp.vmulas.s8.xacc.ld.ip q0, t5, 16, q0, q1
    .option pop
3:
    esp.vld.128.ip q1, t6, 16
    esp.vmulas.s8.xacc q0, q1
    esp.movx.r.xacc.l t5
    sw t5, 0(a5)
    add a0, a0, a1
    addi a5, a5, 4
    addi a4, a4, -1
    bnez a4, 1b
    ret
    .size spx_dot_rows_s8, . - spx_dot_rows_s8
