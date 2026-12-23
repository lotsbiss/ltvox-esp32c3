// Xtensa windowed ABI: a2=output, a3=row, a4=weight rows, a5=K/16, a6=N.
// Both inputs are 16-byte aligned and zero-padded. Max |sum| <= 160*128^2.
// Returning ACCX[31:0] therefore preserves the exact signed INT32 result.
.section .iram1.s3_dot,"ax",@progbits
.p2align 2
.global ltvox_s3_dot
.type ltvox_s3_dot,@function
ltvox_s3_dot:
    entry a1, 32
    // The acoustic and vocoder widths in DW64 occupy 2..10 vectors.
    // Keep up to six input vectors resident across all output channels.
    // Each fused MAC consumes the old q7, then loads the next weight.
    beqi a5, 2, .Lk2
    beqi a5, 3, .Lk3
    beqi a5, 4, .Lk4
    beqi a5, 6, .Lk6
    movi a7, 7
    beq a5, a7, .Lk7
    beqi a5, 8, .Lk8
    beqi a5, 10, .Lk10
    movi a7, 9
    beq a5, a7, .Lk9
.Lcolumn:
    mov a8, a3
    ee.zero.accx
    loop a5, .Ldone
        ee.vld.128.ip q0, a8, 16
        ee.vld.128.ip q1, a4, 16
        ee.vmulas.s8.accx q0, q1
.Ldone:
    rur.accx_0 a7
    s32i a7, a2, 0
    addi a2, a2, 4
    addi a6, a6, -1
    bnez a6, .Lcolumn
    retw.n

.macro S3_ACC groups, target
    .irp reg,0,1,2,3,4,5
        .if \reg < \groups
            ee.vld.128.ip q\reg, a3, 16
        .endif
    .endr
    loop a6, \target\()\groups
        ee.zero.accx
        ee.vld.128.ip q7, a4, 16
        .if \groups > 6
            mov a8, a3
        .endif
        .irp reg,0,1,2,3,4,5
            .if \reg < \groups-1
                ee.vmulas.s8.accx.ld.ip q7, a4, 16, q\reg, q7
            .elseif \reg == \groups-1
                ee.vmulas.s8.accx q\reg, q7
            .endif
        .endr
        .if \groups > 6
            .rept \groups-7
                ee.vld.128.ip q6, a8, 16
                ee.vmulas.s8.accx.ld.ip q7, a4, 16, q6, q7
            .endr
            ee.vld.128.ip q6, a8, 16
            ee.vmulas.s8.accx q6, q7
        .endif
.endm

.macro S3_DOT groups
.p2align 2
.Lk\groups:
    S3_ACC \groups, .Lend
        rur.accx_0 a7
        s32i a7, a2, 0
        addi a2, a2, 4
.Lend\groups:
    retw.n
.endm
S3_DOT 2
S3_DOT 3
S3_DOT 4
S3_DOT 6
S3_DOT 7
S3_DOT 8
S3_DOT 9
S3_DOT 10
.size ltvox_s3_dot, .-ltvox_s3_dot

// A row of inverse butterflies. a2=LHS, a3=RHS, a4=root pointer,
// a5=root stride in bytes, a6=number of pairs. The first group at each
// stage only contributes its real part to the real PCM reconstruction.
// Retain carries from the low half before rounding, even at exact ties.
.macro S3_IFFT name, full
.section .iram1.\name,"ax",@progbits
.p2align 2
.global \name
.type \name,@function
\name:
    entry a1, 32
    loop a6, .Ldone_\name
        l32i.n a7, a3, 0
        l32i.n a8, a3, 4
        l32i.n a9, a4, 0
        l32i.n a10, a4, 4
        slli a7, a7, 3
        slli a8, a8, 3
        mull a11, a7, a9
        mull a12, a8, a10
        mulsh a13, a7, a9
        mulsh a14, a8, a10
        saltu a11, a11, a12
        add a4, a4, a5
        sub a13, a13, a14
        sub a13, a13, a11
        .if \full
            mull a11, a7, a10
            mull a12, a8, a9
            mulsh a14, a7, a10
            mulsh a15, a8, a9
            add a12, a11, a12
            saltu a11, a12, a11
            add.n a14, a14, a15
            add.n a14, a14, a11
        .endif
        l32i.n a7, a2, 0
        .if \full
            l32i.n a8, a2, 4
        .endif
        addx2 a9, a7, a13
        subx2 a10, a7, a13
        addi.n a9, a9, 3
        addi.n a10, a10, 2
        srai a9, a9, 2
        srai a10, a10, 2
        s32i.n a9, a2, 0
        s32i.n a10, a3, 0
        .if \full
            addx2 a11, a8, a14
            subx2 a12, a8, a14
            addi.n a11, a11, 3
            addi.n a12, a12, 2
            srai a11, a11, 2
            srai a12, a12, 2
            s32i.n a11, a2, 4
            s32i.n a12, a3, 4
        .endif
        addi.n a2, a2, 8
        addi.n a3, a3, 8
.Ldone_\name:
    retw.n
.size \name, .-\name
.endm
S3_IFFT ltvox_s3_inv_complex, 1
S3_IFFT ltvox_s3_inv_real, 0

.section .iram1.s3_copy,"ax",@progbits
.p2align 2
.global ltvox_s3_copy
.type ltvox_s3_copy,@function
ltvox_s3_copy:
    entry a1, 32
    loop a4, .Lend_copy
        ee.vld.128.ip q0, a3, 16
        ee.vld.128.ip q1, a3, 16
        ee.vst.128.ip q0, a2, 16
        ee.vst.128.ip q1, a2, 16
.Lend_copy:
    retw.n
.size ltvox_s3_copy, .-ltvox_s3_copy

// Input vectors are aligned, signed 144-channel rows. Evaluate both
// statistics before any division. The sums fit even for 144 x (-128).
.section .iram1.s3_stats,"ax",@progbits
.p2align 2
.global ltvox_s3_stats
.type ltvox_s3_stats,@function
ltvox_s3_stats:
    entry a1, 32
    ee.vld.128.ip q7, a3, 0
    ee.zero.accx
    ee.vld.128.ip q0, a2, 16
    ee.vmulas.s8.accx.ld.ip q1, a2, 16, q0, q0
    ee.vmulas.s8.accx.ld.ip q2, a2, 16, q1, q1
    ee.vmulas.s8.accx.ld.ip q3, a2, 16, q2, q2
    ee.vmulas.s8.accx.ld.ip q4, a2, 16, q3, q3
    ee.vmulas.s8.accx.ld.ip q5, a2, 16, q4, q4
    ee.vmulas.s8.accx.ld.ip q6, a2, 16, q5, q5
    ee.vmulas.s8.accx.ld.ip q0, a2, 16, q6, q6
    ee.vmulas.s8.accx.ld.ip q0, a2, -128, q0, q0
    ee.vmulas.s8.accx q0, q0
    rur.accx_0 a3
    ee.zero.accx
    ee.vmulas.s8.accx.ld.ip q0, a2, 112, q0, q7
    ee.vmulas.s8.accx.ld.ip q0, a2, 0, q0, q7
    .irp reg,0,1,2,3,4,5,6
        ee.vmulas.s8.accx q\reg, q7
    .endr
    rur.accx_0 a2
    retw.n
.size ltvox_s3_stats, .-ltvox_s3_stats

// Depthwise FIR on normalized int8 rows. Input row scales are stored
// immediately after x[144]. a5 points to 12-byte {w0,w1,w2,pad,scale}
// entries. The caller proves that the three tap sum fits a signed word.
.section .iram1.s3_depth,"ax",@progbits
.p2align 2
.global ltvox_s3_depth
.type ltvox_s3_depth,@function
ltvox_s3_depth:
    entry a1, 32
    l32i a7, a2, 144
    l32i a8, a3, 144
    l32i a9, a4, 144
    movi.n a10, 0
    movi.n a11, 0
    movi a12, 144
    loop a12, .Ldepth_end
        l8ui a12, a2, 0
        l8ui a13, a3, 0
        l8ui a14, a4, 0
        sext a12, a12, 7
        sext a13, a13, 7
        sext a14, a14, 7
        l16si a15, a5, 0
        mull a12, a12, a7
        mull a13, a13, a8
        mull a14, a14, a9
        mull a12, a12, a15
        l16si a15, a5, 2
        addi.n a2, a2, 1
        mull a13, a13, a15
        l16si a15, a5, 4
        addi.n a3, a3, 1
        mull a14, a14, a15
        l32i.n a15, a5, 8
        add.n a12, a12, a13
        add.n a12, a12, a14
        mulsh a12, a12, a15
        addi.n a4, a4, 1
        addi.n a5, a5, 12
        addi.n a12, a12, 1
        srai a12, a12, 1
        max a10, a10, a12
        min a11, a11, a12
        s32i.n a12, a6, 0
        addi.n a6, a6, 4
.Ldepth_end:
    neg a11, a11
    max a2, a10, a11
    retw.n
.size ltvox_s3_depth, .-ltvox_s3_depth

// The common case fits a signed row gain. Fuse the scalar epilogue
// into the SIMD dot loop to avoid an intermediate accumulator matrix.
// a7 points at sw[32], 2*bias[32]+1, extra_shift, scale<<16.
.section .iram1.s3_linear,"ax",@progbits
.p2align 2
.global ltvox_s3_linear
.type ltvox_s3_linear,@function
ltvox_s3_linear:
    entry a1, 32
    l32i a8, a7, 256
    l32i a9, a7, 260
    ssl a8
    beqi a5, 3, .Llinear3
    beqi a5, 4, .Llinear4
    beqi a5, 6, .Llinear6
    beqi a5, 8, .Llinear8
    j .Llinear9
.macro S3_LINEAR groups
.p2align 2
.Llinear\groups:
    S3_ACC \groups, .Lpost
        rur.accx_0 a10
        l32i.n a11, a7, 0
        slli a10, a10, 9
        mulsh a10, a10, a9
        l32i a12, a7, 128
        addi.n a7, a7, 4
        addi.n a10, a10, 1
        srai a10, a10, 1
        sll a10, a10
        mulsh a10, a10, a11
        add.n a10, a10, a12
        srai a10, a10, 1
        s32i.n a10, a2, 0
        addi a2, a2, 4
.Lpost\groups:
    retw.n
.endm
S3_LINEAR 3
S3_LINEAR 4
S3_LINEAR 6
S3_LINEAR 8
S3_LINEAR 9
.size ltvox_s3_linear, .-ltvox_s3_linear

// Real-input FFT. Positive and mirrored outputs share the rotation.
// a2=lhs, a3=rhs, a4=mirror, a5=roots, a6=step, a7=pairs.
// At a half-way real product, the mirror would round differently.
// Report this to the caller for a restart using the original samples.
.section .iram1.s3_fft,"ax",@progbits
.p2align 2
.global ltvox_s3_forward
.type ltvox_s3_forward,@function
ltvox_s3_forward:
    entry a1, 32
    movi.n a8, 1
    slli a8, a8, 31
    mov.n a15, a7
    mov.n a7, a8
    loop a15, .Lforward_end
        l32i.n a8, a3, 0
        l32i.n a9, a3, 4
        l32i.n a10, a5, 0
        l32i.n a11, a5, 4
        slli a8, a8, 2
        slli a9, a9, 2
        mull a12, a8, a10
        mull a13, a9, a11
        mulsh a14, a8, a10
        mulsh a15, a9, a11
        add.n a13, a12, a13
        saltu a12, a13, a12
        add.n a14, a14, a15
        beq a13, a7, .Lforward_tie
        extui a13, a13, 31, 1
        add.n a14, a14, a12
        l32i.n a15, a2, 0
        add.n a14, a14, a13
        add.n a12, a15, a14
        sub a13, a15, a14
        s32i.n a12, a2, 0
        s32i.n a13, a4, 0
        mull a12, a9, a10
        mull a13, a8, a11
        mulsh a14, a9, a10
        mulsh a15, a8, a11
        saltu a9, a12, a13
        sub a12, a12, a13
        sub a14, a14, a15
        extui a12, a12, 31, 1
        sub a14, a14, a9
        l32i.n a15, a2, 4
        add.n a14, a14, a12
        add.n a12, a14, a15
        sub a13, a14, a15
        s32i.n a12, a2, 4
        s32i.n a13, a4, 4
        addi.n a2, a2, 8
        addi.n a3, a3, 8
        addi a4, a4, -8
        add.n a5, a5, a6
.Lforward_end:
    movi.n a2, 1
    retw.n
.Lforward_tie:
    movi.n a2, 0
    retw.n
.size ltvox_s3_forward, .-ltvox_s3_forward

// h = q*ah+bh + floor((q*al+bl)/2^25). The two centered low
// remainders and the last multiply keep both original rounding steps.
.section .iram1.s3_norm,"ax",@progbits
.p2align 2
.global ltvox_s3_norm
.type ltvox_s3_norm,@function
ltvox_s3_norm:
    entry a1, 32
    l32i.n a7, a6, 0
    l32i.n a8, a6, 4
    l32i.n a9, a6, 8
    l32i.n a6, a6, 12
    movi.n a10, 0
    movi.n a11, 0
    movi a12, 144
    loop a12, .Lnorm_end
        l8ui a12, a2, 0
        l32i.n a14, a3, 0
        sext a12, a12, 7
        mull a13, a12, a9
        mull a12, a12, a7
        l32i.n a15, a4, 0
        add.n a13, a13, a6
        add.n a12, a12, a8
        srai a13, a13, 25
        add.n a12, a12, a13
        slli a13, a12, 2
        mulsh a14, a14, a13
        add.n a12, a12, a15
        addi.n a2, a2, 1
        addi.n a14, a14, 1
        srai a14, a14, 1
        add.n a12, a12, a14
        max a10, a10, a12
        min a11, a11, a12
        s32i.n a12, a5, 0
        addi.n a3, a3, 4
        addi.n a4, a4, 4
        addi.n a5, a5, 4
.Lnorm_end:
    neg a11, a11
    max a2, a10, a11
    retw.n
.size ltvox_s3_norm, .-ltvox_s3_norm

// Signed SiLU table. a2 is the in-place Q19 vector, a3 its length,
// a4 points at index zero, a5 is the first saturated input.
.section .iram1.s3_silu,"ax",@progbits
.p2align 2
.global ltvox_s3_silu
.type ltvox_s3_silu,@function
ltvox_s3_silu:
    entry a1, 32
    addi.n a5, a5, -1
    add.n a6, a5, a5
    addi.n a6, a6, 1
    movi.n a7, 0
    movi.n a8, 0
    movi.n a15, 0
    mov.n a14, a2
    loop a3, .Lsilu_end
        l32i.n a9, a2, 0
        addi.n a2, a2, 4
        srai a10, a9, 14
        add.n a11, a9, a5
        addx4 a10, a10, a4
        bgeu a11, a6, .Lsilu_sat
        l32i.n a10, a10, 0
        extui a11, a9, 0, 14
        extui a12, a10, 19, 13
        mull a12, a12, a11
        srai a13, a9, 31
        slli a9, a9, 2
        addmi a12, a12, 8192
        add.n a12, a12, a13
        srli a12, a12, 14
        add.n a12, a12, a10
        slli a12, a12, 13
        srli a12, a12, 1
        mulsh a9, a9, a12
        addi.n a9, a9, 1
        srai a9, a9, 1
        j .Lsilu_store
.Lsilu_sat:
        max a9, a9, a15
.Lsilu_store:
        max a7, a7, a9
        min a8, a8, a9
        s32i.n a9, a14, 0
        addi.n a14, a14, 4
.Lsilu_end:
    neg a8, a8
    max a2, a7, a8
    retw.n
.size ltvox_s3_silu, .-ltvox_s3_silu
