; 13 x 11 by repeated addition, prints 143
        .org 0x0100
        LDI A, 0
        LDI B, 13
        LDI C, 11
loop:   ADD B
        DEC C
        JNZ loop
        OUT 1
        HLT
