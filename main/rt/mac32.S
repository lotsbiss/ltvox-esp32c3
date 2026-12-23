// RV32IMC ILP32 signed int8 dot products for the original panel-of-32
// weights. Cauchy preflight and split masks apply to the packed kernels.
// The scalar fallbacks handle every remaining input. Align the large load
// and multiply blocks independently from RVC prologues and tails.
.option push
.option rvc
.macro CH8_ENTER extra=0
    addi sp,sp,-96-\extra
    sw ra,48(sp)
    .set save_off,0
    .irp reg,s0,s1,s2,s3,s4,s5,s6,s7,s8,s9,s10,s11
        sw \reg,save_off(sp)
        .set save_off,save_off+4
    .endr
.endm
.macro CH8_LEAVE extra=0
    lw ra,48(sp)
    .set save_off,0
    .irp reg,s0,s1,s2,s3,s4,s5,s6,s7,s8,s9,s10,s11
        lw \reg,save_off(sp)
        .set save_off,save_off+4
    .endr
    addi sp,sp,96+\extra
    ret
.endm
.macro CH8_CLEAR
    .irp reg,a0,a1,a2,a3,a4,a5,a6,a7,s0,s1,s2,s3,s4,s5,s6,s7
        li \reg,0
    .endr
.endm
.macro CH8_STORE base,off,r0,r1,r2,r3,r4,r5,r6,r7
    sw \r0,\off+0(\base)
    sw \r1,\off+4(\base)
    sw \r2,\off+8(\base)
    sw \r3,\off+12(\base)
    sw \r4,\off+16(\base)
    sw \r5,\off+20(\base)
    sw \r6,\off+24(\base)
    sw \r7,\off+28(\base)
.endm
.macro CH8_PAIR off,xa,xb,ya,yb
    lb t2,\off(s10)
    lb t3,\off+4(s10)
    mul t4,t0,t2
    mul t5,t1,t2
    mul t6,t0,t3
    mul t2,t1,t3
    add \xa,\xa,t4
    add \ya,\ya,t5
    add \xb,\xb,t6
    add \yb,\yb,t2
.endm
// 16 adjacent output frequencies. Input is a prescaled signed Q vector,
// coefficients are row-major signed bytes. Tail columns use scalar C++.
.macro CH8_BAND off,r0,r1,r2,r3
    lb t1,\off(s10)
    lb t2,\off+1(s10)
    lb t3,\off+2(s10)
    lb t4,\off+3(s10)
    mul t1,t0,t1
    mul t2,t0,t2
    mul t3,t0,t3
    mul t4,t0,t4
    add \r0,\r0,t1
    add \r1,\r1,t2
    add \r2,\r2,t3
    add \r3,\r3,t4
.endm
.section .text.ch8_filter16,"ax",@progbits
.p2align 2
.global ch8_filter16
.type ch8_filter16,@function
// a0=out, a1=matrix, a2=row, a3=rows>0, a4=stride>=16.
ch8_filter16:
    mv a5,a4
.global ch8_filter_span
.type ch8_filter_span,@function
// a5 = width (16..stride), rounded down to complete 16-column tiles
ch8_filter_span:
    CH8_ENTER
    slli a3,a3,2
    add ra,a2,a3
    mv s11,a4
    andi a5,a5,-16
    add s9,a1,a5
    sw a0,52(sp)
    sw a2,60(sp)
    sw a1,68(sp)
.Lfilter_tile:
    lw s8,60(sp)
    lw s10,68(sp)
    CH8_CLEAR
.Lfilter_k:
    lw t0,0(s8)
    CH8_BAND 0,a0,a1,a2,a3
    CH8_BAND 4,a4,a5,a6,a7
    CH8_BAND 8,s0,s1,s2,s3
    CH8_BAND 12,s4,s5,s6,s7
    addi s8,s8,4
    add s10,s10,s11
    bne s8,ra,.Lfilter_k
    lw t0,52(sp)
    lw t2,68(sp)
    CH8_STORE t0,0,a0,a1,a2,a3,a4,a5,a6,a7
    CH8_STORE t0,32,s0,s1,s2,s3,s4,s5,s6,s7
    addi t0,t0,64
    addi t2,t2,16
    sw t0,52(sp)
    sw t2,68(sp)
    bne t2,s9,.Lfilter_tile
    CH8_LEAVE
.size ch8_filter_span,.-ch8_filter_span
.size ch8_filter16,.-ch8_filter16
#ifdef ESP_PLATFORM
.section .iram1.ch8_dot,"ax",@progbits
#else
.section .text.ch8_dot,"ax",@progbits
#endif
.macro CH8_ONE off,r0,r1,r2,r3
    lb t1,\off(s10)
    lb t2,\off+4(s10)
    lb t3,\off+8(s10)
    lb t4,\off+12(s10)
    mul t1,t0,t1
    mul t2,t0,t2
    mul t3,t0,t3
    mul t4,t0,t4
    add \r0,\r0,t1
    add \r1,\r1,t2
    add \r2,\r2,t3
    add \r3,\r3,t4
.endm

.p2align 2
.global ch8_single16
.type ch8_single16,@function
// a0=a, a1=x, a2=w, a3=k (multiple of 4), a4=n (multiple of 16).
ch8_single16:
    CH8_ENTER
    slli s11,a4,2
    add ra,a1,a3
    add s9,a0,s11
    sw a0,52(sp)
    sw a1,60(sp)
    sw a2,68(sp)
.Lsingle_tile:
    lw s8,60(sp)
    lw s10,68(sp)
    CH8_CLEAR
.p2align 2
.Lsingle_k:
    .irp i,0,1,2,3
        lb t0,\i(s8)
        CH8_ONE \i+0,a0,a1,a2,a3
        CH8_ONE \i+16,a4,a5,a6,a7
        CH8_ONE \i+32,s0,s1,s2,s3
        CH8_ONE \i+48,s4,s5,s6,s7
    .endr
    addi s8,s8,4
    add s10,s10,s11
    bne s8,ra,.Lsingle_k
    lw t0,52(sp)
    lw t2,68(sp)
    CH8_STORE t0,0,a0,a1,a2,a3,a4,a5,a6,a7
    CH8_STORE t0,32,s0,s1,s2,s3,s4,s5,s6,s7
    addi t0,t0,64
    addi t2,t2,64
    sw t0,52(sp)
    sw t2,68(sp)
    bne t0,s9,.Lsingle_tile
    CH8_LEAVE
.size ch8_single16,.-ch8_single16
// Original narrow row ABI. Both 2-row kernels share their multiply loop.
.p2align 2
.global ch8_pair8,ch8_pair8_add
.type ch8_pair8,@function
.type ch8_pair8_add,@function
ch8_pair8:
    li t6,0
    j .Lpair_common
ch8_pair8_add:
    li t6,1
.Lpair_common:
    CH8_ENTER
    sw t6,76(sp)
    slli s11,a6,2
    add ra,a2,a5
    add a6,a0,s11
    sw a0,52(sp)
    sw a1,56(sp)
    sw a2,60(sp)
    sw a3,64(sp)
    sw a4,68(sp)
    sw a6,72(sp)
.Lpair_tile:
    lw t6,76(sp)
    lw s8,60(sp)
    lw s9,64(sp)
    lw s10,68(sp)
    beqz t6,.Lpair_init
    lw t0,52(sp)
    lw t1,56(sp)
    .set load_off,0
    .irp reg,a0,a1,a2,a3,a4,a5,a6,a7
        lw \reg,load_off(t0)
        .set load_off,load_off+4
    .endr
    .set load_off,0
    .irp reg,s0,s1,s2,s3,s4,s5,s6,s7
        lw \reg,load_off(t1)
        .set load_off,load_off+4
    .endr
    j .Lpair_k
.Lpair_init:
    CH8_CLEAR
.p2align 2
.Lpair_k:
    .irp i,0,1,2,3
        lb t0,\i(s8)
        lb t1,\i(s9)
        CH8_PAIR \i+0,a0,a1,s0,s1
        CH8_PAIR \i+8,a2,a3,s2,s3
        CH8_PAIR \i+16,a4,a5,s4,s5
        CH8_PAIR \i+24,a6,a7,s6,s7
    .endr
    addi s8,s8,4
    addi s9,s9,4
    add s10,s10,s11
    bne s8,ra,.Lpair_k
    lw t0,52(sp)
    lw t1,56(sp)
    lw t2,68(sp)
    lw t3,72(sp)
    CH8_STORE t0,0,a0,a1,a2,a3,a4,a5,a6,a7
    CH8_STORE t1,0,s0,s1,s2,s3,s4,s5,s6,s7
    addi t0,t0,32
    addi t1,t1,32
    addi t2,t2,32
    sw t0,52(sp)
    sw t1,56(sp)
    sw t2,68(sp)
    bne t0,t3,.Lpair_tile
    CH8_LEAVE
.size ch8_pair8,.-ch8_pair8
.size ch8_pair8_add,.-ch8_pair8_add
// Two packed temporal rows. Gather all four weight pointers once per
// group so the same loop handles all 16, 24 and 32-column panels.
.macro P4 base,d,x0,x1,x2,x3
    lb t1,\d+0(\base)
    lb t2,\d+1(\base)
    lb t3,\d+2(\base)
    lb t4,\d+3(\base)
    mul t1,t1,\x0
    mul t2,t2,\x1
    mul t3,t3,\x2
    mul t4,t4,\x3
    add t1,t1,t2
    add t3,t3,t4
    add t1,t1,t3
    add t0,t0,t1
.endm
.macro POUT d
    lw t1,\d(s8)
    lw t2,\d(s9)
    sra t3,t0,t6
    add t1,t1,t0
    add t2,t2,t3
    sw t1,\d(s8)
    sw t2,\d(s9)
.endm
.macro P16 d
    .option push
    .option norvc
    lw t0,76(sp)
    .option pop
    P4 s10,\d,a0,a1,a2,a3
    P4 s11,\d,a4,a5,a6,a7
    P4 ra,\d,s0,s1,s2,s3
    P4 t5,\d,s4,s5,s6,s7
    POUT \d
.endm
.macro P8X2 d
    .option push
    .option norvc
    lw t0,76(sp)
    .option pop
    P4 s10,\d,a0,a1,a2,a3
    P4 s11,\d,a4,a5,a6,a7
    sra t3,t0,t6
    lw t4,\d(s8)
    lw t2,\d(s9)
    add t4,t4,t0
    add t2,t2,t3
    sw t4,\d(s8)
    sw t2,\d(s9)
    .option push
    .option norvc
    lw t0,76(sp)
    .option pop
    P4 ra,\d,s0,s1,s2,s3
    P4 t5,\d,s4,s5,s6,s7
    POUT \d
.endm
.macro PENTRY fname,stride,shift
.global \fname
.type \fname,@function
\fname:
    li a6,\stride
    li t6,\shift
    j .LPenter
.endm
.p2align 2
PENTRY ch8_dual16_32,128,17
PENTRY ch8_dual16_24,96,17
PENTRY ch8_dual16_16,64,17
PENTRY ch8_raw16_32,128,16
PENTRY ch8_raw16_24,96,16
PENTRY ch8_raw16_16,64,16
.LPenter:
    CH8_ENTER
    sw a0,52(sp)
    sw a1,56(sp)
    sw a4,64(sp)
    sw a5,68(sp)
    sw a6,72(sp)
    li t0,1
    sll t0,t0,t6
    srli t0,t0,1
    sw t0,76(sp)
    mv t0,a2
    mv s10,a3
.LPnext:
    andi t1,a4,1
    beqz t1,.LPskip
    lw s8,52(sp)
    lw s9,56(sp)
    add s11,s10,a6
    add ra,s11,a6
    add t5,ra,a6
    sw s11,80(sp)
    sw t0,60(sp)
    andi t1,a5,1
    .set p16i,0
    .irp dest,a0,a1,a2,a3,a4,a5,a6,a7,s0,s1,s2,s3,s4,s5,s6,s7
        lw \dest,p16i(t0)
        .set p16i,p16i+4
    .endr
    bnez t1,.LPsplit
.p2align 2
.LPpacked:
    P16 0
    P16 4
    P16 8
    P16 12
    lw t1,80(sp)
    addi s8,s8,16
    addi s9,s9,16
    addi s10,s10,16
    addi s11,s11,16
    addi ra,ra,16
    addi t5,t5,16
    bne s10,t1,.LPpacked
    j .LPdone
.p2align 2
.LPsplit:
    P8X2 0
    P8X2 4
    lw t1,80(sp)
    addi s8,s8,8
    addi s9,s9,8
    addi s10,s10,8
    addi s11,s11,8
    addi ra,ra,8
    addi t5,t5,8
    bne s10,t1,.LPsplit
.LPdone:
    lw a6,72(sp)
    lw a4,64(sp)
    lw a5,68(sp)
    lw t0,60(sp)
    sub s10,s10,a6
.LPskip:
    slli t1,a6,2
    addi t0,t0,64
    srli a4,a4,1
    srli a5,a5,1
    add s10,s10,t1
    sw a4,64(sp)
    sw a5,68(sp)
    bnez a4,.LPnext
    CH8_LEAVE
// Four frames. Midpoint fold only when requested by the caller's
// bounds check. Either pair may have its own raw or delta encoding.
.macro QFOLD d,reg,shift
    lw t0,\d(s11)
    lw t1,\d+128(s11)
    sra t6,\reg,\shift
    add t0,t0,\reg
    add t1,t1,t6
    sw t0,\d(s11)
    sw t1,\d+128(s11)
.endm
.macro QFOLD0
    .option push
    .option norvc
    lw t2,60(sp)
    .option pop
    .set qslot,0
    .irp reg,a0,a1,a2,a3,a4,a5,a6,a7
        QFOLD qslot,\reg,t2
        .set qslot,qslot+4
    .endr
.endm
.macro QFOLD1
    .option push
    .option norvc
    lw t3,64(sp)
    .option pop
    .set qslot,256
    .irp reg,s0,s1,s2,s3,s4,s5,s6,s7
        QFOLD qslot,\reg,t3
        .set qslot,qslot+4
    .endr
.endm
.macro QB0
    lw t4,68(sp)
    .irp reg,a0,a1,a2,a3,a4,a5,a6,a7
        mv \reg,t4
    .endr
.endm
.macro QB1
    lw t5,72(sp)
    .irp reg,s0,s1,s2,s3,s4,s5,s6,s7
        mv \reg,t5
    .endr
.endm
// Seed the packed sums with tap zero plus the pair's rounding bias.
// 16 moves disappear. All multiplies and additions remain modulo 2^32.
.macro QSEED off,xa,xb,ya,yb
    lb t2,\off(s10)
    lb t3,\off+4(s10)
    mul \xa,t0,t2
    mul \ya,t1,t2
    mul \xb,t0,t3
    mul \yb,t1,t3
    add \xa,\xa,t4
    add \ya,\ya,t5
    add \xb,\xb,t4
    add \yb,\yb,t5
.endm
.macro QTAPS start,mid=0
    .irp tap,0,1,2,3
        lw t0,\start+\tap*4(s8)
        lw t1,\start+\tap*4(s9)
        .if \start+\tap+\mid
            CH8_PAIR \tap,a0,a1,s0,s1
            CH8_PAIR \tap+8,a2,a3,s2,s3
            CH8_PAIR \tap+16,a4,a5,s4,s5
            CH8_PAIR \tap+24,a6,a7,s6,s7
        .else
            QSEED 0,a0,a1,s0,s1
            QSEED 8,a2,a3,s2,s3
            QSEED 16,a4,a5,s4,s5
            QSEED 24,a6,a7,s6,s7
        .endif
    .endr
.endm
.macro QENTRY fname,stride,fixed=0,half=0
.global \fname
.type \fname,@function
\fname:
    li a7,\stride
    .if \fixed
        li a5,17
        li a6,17
    .endif
    .if \half
        mv t0,a4
        mv t1,a4
    .else
        li t0,0
        li t1,0
    .endif
    j .LQenter
.endm
.p2align 2
#ifndef CH8_C3_MIXED
QENTRY ch8_quad16_32,128,1
QENTRY ch8_quad16_24,96,1
QENTRY ch8_quadflex_32,128
QENTRY ch8_quadflex_24,96
QENTRY ch8_quadflex_16,64
QENTRY ch8_quadhalf_32,128,0,1
QENTRY ch8_quadhalf_24,96,0,1
QENTRY ch8_quadhalf_16,64,0,1
#endif
// Optional all-in-one entry. a5/a6 combine split masks at bit 8
// and above with the per-pair shift below. a7 holds n*4.
// A limit of 160 taps means at most 10 groups, within each 16-bit mask.
.global ch8_quad_mixed
.type ch8_quad_mixed,@function
ch8_quad_mixed:
    srli t0,a5,8
    srli t1,a6,8
.LQenter:
    CH8_ENTER 32
    // Bit 31 is reserved for the C++ fused path. Its two masks match,
    // with a full unsplit first group and at least one further group.
    sw zero,104(sp)
    bgez a4,.LQsetup
    lw t2,0(a0)
    lw t3,256(a0)
    slli a4,a4,1
    srli a4,a4,1
    sw t2,96(sp)
    sw t3,100(sp)
    li t2,-1
    sw t2,104(sp)
.LQsetup:
    // Bits 20..29 request folds after four and twelve taps.
    srli t2,a5,20
    srli t3,a6,20
    andi t0,t0,1023
    slli t3,t3,16
    or t2,t2,t3
    sw t2,112(sp)
    sw a0,52(sp)
    mv s8,a1
    mv s9,a2
    mv s10,a3
    mv ra,a7
    sw a4,56(sp)
    sw a5,60(sp)
    sw a6,64(sp)
    slli t1,t1,16
    or t0,t0,t1
    sw t0,76(sp)
    li t1,65537
    sw t1,80(sp)
    li t0,1
    addi a5,a5,-1
    addi a6,a6,-1
    sll t1,t0,a5
    sll t2,t0,a6
    sw t1,68(sp)
    sw t2,72(sp)
    slli t1,ra,2
    sub t1,t1,ra
    sw t1,88(sp)
.LQnext:
    andi t1,a4,1
    beqz t1,.LQskip
    lw t2,76(sp)
    lw t3,80(sp)
    lw s11,52(sp)
    and t2,t2,t3
    sw t2,84(sp)
    lw t4,112(sp)
    lw t0,104(sp)
    and t4,t4,t3
    // Negative first, zero intermediate or conventional, positive last.
    addi t1,a4,-1
    seqz t1,t1
    and t1,t1,t0
    srai t3,t0,31
    andi t0,t0,1
    or t1,t1,t3
    sw t0,104(sp)
    sw t1,108(sp)
    add t1,s11,ra
    sw t1,92(sp)
    bnez t4,.LQquarter
.p2align 2
.LQtile:
    lw t4,68(sp)
    lw t5,72(sp)
    QTAPS 0
    .option push
    .option norvc
    add s10,s10,ra
    .option pop
    QTAPS 16
    .option push
    .option norvc
    lw t4,84(sp)
    add s10,s10,ra
    .option pop
    bnez t4,.LQsplit
.p2align 2
.LQtail:
    QTAPS 32
    .option push
    .option norvc
    add s10,s10,ra
    .option pop
    QTAPS 48
    lw t4,108(sp)
    lw t5,92(sp)
    bnez t4,.LQspecial
    QFOLD0
    QFOLD1
.LQadvance:
    lw t4,88(sp)
    addi s10,s10,32
    addi s11,s11,32
    sub s10,s10,t4
    bne s11,t5,.LQtile
    sub s10,s10,ra
.LQskip:
    lw t0,112(sp)
    lw a4,56(sp)
    lw a5,76(sp)
    srli t0,t0,1
    sw t0,112(sp)
    slli a7,ra,2
    addi s8,s8,64
    addi s9,s9,64
    add s10,s10,a7
    srli a4,a4,1
    srli a5,a5,1
    sw a4,56(sp)
    sw a5,76(sp)
    bnez a4,.LQnext
    CH8_LEAVE 32
.p2align 2
.LQsplit:
    srli t5,t4,16
    andi t4,t4,1
    beqz t4,.LQsecond
    QFOLD0
    QB0
.p2align 2
.LQsecond:
    beqz t5,.LQtail
    QFOLD1
    QB1
    j .LQtail
// The first group includes all rounding corrections in the low sum.
// The final group decodes both exact results before storing them.
.macro QSTART d,reg
    sra t6,\reg,t2
    add \reg,\reg,t3
    sw \reg,\d(s11)
    sw t6,\d+128(s11)
.endm
.macro QFINAL d,reg
    lw t0,\d(s11)
    lw t1,\d+128(s11)
    sra t6,\reg,t2
    add t0,t0,\reg
    add t1,t1,t6
    sll t6,t1,t2
    sub t0,t0,t6
    and t6,t0,t3
    add t1,t1,t6
    sw t0,\d(s11)
    sw t1,\d+128(s11)
.endm
.macro QEDGE op
    lw t2,60(sp)
    .ifc \op,QFINAL
        andi t3,t2,1
        neg t3,t3
    .else
        lw t3,96(sp)
    .endif
    .set qslot,0
    .irp reg,a0,a1,a2,a3,a4,a5,a6,a7
        \op qslot,\reg
        .set qslot,qslot+4
    .endr
    lw t2,64(sp)
    .ifc \op,QFINAL
        andi t3,t2,1
        neg t3,t3
    .else
        lw t3,100(sp)
    .endif
    .set qslot,256
    .irp reg,s0,s1,s2,s3,s4,s5,s6,s7
        \op qslot,\reg
        .set qslot,qslot+4
    .endr
.endm
.p2align 2
.LQspecial:
    bgtz t4,.LQlast
    QEDGE QSTART
    j .LQadvance
.p2align 2
.LQlast:
    QEDGE QFINAL
    j .LQadvance
// Only the rare rescue groups take this extra loop.
.p2align 2
.LQquarter:
    sw t4,116(sp)
    addi t0,s8,64
    sw t0,120(sp)
    addi t0,s8,32
    sw t0,124(sp)
.LQquarter_tile:
    QB0
    QB1
.p2align 2
.LQquarter_k:
    QTAPS 0,1
    lw t0,120(sp)
    lw t1,124(sp)
    addi s8,s8,16
    addi s9,s9,16
    add s10,s10,ra
    lw t4,116(sp)
    beq s8,t0,.LQquarter_done
    bne s8,t1,.LQquarter_fold
    lw t4,84(sp)
.LQquarter_fold:
    srli t5,t4,16
    andi t4,t4,1
    beqz t4,.LQquarter_second
    QFOLD0
    QB0
.LQquarter_second:
    beqz t5,.LQquarter_k
    QFOLD1
    QB1
    j .LQquarter_k
.p2align 2
.LQquarter_done:
    QFOLD0
    QFOLD1
    lw t4,88(sp)
    lw t5,92(sp)
    addi s8,s8,-64
    addi s9,s9,-64
    addi s10,s10,32
    addi s11,s11,32
    sub s10,s10,t4
    sub s10,s10,ra
    bne s11,t5,.LQquarter_tile
    sub s10,s10,ra
    j .LQskip
.size ch8_quad_mixed,.-ch8_quad_mixed
.option pop

// Eight rows by four columns. s8 points to packed row pair 1.
// 4 signed loads of w + 4 packed loads per 16 mul instead of 8 + 2.
// Keep only the model's 32-column panels and dense checked groups here.
.option push
.option rvc
#ifdef ESP_PLATFORM
.section .iram1.ch8_dot,"ax",@progbits
#else
.section .text.ch8_dot,"ax",@progbits
#endif
.macro OCOL v,r0,r1,r2,r3,first

    .if \first
        mul \r0,t0,\v
        mul \r1,t1,\v
        mul \r2,t2,\v
        mul \r3,t3,\v
    .else
        mul t5,t0,\v
        mul t6,t1,\v
        add \r0,\r0,t5
        add \r1,\r1,t6
        mul t5,t2,\v
        mul t6,t3,\v
        add \r2,\r2,t5
        add \r3,\r3,t6
    .endif
.endm
.macro OTAPS head
    .irp m,0,1,2,3,4,5,6,7
        .set ii,\head+\m
        .set ix,ii*4
        .set iw,(ii/4)*128+(ii%4)
        lw t0,ix-764(s8)
        lw t1,ix(s8)
        lw t2,ix+764(s8)
        lw t3,ix+1528(s8)
        lb t4,iw(s9)
        lb ra,iw+4(s9)
        OCOL t4,a0,a4,s0,s4,!ii
        lb t4,iw+8(s9)
        OCOL ra,a1,a5,s1,s5,!ii
        lb ra,iw+12(s9)
        OCOL t4,a2,a6,s2,s6,!ii
        OCOL ra,a3,a7,s3,s7,!ii
    .endr
.endm
.macro OBIAS v,r0,r1,r2,r3
    add \r0,\r0,\v
    add \r1,\r1,\v
    add \r2,\r2,\v
    add \r3,\r3,\v
.endm
.macro OLANE op,d,reg
    .ifc \op,first
        sra t6,\reg,t2
        add \reg,\reg,t3
        sw \reg,\d(s10)
        sw t6,\d+128(s10)
    .else
        lw t0,\d(s10)
        lw t1,\d+128(s10)
        sra t6,\reg,t2
        add t0,t0,\reg
        add t1,t1,t6
        .ifc \op,last
            sll t6,t1,t2
            sub t0,t0,t6
            and t6,t0,t3
            add t1,t1,t6
        .endif
        sw t0,\d(s10)
        sw t1,\d+128(s10)
    .endif
.endm
.macro OROW op,i,r0,r1,r2,r3
    lw t2,52+4*\i(sp)
    .ifc \op,last
        andi t3,t2,1
        neg t3,t3
    .endif
    .ifc \op,first
        lw t3,84+4*\i(sp)
    .endif
    OLANE \op,\i*256,\r0
    OLANE \op,\i*256+4,\r1
    OLANE \op,\i*256+8,\r2
    OLANE \op,\i*256+12,\r3
.endm
.macro OALL op
    OROW \op,0,a0,a1,a2,a3
    OROW \op,1,a4,a5,a6,a7
    OROW \op,2,s0,s1,s2,s3
    OROW \op,3,s4,s5,s6,s7
.endm
.p2align 2
.global ch8_oct32
.type ch8_oct32,@function
ch8_oct32:
    // a0 out, a1 plans, a2 weights, a3 groups, a4 split map,
    // a5..a7 and arg8: per-pair right shift + (fold count << 8).
    CH8_ENTER 32
    lw t6,128(sp)
    mv s10,a0
    addi s8,a1,764
    mv s9,a2
    addi s11,a0,128
    sw a3,100(sp)
    sw a4,104(sp)
    li t0,-1
    sw t0,108(sp)
    .set ch,0
    .irp reg,a5,a6,a7,t6
        sw \reg,52+ch(sp)
        li t1,1
        addi t2,\reg,-1
        sll t1,t1,t2
        srli t2,\reg,8
        sw t1,68+ch(sp)
        mul t2,t2,t1
        neg t2,t2
        sw t2,84+ch(sp)
        .set ch,ch+4
    .endr
    lw t2,0(a4)
    addi a4,a4,4
    sw a4,104(sp)
    sw t2,112(sp)
.p2align 2
.LOt:
    OTAPS 0
    lw t4,68(sp)
    lw t5,72(sp)
    OBIAS t4,a0,a1,a2,a3
    lw t4,76(sp)
    OBIAS t5,a4,a5,a6,a7
    lw t5,80(sp)
    OBIAS t4,s0,s1,s2,s3
    lw ra,112(sp)
    OBIAS t5,s4,s5,s6,s7
    bnez ra,.LOsplit
.p2align 2
.LOt2:
    OTAPS 8
    lw t5,112(sp)
    lw t4,108(sp)
    bltz t5,.LOmid
    bnez t4,.LOedge
.LOmid:
    OALL mid
.LOstep:
    addi s9,s9,16
    addi s10,s10,16
    bne s10,s11,.LOt
    lw t0,100(sp)
    lw t1,104(sp)
    addi s10,s10,-128
    addi s9,s9,384
    addi s8,s8,64
    addi t0,t0,-1
    beqz t0,.LOend
    lw ra,0(t1)
    sw ra,112(sp)
    addi t1,t1,4
    sw t0,100(sp)
    sw t1,104(sp)
    addi t0,t0,-1
    seqz t0,t0
    sw t0,108(sp)
    j .LOt
.LOend:
    CH8_LEAVE 32
.LOedge:
    bgtz t4,.LOlast
    OALL first
    j .LOstep
.LOlast:
    OALL last
    j .LOstep
.LOsplit:
    bltz ra,.LOsplitFirst
.macro OSPLIT i,r0,r1,r2,r3
    andi t5,ra,(1<<\i)
    beqz t5,1f
    OROW mid,\i,\r0,\r1,\r2,\r3
    lw t4,68+4*\i(sp)
    mv \r0,t4
    mv \r1,t4
    mv \r2,t4
    mv \r3,t4
1:
.endm
    OSPLIT 0,a0,a1,a2,a3
    OSPLIT 1,a4,a5,a6,a7
    OSPLIT 2,s0,s1,s2,s3
    OSPLIT 3,s4,s5,s6,s7
    j .LOt2
.LOsplitFirst:
    OALL first
    .set pi,0
    .irp h,a0,a4,s0,s4
        lw \h,68+pi(sp)
        .set pi,pi+4
    .endr
    .irp reg,a1,a2,a3
        mv \reg,a0
    .endr
    .irp reg,a5,a6,a7
        mv \reg,a4
    .endr
    .irp reg,s1,s2,s3
        mv \reg,s0
    .endr
    .irp reg,s5,s6,s7
        mv \reg,s4
    .endr
    j .LOt2
.size ch8_oct32,.-ch8_oct32
.option pop
