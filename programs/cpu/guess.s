; Number guessing game for the 16x2 LCD (AdiCPU-8 application, see docs/APPS.md).
; The Arduino picks a secret number 1..99. Up/Down change your guess by 1, Left/Right by 10, Enter submits.
; Row 0 shows the title, row 1 shows ">NN" and the answer (TOO HIGH / TOO LOW / YES!). After a win, Enter plays again.
        .equ KUP, 0x10
        .equ KDN, 0x0E
        .equ KLT, 0x02
        .equ KRT, 0x06
        .equ KENT, 0x0D
        .org 0x0100
start:  IN 1                    ; random byte
fold:   CPI 100
        JC folded               ; carry = A < 100
        SUI 100
        JMP fold
folded: CPI 0
        JNZ keep
        LDI A, 1
keep:   STA secret
        LDI A, 50
        STA guess
        LDI A, 0
        STA tries
        STA won
        LXI m_none
        CALL setmsg
again:  CALL draw
wait:   LDI A, 2
        OUT 4                   ; sleep 20 ms between key polls
        IN 2
        CPI 0
        JZ wait
        MOV B, A                ; B = key
        LDA won
        CPI 0
        JZ playing
        MOV A, B                ; after a win only Enter does anything
        CPI KENT
        JZ start
        JMP wait
playing: MOV A, B
        CPI KUP
        JZ up1
        CPI KDN
        JZ dn1
        CPI KRT
        JZ up10
        CPI KLT
        JZ dn10
        CPI KENT
        JZ submit
        JMP wait
up1:    LDA guess
        ADI 1
        JMP capup
up10:   LDA guess
        ADI 10
capup:  CPI 100
        JC store
        LDI A, 99
        JMP store
dn1:    LDA guess
        CPI 2
        JC one                  ; guess < 2: stay at 1
        SUI 1
        JMP store
dn10:   LDA guess
        CPI 11
        JC one
        SUI 10
        JMP store
one:    LDI A, 1
store:  STA guess
        JMP again
submit: LDA tries
        ADI 1
        STA tries
        LDA guess
        MOV B, A
        LDA secret
        CMP B                   ; flags of secret - guess
        JZ win
        JC high                 ; secret < guess
        LXI m_low
        CALL setmsg
        JMP again
high:   LXI m_high
        CALL setmsg
        JMP again
win:    LDI A, 1
        STA won
        LXI m_win
        CALL setmsg
        JMP again

; --- screen ---------------------------------------------------------------------------------------------
draw:   LDI A, 0
        OUT 10                  ; clear the cell buffer
        OUT 5                   ; cursor to row 0, column 0
        LXI t_title
        CALL puts
        LDI A, 16
        OUT 5                   ; row 1
        LDI A, '>'
        OUT 6
        LDA guess
        CALL dec2
        LDI A, ' '
        OUT 6
        LDA msgl
        MOV C, A
        LDA msgh
        MOV B, A
        CALL puts
        LDA won
        CPI 0
        JZ shown
        LDI A, 28               ; row 1, column 12: the number of tries after a win
        OUT 5
        LDI A, 'T'
        OUT 6
        LDA tries
        CALL dec2
shown:  LDI A, 0
        OUT 7                   ; flush: only changed cells go to the LCD
        RET

setmsg: MOV A, C                ; BC = message address -> remember it
        STA msgl
        MOV A, B
        STA msgh
        RET

puts:   LDAX
        CPI 0
        JZ pend
        OUT 6
        INX
        JMP puts
pend:   RET

dec2:   LDI B, 0                ; prints A (0..99) as two digits
tens:   CPI 10
        JC tdone
        SUI 10
        INC B
        JMP tens
tdone:  PUSH A
        MOV A, B
        ADI '0'
        OUT 6
        POP A
        ADI '0'
        OUT 6
        RET

t_title: .db "GUESS 1-99", 0
m_none: .db 0
m_low:  .db "TOO LOW", 0
m_high: .db "TOO HIGH", 0
m_win:  .db "YES!", 0
secret: .db 0
guess:  .db 50
tries:  .db 0
won:    .db 0
msgl:   .db 0
msgh:   .db 0
