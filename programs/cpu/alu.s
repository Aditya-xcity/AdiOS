; exercises ALU, shifts, stack and compare; expected output: 44 200 8 56 199 142 71 72 70 1
        .org 0x0100
        LDI A, 200
        LDI B, 100
        ADD B           ; 44, carry
        OUT 1
        SUB B           ; 200, borrow
        OUT 1
        ANI 0x0F        ; 8
        OUT 1
        ORI 0x30        ; 56
        OUT 1
        XRI 0xFF        ; 199
        OUT 1
        SHL             ; 142
        OUT 1
        SHR             ; 71
        OUT 1
        PUSH A
        LDI A, 0
        POP B
        MOV A, B
        INC A           ; 72
        OUT 1
        DEC A
        DEC A           ; 70
        OUT 1
        CPI 70
        JNZ bad
        LDI A, 1
        OUT 1
        HLT
bad:    LDI A, 99
        OUT 1
        HLT
