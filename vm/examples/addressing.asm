; Exercise all address modes with 32-bit pointers and negative FP offsets.
; Prints "42" and a newline.
[section name=program, bank=Code, start=0]
    mov64 [value], (twenty)
    mov32 [pointer], (valueAddress)
    setfp 256
    mov64 [FP-16], (twentyTwo)
    mov32 [FP-8], (valueAddress)
    mov64 [[pointer]], (twenty)
    mov64 [[FP-8]], (twenty)
    add64 [FP-24], [[pointer]], [FP-16]
    udiv64 [tens], [FP-24], (decimalBase)
    urem64 [ones], [FP-24], (decimalBase)
    add64 [firstChar], [tens], (asciiZero)
    add64 [secondChar], [ones], (asciiZero)
    out8 [firstChar]
    out8 [secondChar]
    out8 (decimalBase)
    hlt

[section name=literals, bank=Constants, start=0]
twenty: dq 20
twentyTwo: dq 22
valueAddress: dd value
decimalBase: dq 10
asciiZero: dq 48

[section name=variables, bank=Data, start=512]
value: resq 1
pointer: resd 1
tens: resq 1
ones: resq 1
firstChar: resq 1
secondChar: resq 1

[section name=frame, bank=Data, start=232]
frameSum: resq 1
frameRight: resq 1
framePointer: resd 1
