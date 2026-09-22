grammar FETOR;

program: sourceItem* EOF;

sourceItem: FUNCTION funcSignature (END FUNCTION)?;

funcSignature: IDENTIFIER '(' argList? ')' (AS typeRef)?;

argList: argDef (',' argDef)*;

argDef: IDENTIFIER (AS typeRef)?;

typeRef
    : typeRef '(' ','* ')' # ArrayType
    | builtinType            # BuiltinTypeRef
    | IDENTIFIER             # CustomTypeRef
    ;

// types

BOOL: 'bool';
BYTE: 'byte';
INT: 'int';
UINT: 'uint';
LONG: 'long';
ULONG: 'ulong';
CHAR: 'char';
STRING: 'string';

builtinType: BOOL | BYTE | INT | UINT | LONG | ULONG | CHAR | STRING;

// literals

BOOL_LIT: 'true' | 'false';
HEX_LIT: '0' [xX] [0-9a-fA-F]+;
BITS_LIT: '0' [bB] [01]+;
DEC_LIT: [0-9]+;
STRING_LIT: '"' ( '\\' . | ~["\\] )* '"';
CHAR_LIT: '\'' ~['] '\'';

IDENTIFIER: [a-zA-Z_][a-zA-Z_0-9]*;

FUNCTION: 'function';
END: 'end';
AS: 'as';

WS: [ \t\r\n]+ -> skip;

COMMENT: '#' ~[\r\n]* -> skip;
