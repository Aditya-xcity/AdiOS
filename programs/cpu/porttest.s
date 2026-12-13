; Port test for the application ports (docs/APPS.md): defines a glyph, draws "HI" + the glyph, flushes, then prints every key it receives.
; Enter (13) ends it. Used by tools/appdev.py; the console lines are the evidence (the LCD itself cannot be read back).
        .org 0x0100
        LDI A, 0x81             ; define glyph 1
        OUT 8
        LDI A, 0x15
        OUT 8
        LDI A, 0x0A
        OUT 8
        LDI A, 0x15
        OUT 8
        LDI A, 0x0A
        OUT 8
        LDI A, 0x15
        OUT 8
        LDI A, 0x0A
        OUT 8
        LDI A, 0x15
        OUT 8
        LDI A, 0x0A
        OUT 8
        LDI A, 0
        OUT 10                  ; clear
        LDI A, 'H'
        OUT 6
        LDI A, 'I'
        OUT 6
        LDI A, 1
        OUT 6                   ; custom character 1
        LDI A, 0
        OUT 7                   ; flush
        LDI A, 1
        OUT 1                   ; console: "1" = the drawing is done
loop:   LDI A, 2
        OUT 4                   ; sleep 20 ms
        IN 2
        CPI 0
        JZ loop
        CPI 13
        JZ done
        OUT 1                   ; print the key code
        JMP loop
done:   LDI A, 99
        OUT 1
        HLT
