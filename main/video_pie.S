/* ESP32-P4 PIE, RV32 ILP32F. The caller owns each aligned row buffer.
 * Use q0..q2 and q4..q7, QACC/XACC and SAR_BYTES, saved across task
 * switches by this IDF port. No CPU affinity change or interrupt masking.
 * All functions below are leaves. See video_pie.h for buffer bounds. */
    .text
    .balign 16
    /* Read 528 bytes starting five samples before the active window.
     * SRC.Q aligns adjacent vectors, XOR converts unsigned to centred S8.
     * Fetch every aligned PSRAM vector just once. */
    .global video_pie_load
    .type video_pie_load, @function
video_pie_load:
    andi a3,a0,15
    andi a0,a0,-16
    esp.movx.w.sar.bytes a3
    esp.vld.128.ip q7,a2,0
    esp.vld.128.ip q0,a0,16
    .rept 16
    esp.vld.128.ip q1,a0,16
    esp.src.q q2,q0,q1
    esp.xorq q2,q2,q7
    esp.vst.128.ip q2,a1,16
    esp.vld.128.ip q0,a0,16
    esp.src.q q2,q1,q0
    esp.xorq q2,q2,q7
    esp.vst.128.ip q2,a1,16
    .endr
    esp.vld.128.ip q1,a0,16
    esp.src.q q2,q0,q1
    esp.xorq q2,q2,q7
    esp.vst.128.ip q2,a1,16
    ret
    .size video_pie_load, .-video_pie_load

    /* p[0] is at byte 5, so offsets 2..8 are p[-3]..p[3]. */
    .macro TAP n
    li a3,(\n+2)
    esp.movx.w.sar.bytes a3
    esp.src.q q2,q0,q1
    esp.vsmulas.s8.qacc q2,q4,\n
    .endm

    /* Real and imaginary 11-tap filters. Byte lanes 11..15 have
     * coefficient zero. The signed products fit the low 24 bits. */
    .macro DOT n,off
    addi a3,a4,\n
    esp.movx.w.sar.bytes a3
    esp.src.q q2,q0,q1
    esp.zero.xacc
    esp.vmulas.s8.xacc q2,q6
    esp.movx.r.xacc.l a3
    sw a3,\off(a2)
    esp.zero.xacc
    esp.vmulas.s8.xacc q2,q7
    esp.movx.r.xacc.l a3
    sw a3,(\off+4)(a2)
    .endm

    .balign 16
    /* One 16-pixel group per iteration. Each coefficient row is 16
     * bytes. Start QACC at 32 for nearest rounding before the Q6 shift.
     * The last operand of SRCMB enables saturation at the byte limits. */
    .global video_pie_dsp
    .type video_pie_dsp,@function
video_pie_dsp:
    esp.vld.128.ip q4,a3,16
    esp.vld.128.ip q5,a3,16
    esp.vld.128.ip q6,a3,16
    esp.vld.128.ip q7,a3,16
    li t1,32
    li a5,6
1:
    esp.vld.128.ip q0,a0,16
    esp.vld.128.ip q1,a0,0
    esp.mov.s8.qacc q5
    TAP 0
    TAP 1
    TAP 2
    TAP 3
    TAP 4
    TAP 5
    TAP 6
    esp.srcmb.s8.qacc q2,a5,1
    esp.vst.128.ip q2,a1,16
    DOT 0,0
    DOT 8,8
    addi a2,a2,16
    addi t1,t1,-1
    bnez t1,1b
    ret
    .size video_pie_dsp, .-video_pie_dsp
    .balign 16
    /* Positive multiples of 128 bytes between disjoint buffers. */
    .global video_pie_copy128
    .type video_pie_copy128,@function
video_pie_copy128:
    add a2,a2,a0
1:
    .rept 2
    esp.vld.128.ip q0,a1,16
    esp.vld.128.ip q1,a1,16
    esp.vld.128.ip q2,a1,16
    esp.vld.128.ip q4,a1,16
    esp.vst.128.ip q0,a0,16
    esp.vst.128.ip q1,a0,16
    esp.vst.128.ip q2,a0,16
    esp.vst.128.ip q4,a0,16
    .endr
    bne a0,a2,1b
    ret
    .size video_pie_copy128, .-video_pie_copy128
    .section .iram1,"ax"
    .balign 16

    /* Each raw sample is 6 bits. The even/odd sums fit U8 (126,
     * then 252), so these additions are exact, including full white. */
    .macro FOUR out
    esp.vld.128.ip \out,a0,16
    esp.vld.128.ip q2,a0,16
    esp.andq \out,\out,q6
    esp.andq q2,q2,q6
    esp.vunzip.8 \out,q2
    esp.vadd.u8 \out,\out,q2
    esp.vld.128.ip q2,a0,16
    esp.vld.128.ip q4,a0,16
    esp.andq q2,q2,q6
    esp.andq q4,q4,q6
    esp.vunzip.8 q2,q4
    esp.vadd.u8 q2,q2,q4
    esp.vunzip.8 \out,q2
    esp.vadd.u8 \out,\out,q2
    esp.vst.128.ip \out,a2,16
    .endm

    /* 30 x 128 raw clocks -> 960 samples at 10 MS/s and 480 samples
     * at 5 MS/s. q1 retains the preceding odd sample in its high byte.
     * C fixes the first 1:2:1 output with carry from the previous block. */
    .global video_pie_capture
    .type video_pie_capture,@function
video_pie_capture:
    esp.vld.128.ip q6,a3,16
    esp.vld.128.ip q7,a3,16
    esp.orq q1,q7,q7
    li a3,15
    esp.movx.w.sar.bytes a3
    li a4,2
    li a5,30
1:
    FOUR q5
    FOUR q0
    esp.vunzip.8 q5,q0
    esp.src.q q2,q1,q0
    /* Bias 2, then the left, centre twice and right samples. */
    esp.mov.u8.qacc q7
    esp.vsmulas.u8.qacc q7,q7,0
    esp.vsmulas.u8.qacc q2,q7,0
    esp.vsmulas.u8.qacc q5,q7,0
    esp.vsmulas.u8.qacc q5,q7,0
    esp.vsmulas.u8.qacc q0,q7,0
    esp.srcmb.u8.qacc q4,a4,1
    esp.orq q1,q0,q0
    esp.vst.128.ip q4,a1,16
    addi a5,a5,-1
    bnez a5,1b
    ret
    .size video_pie_capture, .-video_pie_capture
