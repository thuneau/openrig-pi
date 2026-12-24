/* The factory NAM capture, as the pedal's boot loader provides it. */
    .section .rodata.pi_default_namb, "a"
    .balign 16
    .global pi_default_namb
pi_default_namb:
    .incbin "deps/tone3000-embedded/weights/a2lite.namb"
    .section .note.GNU-stack,"",%progbits
