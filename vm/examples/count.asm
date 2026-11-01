; Prints 1 through 10 using a comparison, a forward branch and a back edge.
[section name=program, bank=Code, start=0]
entry:
    setfp 0
    mov64 [FP+0], (one)
check:
    sle64 [FP+8], [FP+0], (ten)
    jnz [FP+8], body
    jmp done
body:
    outi64 [FP+0]
    out8 (newline)
    add64 [FP+0], [FP+0], (one)
    jmp check
done:
    setrv64 [FP+0]
    hlt

[section name=literals, bank=Constants, start=0]
one: dq 1
ten: dq 10
newline: dq 10

[section name=variables, bank=Data, start=0]
frame: resb 16
