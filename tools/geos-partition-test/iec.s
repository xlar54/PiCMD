; Read-only CMD G-P transaction, using GEOS's I/O bracketing and the
; Commodore KERNAL serial primitives, as Wheels's partition browser does.
; No OPEN/CLOSE channel tables are altered. Maximum 64 response bytes.
.export _gp_read
.import _gp_device, _gp_part, _gp_length, _gp_reply
.import _InitForIO, _DoneWithIO

.segment "BSS"
result: .res 1
received: .res 1
saved_status: .res 1

.segment "CODE"
_gp_read:
    jsr _InitForIO
    lda #0
    sta result
    sta _gp_length
    sta $90
    lda _gp_device
    jsr $ffb1                 ; LISTEN
    bit $90
    bmi send_error
    lda #$6f
    jsr $ff93                 ; SECOND, command channel
    lda #'G'
    jsr $ffa8                 ; CIOUT
    lda #'-'
    jsr $ffa8
    lda #'P'
    jsr $ffa8
    lda _gp_part
    jsr $ffa8
    lda #13
    jsr $ffa8
    lda $90
    bne send_error
    jsr $ffae                 ; UNLSN
    lda #0
    sta $90
    lda _gp_device
    jsr $ffb4                 ; TALK
    bit $90
    bmi read_error
    lda #$6f
    jsr $ff96                 ; TKSA
    bit $90
    bmi read_error
read_byte:
    jsr $ffa5                 ; ACPTR; EOI accompanies the final byte
    sta received
    lda $90
    sta saved_status
    and #$bf                  ; only EOI ($40) is a successful status
    bne read_error
    ldx _gp_length
    lda received
    sta _gp_reply,x
    inc _gp_length
    lda saved_status
    and #$40
    bne finish_read
    lda _gp_length
    cmp #64
    bcc read_byte
    lda #3                    ; overlong / unterminated response
    sta result
    bne finish_read
send_error:
    lda #2
    sta result
    jsr $ffae
    jmp finish
read_error:
    lda #2
    sta result
finish_read:
    jsr $ffab                 ; UNTLK, also on error
finish:
    jsr _DoneWithIO
    lda result
    ldx #0
    rts
