; The callee receives two words below its frame header and returns their sum.
[section name=program, bank=Code, start=0]
start:
    setfp 0
    enter 0
    push64 (twenty)
    push64 (twentyTwo)
    call sum_entry
    drop 16
    getrv64 [0]
    outi64 [0]
    out8 (newline)
    hlt
sum_entry:
    enter 8
    add64 [FP+0], [FP-24], [FP-16]
    setrv64 [FP+0]
    ret

[section name=literals, bank=Constants, start=0]
twenty: dq 20
twentyTwo: dq 22
newline: dq 10

[section name=variables, bank=Data, start=0]
stack: resb 65536
