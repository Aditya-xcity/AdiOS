; Pong against the Arduino, 16x4 logical grid on the 16x2 LCD (AdiCPU-8 application, see docs/APPS.md).
; You are the left paddle (two sub-rows tall): Up/Down move it. The computer paddle is on the right and reacts every other step,
; so it can be beaten. First to 5 wins; Enter plays again.
; Layout matters here: every instruction fetch goes through the 4-6 frame page cache of the Arduino (a miss costs ~3 ms), so the code that
; runs every frame (loop, keys, ball, cpu, draw, paddle) is contiguous and kept small, and the once-only code (setup, serve, glyph upload,
; game over) comes after it. Cells use the 8 combination glyphs (top*3 + bottom - 1; 1 = paddle, 2 = ball), uploaded once.
        .equ KUP, 0x10
        .equ KDN, 0x0E
        .equ KENT, 0x0D
        .org 0x0100
        JMP init
; ---- every frame -------------------------------------------------------------------------------------------------------------
loop:   IN 2                    ; keys: Up / Down move the paddle (rows 0..2), anything else is ignored
        CPI 0
        JZ moved
        CPI KUP
        JZ kup
        CPI KDN
        JNZ loop
        LDA py
        CPI 2
        JNC loop
        ADI 1
        JMP kset
kup:    LDA py
        CPI 0
        JZ loop
        SUI 1
kset:   STA py
        JMP loop
moved:  LDA dy                  ; ball, vertical: 0 = up, 1 = down, bounce at rows 0 and 3
        CPI 0
        JZ bup
        LDA by
        CPI 3
        JZ bfu
        ADI 1
        JMP bys
bfu:    LDI A, 0
        STA dy
        LDI A, 2
        JMP bys
bup:    LDA by
        CPI 0
        JZ bfd
        SUI 1
        JMP bys
bfd:    LDI A, 1
        STA dy
bys:    STA by
        LDA dx                  ; horizontal: 0 = left, 1 = right
        CPI 0
        LDA bx
        JZ bl
        ADI 1
        STA bx
        CPI 15                  ; reached the computer's column
        JNZ cpu
        LDA cy
        CALL covers
        JZ pscored
        LDI A, 14
        STA bx
        LDI A, 0
        STA dx
        JMP cpu
bl:     SUI 1
        STA bx
        CPI 0                   ; reached the player's column
        JNZ cpu
        LDA py
        CALL covers
        JZ cscored
        LDI A, 1
        STA bx
        STA dx
cpu:    LDA tog                 ; the computer paddle follows the ball every other step
        XRI 1
        STA tog
        CPI 0
        JZ draw
        LDA by
        MOV B, A
        LDA cy
        CMP B                   ; cy - by
        JZ draw
        JNC cup                 ; cy > by: the ball is above the paddle's top row
        ADI 1
        CMP B
        JNC draw                ; cy + 1 >= by: the ball is in the paddle's bottom row
        LDA cy
        ADI 1
        CPI 3
        JNC draw
        STA cy
        JMP draw
cup:    LDA cy
        CPI 0
        JZ draw
        SUI 1
        STA cy
draw:   LDI A, 0                ; clear the cell buffer, redraw the 6 cells that matter, flush (only changes go to the LCD)
        OUT 10
        LDI A, 6
        OUT 5
        LDA pscore
        ADI 48
        OUT 6
        LDI A, 58
        OUT 6
        LDA cscore
        ADI 48
        OUT 6
        LDI B, 0
        LDA py
        CALL paddle
        LDI B, 15
        LDA cy
        CALL paddle
        LDA by                  ; the ball: LCD row = by / 2, glyph 1 (bottom half) or 5 (top half)
        MOV C, A
        SHR
        SHL
        SHL
        SHL
        SHL                     ; (by / 2) * 16
        MOV B, A
        LDA bx
        ADD B
        OUT 5
        MOV A, C
        ANI 1
        JZ btop
        LDI A, 1
        JMP bput
btop:   LDI A, 5
bput:   OUT 6
        LDI A, 0
        OUT 7
        LDA pscore
        CPI 5
        JZ pwin
        LDA cscore
        CPI 5
        JZ cwin
        LDI A, 10
        OUT 4                   ; one step = 100 ms
        JMP loop

paddle: CPI 1                   ; B = column, A = paddle top row (0..2): one or two LCD cells
        JZ pmid
        CPI 0
        MOV A, B
        JZ ptop
        ADI 16
ptop:   OUT 5
        LDI A, 3
        OUT 6
        RET
pmid:   MOV A, B
        OUT 5
        LDI A, 0
        OUT 6
        MOV A, B
        ADI 16
        OUT 5
        LDI A, 2
        OUT 6
        RET

covers: MOV B, A                ; A = paddle top row -> Z clear if the ball's row is one of its two rows
        LDA by
        CMP B
        JC no
        SUB B
        CPI 2
        JC yes
no:     LDI A, 0
        CPI 0                   ; Z set
        RET
yes:    CPI 5                   ; Z clear
        RET

; ---- once-only code ---------------------------------------------------------------------------------------------------------------
pscored: LDA pscore
        ADI 1
        STA pscore
        LDI A, 0
        STA sdx                 ; serve towards the player
        JMP serve
cscored: LDA cscore
        ADI 1
        STA cscore
        LDI A, 1
        STA sdx
serve:  LDI A, 7                ; ball to the centre, random vertical direction, short pause
        STA bx
        LDI A, 1
        STA by
        IN 1
        ANI 1
        STA dy
        LDA sdx
        STA dx
        LDI A, 40
        OUT 4
        JMP draw

init:   LDI A, 0
        STA gn
        LXI gtab
sg:     LDA gn
        ORI 0x80
        OUT 8                   ; start glyph definition for slot gn
        LDI A, 8
        STA gb
sgb:    LDAX
        OUT 8
        INX
        LDA gb
        SUI 1
        STA gb
        JNZ sgb
        LDA gn
        ADI 1
        STA gn
        CPI 8
        JNZ sg
        LDI A, 1
        STA py
        STA cy
        LDI A, 0
        STA pscore
        STA cscore
        STA tog
        STA sdx
        JMP serve

pwin:   LXI t_win
        JMP over
cwin:   LXI t_lose
over:   LDI A, 0
        OUT 10
        OUT 5
puts:   LDAX
        CPI 0
        JZ pend
        OUT 6
        INX
        JMP puts
pend:   LDI A, 16
        OUT 5
        LDA pscore
        ADI 48
        OUT 6
        LDI A, 45
        OUT 6
        LDA cscore
        ADI 48
        OUT 6
        LDI A, 0
        OUT 7
wait:   LDI A, 5
        OUT 4
        IN 2
        CPI KENT
        JNZ wait
        JMP init

t_win:  .db "YOU WIN", 0
t_lose: .db "CPU WINS", 0
gn:     .db 0
gb:     .db 0
py:     .db 1
cy:     .db 1
bx:     .db 7
by:     .db 1
dx:     .db 0
dy:     .db 0
sdx:    .db 0
tog:    .db 0
pscore: .db 0
cscore: .db 0
gtab:   .db 0x00, 0x00, 0x00, 0x00, 0x1F, 0x1F, 0x1F, 0x00
        .db 0x00, 0x00, 0x00, 0x00, 0x04, 0x0E, 0x04, 0x00
        .db 0x1F, 0x1F, 0x1F, 0x00, 0x00, 0x00, 0x00, 0x00
        .db 0x1F, 0x1F, 0x1F, 0x00, 0x1F, 0x1F, 0x1F, 0x00
        .db 0x1F, 0x1F, 0x1F, 0x00, 0x04, 0x0E, 0x04, 0x00
        .db 0x04, 0x0E, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00
        .db 0x04, 0x0E, 0x04, 0x00, 0x1F, 0x1F, 0x1F, 0x00
        .db 0x04, 0x0E, 0x04, 0x00, 0x04, 0x0E, 0x04, 0x00
