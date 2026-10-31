; Constants can be used directly in arithmetic. Prints "42" and a newline.
[section name=program, bank=Code, start=0]
    add64 [sum], (first), (second)
    udiv64 [tens], [sum], (decimalBase)
    urem64 [ones], [sum], (decimalBase)
    add64 [firstChar], [tens], (asciiZero)
    add64 [secondChar], [ones], (asciiZero)
    out8 [firstChar]
    out8 [secondChar]
    out8 (decimalBase)
    hlt

[section name=literals, bank=Constants, start=0]
first: dq 20
second: dq 22
decimalBase: dq 10
asciiZero: dq 48

[section name=variables, bank=Data, start=0]
sum: resq 1
tens: resq 1
ones: resq 1
firstChar: resq 1
secondChar: resq 1
