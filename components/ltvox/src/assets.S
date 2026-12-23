.section .rodata.chotu,"a",@progbits
.balign 64
.global ch8_acoustic,ch8_acoustic_end
ch8_acoustic:
.incbin "u16/acoustic.shared"
ch8_acoustic_end:
.balign 64
.global ch8_vocoder,ch8_vocoder_end
ch8_vocoder:
.incbin "u16/vocoder16.bin"
ch8_vocoder_end:
.balign 64
.global ch8_lex,ch8_lex_end
ch8_lex:
.incbin "speech16.lex"
ch8_lex_end:

// Per-speaker parameters follow the shared assets.
.balign 16
.global ch8_speaker01, ch8_speaker02, ch8_speaker03
ch8_speaker01:
.incbin "u16/01.spk"
ch8_speaker02:
.incbin "u16/02.spk"
ch8_speaker03:
.incbin "u16/03.spk"
