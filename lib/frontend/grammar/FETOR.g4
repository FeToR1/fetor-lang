grammar FETOR;

program: sourceItem* EOF;

sourceItem: FUNCTION funcSignature functionBody?;

funcSignature: IDENTIFIER LPAREN argList? RPAREN (AS typeRef)?;

argList: argDef (',' argDef)*;

argDef: IDENTIFIER (AS typeRef)?;

functionBody: statement* END FUNCTION;

statement
    : varStatement
    | ifStatement
    | whileStatement
    | doStatement
    | breakStatement
    | expressionStatement
    ;

varStatement: DIM identifierList AS typeRef;
identifierList: IDENTIFIER (',' IDENTIFIER)*;
ifStatement: IF expr THEN statement* (ELSE statement*)? END IF;
whileStatement: WHILE expr statement* WEND;
doStatement: DO statement* LOOP (WHILE | UNTIL) expr;
breakStatement: BREAK;
expressionStatement: expr ';';

expr: comparisonExpr;

comparisonExpr: additiveExpr (comparisonOp additiveExpr)*;
comparisonOp: EQ | NEQ | LT | LE | GT | GE;
additiveExpr: multiplicativeExpr ((PLUS | MINUS) multiplicativeExpr)*;
multiplicativeExpr: unaryExpr ((MULT | DIV | FLOOR_DIV | MOD) unaryExpr)*;
unaryExpr: (PLUS | MINUS) unaryExpr | primaryExpr;
primaryExpr: IDENTIFIER | literal | LPAREN expr RPAREN;

literal: BOOL_LIT | HEX_LIT | BITS_LIT | DEC_LIT | STRING_LIT | CHAR_LIT;

typeRef
    : typeRef LPAREN ','* RPAREN # ArrayType
    | builtinType            # BuiltinTypeRef
    | IDENTIFIER             # CustomTypeRef
    ;

builtinType: BOOL | BYTE | INT | UINT | LONG | ULONG | CHAR | STRING;

//  tockens

FUNCTION: 'function';
END: 'end';
AS: 'as';
DIM: 'dim';
IF: 'if';
THEN: 'then';
ELSE: 'else';
WHILE: 'while';
WEND: 'wend';
DO: 'do';
LOOP: 'loop';
UNTIL: 'until';
BREAK: 'break';

BOOL: 'bool';
BYTE: 'byte';
INT: 'int';
UINT: 'uint';
LONG: 'long';
ULONG: 'ulong';
CHAR: 'char';
STRING: 'string';

BOOL_LIT: 'true' | 'false';
HEX_LIT: '0' [xX] [0-9a-fA-F]+;
BITS_LIT: '0' [bB] [01]+;
DEC_LIT: [0-9]+;
STRING_LIT: '"' ( '\\' . | ~["\\] )* '"';
CHAR_LIT: '\'' ~['] '\'';

LPAREN: '(';
RPAREN: ')';

PLUS: '+';
MINUS: '-';
MULT: '*';
DIV: '/';
FLOOR_DIV: '//';
MOD: '%';
EQ: '==';
NEQ: '!=';
LT: '<';
LE: '<=';
GT: '>';
GE: '>=';

IDENTIFIER: [a-zA-Z_][a-zA-Z_0-9]*;

WS: [ \t\r\n]+ -> skip;

COMMENT: '#' ~[\r\n]* -> skip;
