; prints a string from memory with a call, blinks the green LED, sleeps 100 ms
        .org 0x0100
        LXI msg
        CALL puts
        LDI A, 1
        OUT 3
        LDI A, 10
        OUT 4           ; sleep 10 x 10 ms
        LDI A, 0
        OUT 3
        HLT
puts:   LDAX
        CPI 0
        JZ end
        OUT 0
        INX
        JMP puts
end:    RET
msg:    .db "Hello, AdiCPU", 10, 0
