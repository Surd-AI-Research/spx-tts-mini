// SPDX-License-Identifier: Apache-2.0
// ESP32-P4 PIE kernels for SPX TTS Mini. The broadcast/MAC pipeline follows the
// lane mapping documented by Espressif's ESP-NN OC16 convolution.
    .text
    .p2align 2
    .option push
    .option norvc

// void spx_p4_matvec16(const int8_t *x, const int8_t *weights, unsigned k, int32_t *out)
// weights are [k][16]. k is even and at least 32 in every model layer.
    .global spx_p4_matvec16
    .type spx_p4_matvec16, @function
spx_p4_matvec16:
    esp.movx.r.cfg x29
    ori x29, x29, 3
    esp.movx.w.cfg x29
    li x28, 1
    mv x30, a0
    mv x31, a1
    srli a2, a2, 1
    addi a2, a2, -1
    esp.zero.qacc
    esp.vldbc.8.xp q0, x30, x28
    esp.vldbc.8.xp q2, x30, x28
    esp.vld.128.ip q1, x31, 16
    esp.vld.128.ip q3, x31, 16
    esp.lp.setup 0, a2, 1f
    esp.vmulas.s8.qacc.ld.ip q1, x31, 16, q0, q1
    esp.vldbc.8.xp q0, x30, x28
    esp.vmulas.s8.qacc.ld.ip q3, x31, 16, q2, q3
1:  esp.vldbc.8.xp q2, x30, x28
    esp.vmulas.s8.qacc q0, q1
    esp.vmulas.s8.qacc q2, q3
    esp.st.qacc.l.l.128.ip a3, 16
    esp.st.qacc.l.h.128.ip a3, 16
    esp.st.qacc.h.l.128.ip a3, 16
    esp.st.qacc.h.h.128.ip a3, 16
    ret
    .size spx_p4_matvec16, . - spx_p4_matvec16

// void spx_p4_dot_q48(const int8_t *q, const int8_t *keys, int rows, int32_t *out)
// Keep the query's three vectors loaded while walking the aligned key rows.
    .p2align 2
    .global spx_p4_dot_q48
    .type spx_p4_dot_q48, @function
spx_p4_dot_q48:
    esp.movx.r.cfg x29
    ori x29, x29, 3
    esp.movx.w.cfg x29
    esp.vld.128.ip q0, a0, 16
    esp.vld.128.ip q2, a0, 16
    esp.vld.128.ip q4, a0, 16
2:
    esp.vld.128.ip q1, a1, 16
    esp.vld.128.ip q3, a1, 16
    esp.vld.128.ip q5, a1, 16
    esp.zero.xacc
    esp.vmulas.s8.xacc q0, q1
    esp.vmulas.s8.xacc q2, q3
    esp.vmulas.s8.xacc q4, q5
    esp.movx.r.xacc.l x30
    sw x30, 0(a3)
    addi a3, a3, 4
    addi a2, a2, -1
    bnez a2, 2b
    ret
    .size spx_p4_dot_q48, . - spx_p4_dot_q48
    .option pop
