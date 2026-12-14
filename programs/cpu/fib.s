; Fibonacci numbers up to 233, one per line. (A,B) = (current, previous)
        .org 0x0100
        LDI A, 0
        LDI B, 1
next:   OUT 1
        MOV C, A        ; remember the current number
        ADD B           ; A = current + previous (carry set past 255)
        JC done
        MOV B, C        ; previous = old current
        JMP next
done:   HLT
