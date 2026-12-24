/* The factory NAM capture, as the pedal's boot loader provides it. */
    .section .rodata.pi_default_namb, "a"
    .balign 16
    .global pi_default_namb
pi_default_namb:
    .incbin "deps/tone3000-embedded/weights/a2lite.namb"
/* The capture given to the build (CAPTURE=file.nam): 1871 Lite weights, then 12146 Full. May be empty. */
    .balign 16
    .global pi_capture
    .global pi_capture_end
pi_capture:
    .incbin CAPTURE_BIN
pi_capture_end:
    .byte 0
    .section .note.GNU-stack,"",%progbits
