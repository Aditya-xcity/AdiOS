; Snake for the 16x2 LCD as a 16x4 logical grid (AdiCPU-8 application, see docs/APPS.md).
; Each LCD cell is split into a top and a bottom sub-cell; each sub-cell is empty (0), snake (1) or food (2), so a cell has
; 3x3 = 9 states: blank, or one of the 8 custom characters (glyph = top*3 + bottom - 1) uploaded at start.
; Arrow keys steer (no reversing), walls and your own body end the game, food grows the snake (up to 32 cells) and speeds the game up.
; Memory: occupancy of the 64 logical cells at 0x8000 (index = row*16 + column), the snake's cells as a 32-entry ring at 0x8040.
; Layout matters (every instruction fetch goes through the Arduino's small page cache): the code that runs every step comes first and
; is kept compact; setup, food, game over and the glyph upload come after it.
        .equ KUP, 0x10
        .equ KDN, 0x0E
        .equ KLT, 0x02
        .equ KRT, 0x06
        .equ KENT, 0x0D
        .org 0x0100
        JMP init
; variables first: they share a cache page with the start of the loop
gn:     .db 0
gb:     .db 0
head:   .db 20
hptr:   .db 2
tptr:   .db 0
dirn:   .db 3
score:  .db 0
newh:   .db 0
ate:    .db 0
tmp:    .db 0
fidx:   .db 0
tidx:   .db 0
otop:   .db 0
obot:   .db 0
pos:    .db 0
; ---- every step ----------------------------------------------------------------------------------------------------------------
loop:   IN 2                    ; the last arrow key in the queue decides, unless it would reverse the snake
        CPI 0
        JZ step
        LDI B, 0
        CPI KUP
        JZ setd
        LDI B, 1
        CPI KDN
        JZ setd
        LDI B, 2
        CPI KLT
        JZ setd
        LDI B, 3
        CPI KRT
        JNZ loop
setd:   LDA dirn
        XRI 1
        CMP B                   ; opposite of the current direction?
        JZ loop
        MOV A, B
        STA dirn
        JMP loop
step:   LDA head                ; new head cell from head and direction (0 up, 1 down, 2 left, 3 right)
        MOV B, A
        LDA dirn
        CPI 0
        JZ nup
        CPI 1
        JZ ndn
        CPI 2
        JZ nlt
        MOV A, B                ; right
        ANI 15
        CPI 15
        JZ dead
        MOV A, B
        ADI 1
        JMP gotn
nup:    MOV A, B
        CPI 16
        JC dead
        SUI 16
        JMP gotn
ndn:    MOV A, B
        CPI 48
        JNC dead
        ADI 16
        JMP gotn
nlt:    MOV A, B
        ANI 15
        JZ dead
        MOV A, B
        SUI 1
gotn:   STA newh
        MOV C, A
        LDI B, 0x80
        LDAX                    ; what is in that cell?
        CPI 2
        JZ eat
        LDI A, 0
        STA ate
tailrm: LDA tptr                ; the tail cell is released first (the head may follow into it)
        ORI 0x40
        MOV C, A
        LDAX
        STA tmp
        MOV C, A
        LDI A, 0
        STAX
        LDA tmp
        CALL drawcell
        LDA tptr
        ADI 1
        ANI 31
        STA tptr
        JMP place
eat:    LDA score               ; the ring holds 32 cells: from score 28 on the snake stops growing (the food is still eaten and replaced)
        CPI 28
        JC grow
        LDI A, 2
        STA ate
        JMP tailrm
grow:   LDI A, 1
        STA ate
place:  LDA newh
        MOV C, A
        LDI B, 0x80
        LDAX
        CPI 1
        JZ dead                 ; ran into itself
        LDI A, 1
        STAX                    ; occupancy of the new head cell
        LDA hptr
        ADI 1
        ANI 31
        STA hptr
        ORI 0x40
        MOV C, A
        LDA newh
        STAX                    ; ring: the new head
        STA head
        CALL drawcell
        LDA ate
        CPI 0
        JZ moved
        LDA score
        ADI 1
        STA score
        CALL food
moved:  LDI A, 0
        OUT 7                   ; flush: only the changed cells go to the LCD
        LDA score               ; delay per step: 150 ms, down to 60 ms
        CPI 18
        JC slow
        LDI A, 18
slow:   SHR
        MOV B, A
        LDI A, 15
        SUB B
        OUT 4
        JMP loop

; ---- draw the LCD cell that holds logical cell A -----------------------------------------------------------------------------
drawcell: ANI 0x2F              ; the top sub-cell of that LCD cell
        STA tidx
        MOV C, A
        LDI B, 0x80
        LDAX
        STA otop
        LDA tidx
        ADI 16
        MOV C, A
        LDAX
        STA obot
        LDA tidx
        ANI 0x20
        SHR                     ; LCD row * 16
        STA pos
        LDA tidx
        ANI 15
        MOV B, A
        LDA pos
        ADD B
        OUT 5                   ; cursor = row * 16 + column
        LDA otop
        MOV B, A
        ADD B
        ADD B                   ; 3 * top
        MOV B, A
        LDA obot
        ADD B                   ; 3 * top + bottom
        CPI 0
        JZ blank
        SUI 1
        OUT 6
        RET
blank:  LDI A, 32
        OUT 6
        RET

; ---- once-only and rare code ---------------------------------------------------------------------------------------------------
food:   IN 1                    ; food on a random free cell
        ANI 63
        STA fidx
        MOV C, A
        LDI B, 0x80
        LDAX
        CPI 0
        JNZ food
        LDI A, 2
        STAX
        LDA fidx
        JMP drawcell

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
        LDI B, 0x80             ; clear the occupancy table
        LDI C, 0
clr:    LDI A, 0
        STAX
        INC C
        MOV A, C
        CPI 64
        JNZ clr
        LXI 0x8040              ; the snake starts as three cells in logical row 1 heading right: 18, 19, 20
        LDI A, 18
        STAX
        INX
        LDI A, 19
        STAX
        INX
        LDI A, 20
        STAX
        LXI 0x8012
        LDI A, 1
        STAX
        INX
        STAX
        INX
        STAX
        LDI A, 0
        STA tptr
        STA score
        LDI A, 2
        STA hptr
        LDI A, 20
        STA head
        LDI A, 3
        STA dirn
        LDI A, 0
        OUT 10                  ; clear the cell buffer
        LDI A, 18
        CALL drawcell
        LDI A, 19
        CALL drawcell
        LDI A, 20
        CALL drawcell
        CALL food
        LDI A, 0
        OUT 7
        JMP loop

dead:   LDI A, 0
        OUT 10
        LXI t_over
        CALL puts
        LDI A, 16
        OUT 5
        LXI t_score
        CALL puts
        LDA score
        LDI B, 0                ; two digits
tens:   CPI 10
        JC tdone
        SUI 10
        INC B
        JMP tens
tdone:  PUSH A
        MOV A, B
        ADI 48
        OUT 6
        POP A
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

puts:   LDAX
        CPI 0
        JZ pend
        OUT 6
        INX
        JMP puts
pend:   RET

t_over: .db "GAME OVER", 0
t_score: .db "SCORE ", 0
gtab:   .db 0x00, 0x00, 0x00, 0x00, 0x1F, 0x1F, 0x1F, 0x00      ; (empty, snake)
        .db 0x00, 0x00, 0x00, 0x00, 0x04, 0x0E, 0x04, 0x00      ; (empty, food)
        .db 0x1F, 0x1F, 0x1F, 0x00, 0x00, 0x00, 0x00, 0x00      ; (snake, empty)
        .db 0x1F, 0x1F, 0x1F, 0x00, 0x1F, 0x1F, 0x1F, 0x00      ; (snake, snake)
        .db 0x1F, 0x1F, 0x1F, 0x00, 0x04, 0x0E, 0x04, 0x00      ; (snake, food)
        .db 0x04, 0x0E, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00      ; (food, empty)
        .db 0x04, 0x0E, 0x04, 0x00, 0x1F, 0x1F, 0x1F, 0x00      ; (food, snake)
        .db 0x04, 0x0E, 0x04, 0x00, 0x04, 0x0E, 0x04, 0x00      ; (food, food)
