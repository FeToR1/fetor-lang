; The final ABI word at FP-16 describes the type argument.
; Scalars: 1 long, 2 ulong, 3 bool, 4 char, 5 string, 6 int, 7 uint, 8 byte.
; Each 256 adds a layer of arrays, with ranks stored in the array headers.
[section name=program]
input:
    enter 8
    uge64 [FP+0], [FP-16], (libfed_depth_step)
    jnz [FP+0], libfed_input_array_error
    readline
    eq64 [FP+0], [FP-16], (libfed_long)
    jnz [FP+0], libfed_input_long
    eq64 [FP+0], [FP-16], (libfed_ulong)
    jnz [FP+0], libfed_input_ulong
    eq64 [FP+0], [FP-16], (libfed_bool)
    jnz [FP+0], libfed_input_bool
    eq64 [FP+0], [FP-16], (libfed_char)
    jnz [FP+0], libfed_input_char
    eq64 [FP+0], [FP-16], (libfed_string)
    jnz [FP+0], libfed_input_string
    eq64 [FP+0], [FP-16], (libfed_int)
    jnz [FP+0], libfed_input_int
    eq64 [FP+0], [FP-16], (libfed_uint)
    jnz [FP+0], libfed_input_uint
    parsebyte [FP+0]
libfed_input_return:
    setrv64 [FP+0]
    ret
libfed_input_long:
    parsei64 [FP+0]
    jmp libfed_input_return
libfed_input_ulong:
    parseu64 [FP+0]
    jmp libfed_input_return
libfed_input_bool:
    parsebool [FP+0]
    jmp libfed_input_return
libfed_input_char:
    parsechar [FP+0]
    jmp libfed_input_return
libfed_input_string:
    parsetext [FP+0]
    jmp libfed_input_return
libfed_input_int:
    parsei32 [FP+0]
    jmp libfed_input_return
libfed_input_uint:
    parseu32 [FP+0]
    jmp libfed_input_return
libfed_input_array_error:
    outtext (libfed_input_array_message)
    out8 (libfed_newline)
    hlt

; (value, newline, descriptor)
print:
    push64 [FP-32]
    push64 [FP-16]
    call libfed_print_value
    drop 16
    jnz [FP-24], libfed_print_newline
libfed_print_return:
    setrv64 (libfed_zero)
    ret
libfed_print_newline:
    out8 (libfed_newline)
    jmp libfed_print_return

; (value, descriptor)
libfed_print_value:
    enter 8
    uge64 [FP+0], [FP-16], (libfed_depth_step)
    jnz [FP+0], libfed_print_array
    eq64 [FP+0], [FP-16], (libfed_long)
    jnz [FP+0], libfed_print_signed
    eq64 [FP+0], [FP-16], (libfed_int)
    jnz [FP+0], libfed_print_signed
    eq64 [FP+0], [FP-16], (libfed_bool)
    jnz [FP+0], libfed_print_bool
    eq64 [FP+0], [FP-16], (libfed_char)
    jnz [FP+0], libfed_print_char
    eq64 [FP+0], [FP-16], (libfed_string)
    jnz [FP+0], libfed_print_string
    outu64 [FP-24]
    ret
libfed_print_signed:
    outi64 [FP-24]
    ret
libfed_print_bool:
    outbool [FP-24]
    ret
libfed_print_char:
    outchar [FP-24]
    ret
libfed_print_string:
    outtext [FP-24]
    ret

libfed_print_array:
    jnz [FP-24], libfed_print_array_present
    outtext (libfed_null)
    ret
libfed_print_array_present:
    shr64 [FP+0], [[FP-20]], (libfed_word_bits)
    push64 [FP-24]
    push64 [FP-16]
    push64 (libfed_zero)
    push64 [FP+0]
    push64 (libfed_zero)
    call libfed_print_axis
    drop 40
    ret

; (array, descriptor, axis, rank, first cell index) -> next cell index.
; Slots: condition, pointer, axis length, item counter, next axis, cell index.
libfed_print_axis:
    enter 48
    mul64 [FP+8], [FP-32], (libfed_address_bytes)
    add64 [FP+8], [FP+8], [FP-48]
    add64 [FP+8], [FP+8], (libfed_address_bytes)
    ; Read the length in the low half, including for a last axis of size zero.
    and64 [FP+16], [[FP+12]], (libfed_low_word)
    mov64 [FP+24], (libfed_zero)
    add64 [FP+32], [FP-32], (libfed_one)
    mov64 [FP+40], [FP-16]
    out8 (libfed_open)
libfed_axis_loop:
    ult64 [FP+0], [FP+24], [FP+16]
    jnz [FP+0], libfed_axis_item
    out8 (libfed_close)
    setrv64 [FP+40]
    ret
libfed_axis_item:
    jnz [FP+24], libfed_axis_separator
libfed_axis_dispatch:
    eq64 [FP+0], [FP+32], [FP-24]
    jnz [FP+0], libfed_axis_cell
    push64 [FP-48]
    push64 [FP-40]
    push64 [FP+32]
    push64 [FP-24]
    push64 [FP+40]
    call libfed_print_axis
    drop 40
    getrv64 [FP+40]
    jmp libfed_axis_continue
libfed_axis_separator:
    out8 (libfed_comma)
    out8 (libfed_space)
    jmp libfed_axis_dispatch
libfed_axis_cell:
    mul64 [FP+8], [FP-24], (libfed_address_bytes)
    add64 [FP+8], [FP+8], (libfed_cell_bytes)
    add64 [FP+8], [FP+8], [FP-48]
    mul64 [FP+0], [FP+40], (libfed_cell_bytes)
    add64 [FP+8], [FP+8], [FP+0]
    sub64 [FP+0], [FP-40], (libfed_depth_step)
    push64 [[FP+12]]
    push64 [FP+0]
    call libfed_print_item
    drop 16
    add64 [FP+40], [FP+40], (libfed_one)
libfed_axis_continue:
    add64 [FP+24], [FP+24], (libfed_one)
    jmp libfed_axis_loop

; Array elements of type char and string are enclosed in quotes.
libfed_print_item:
    enter 16
    mov64 [FP+8], (libfed_zero)
    eq64 [FP+0], [FP-16], (libfed_char)
    jnz [FP+0], libfed_item_char
    eq64 [FP+0], [FP-16], (libfed_string)
    jnz [FP+0], libfed_item_string
libfed_item_value:
    push64 [FP-24]
    push64 [FP-16]
    call libfed_print_value
    drop 16
    jnz [FP+8], libfed_item_end_quote
    ret
libfed_item_char:
    mov64 [FP+8], (libfed_single_quote)
    jmp libfed_item_start_quote
libfed_item_string:
    mov64 [FP+8], (libfed_double_quote)
libfed_item_start_quote:
    out8 [FP+8]
    jmp libfed_item_value
libfed_item_end_quote:
    out8 [FP+8]
    ret

[section name=literals, bank=Constants, start=0]
libfed_zero: dq 0
libfed_one: dq 1
libfed_long: dq 1
libfed_ulong: dq 2
libfed_bool: dq 3
libfed_char: dq 4
libfed_string: dq 5
libfed_int: dq 6
libfed_uint: dq 7
libfed_depth_step: dq 256
libfed_low_word: dq 0xffffffff
libfed_word_bits: dq 32
libfed_address_bytes: dq 4
libfed_cell_bytes: dq 8
libfed_newline: dq 10
libfed_open: dq 91
libfed_close: dq 93
libfed_comma: dq 44
libfed_space: dq 32
libfed_single_quote: dq 39
libfed_double_quote: dq 34
libfed_null: dd libfed_null_bytes, 4
libfed_null_bytes: db 110, 117, 108, 108
; "input: arrays are unsupported"
libfed_input_array_message: dd libfed_input_array_message_bytes, 29
libfed_input_array_message_bytes:
    db 105, 110, 112, 117, 116, 58, 32, 97, 114, 114, 97, 121, 115, 32
    db 97, 114, 101, 32, 117, 110, 115, 117, 112, 112, 111, 114, 116, 101, 100
