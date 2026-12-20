.section .rodata.chotu,"a",@progbits
.balign 64
.global ch8_acoustic,ch8_acoustic_end
ch8_acoustic:
.incbin "u16/acoustic16.bin"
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
