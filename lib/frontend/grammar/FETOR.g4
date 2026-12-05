grammar FETOR;

@lexer::members {
    std::size_t parenthesisDepth_ = 0;
}

program: NEWLINE* (sourceItem NEWLINE*)* EOF;

sourceItem: functionDecl | classDecl;
functionDecl: FUNCTION funcSignature functionBody?
            | DECLARE FUNCTION funcSignature LIB STRING_LIT (ALIAS STRING_LIT)?;
classDecl: CLASS IDENTIFIER (LT identifierList GT)? (EXTENDS namedType)?
           NEWLINE* (classMember NEWLINE*)* END CLASS;
classMember: (PUBLIC | PRIVATE)? (functionDecl | variableDecl)
           | constructorDecl;
constructorDecl: CONSTRUCTOR LPAREN argList? RPAREN NEWLINE*
                 (BASE LPAREN exprList? RPAREN ';')? block END CONSTRUCTOR;

funcSignature: IDENTIFIER LPAREN argList? RPAREN AS typeRef;

argList: argDef (',' argDef)*;

argDef: IDENTIFIER AS typeRef (ASSIGN literal)?;

functionBody: block END FUNCTION;

// A bare expression is a function result and must finish its enclosing block.
block: NEWLINE* (statement NEWLINE*)* (resultExpression NEWLINE*)?;
resultExpression: expr;

statement
    : variableDecl
    | ifStatement
    | whileStatement
    | doStatement
    | breakStatement
    | expressionStatement
    ;

variableDecl: DIM identifierList AS typeRef;
identifierList: IDENTIFIER (',' IDENTIFIER)*;
ifStatement: IF expr THEN block (ELIF expr THEN block)* (ELSE block)? END IF;
whileStatement: WHILE expr block WEND;
doStatement: DO block LOOP (WHILE | UNTIL) expr;
breakStatement: BREAK;
expressionStatement: expr ';';

expr: assignmentExpr;

assignmentExpr: logicalOrExpr (ASSIGN assignmentExpr)?;
logicalOrExpr: logicalAndExpr (OR logicalAndExpr)*;
logicalAndExpr: bitwiseOrExpr (AND bitwiseOrExpr)*;
bitwiseOrExpr: bitwiseXorExpr (BIT_OR bitwiseXorExpr)*;
bitwiseXorExpr: bitwiseAndExpr (BIT_XOR bitwiseAndExpr)*;
bitwiseAndExpr: equalityExpr (BIT_AND equalityExpr)*;
equalityExpr: relationalExpr ((EQ | NEQ) relationalExpr)*;
relationalExpr: shiftExpr ((LT | LE | GT | GE) shiftExpr)*;
shiftExpr: additiveExpr (shiftOperator additiveExpr)*;
// In a type, consecutive '>' tokens close individual argument lists.
shiftOperator: SHIFT_LEFT | rightShift;
rightShift: first=GT second=GT {
    if ($first->getStopIndex() + 1 != $second->getStartIndex())
        notifyErrorListeners($second, "Write the right shift as '>>' without spaces", {});
};
additiveExpr: multiplicativeExpr ((PLUS | MINUS) multiplicativeExpr)*;
multiplicativeExpr: unaryExpr ((MULT | DIV | FLOOR_DIV | MOD) unaryExpr)*;
unaryExpr: (PLUS | MINUS | NOT | BIT_NOT) unaryExpr | postfixExpr;
// both array and function call : a(0)
postfixExpr: postfixExpr LPAREN exprList? RPAREN | postfixExpr DOT IDENTIFIER | primaryExpr;
exprList: expr (',' expr)*;
primaryExpr: IDENTIFIER | SELF | literal | LPAREN expr RPAREN | NEW namedType? LPAREN exprList? RPAREN;

literal: BOOL_LIT | HEX_LIT | BITS_LIT | DEC_LIT | STRING_LIT | CHAR_LIT;

typeRef
    : typeRef LPAREN ','* RPAREN # ArrayType
    | builtinType              # BuiltinTypeRef
    | namedType                # CustomTypeRef
    ;

namedType: IDENTIFIER (LT typeRef (',' typeRef)* GT)?;

builtinType: BOOL | BYTE | INT | UINT | LONG | ULONG | CHAR | STRING | INPUT_LINE | PRINT_ARG;

//  tokens

FUNCTION: 'function';
CLASS: 'class';
EXTENDS: 'extends';
PUBLIC: 'public';
PRIVATE: 'private';
NEW: 'new';
SELF: 'self';
CONSTRUCTOR: 'constructor';
BASE: 'base';
DOT: '.';
END: 'end';
AS: 'as';
DIM: 'dim';
IF: 'if';
THEN: 'then';
ELSE: 'else';
ELIF: 'elif';
WHILE: 'while';
WEND: 'wend';
DO: 'do';
LOOP: 'loop';
UNTIL: 'until';
BREAK: 'break';
DECLARE: 'declare';
LIB: 'lib';
ALIAS: 'alias';

BOOL: 'bool';
BYTE: 'byte';
INT: 'int';
UINT: 'uint';
LONG: 'long';
ULONG: 'ulong';
CHAR: 'char';
STRING: 'string';
INPUT_LINE: 'InputLine';
PRINT_ARG: 'PrintArg';

BOOL_LIT: 'true' | 'false';
HEX_LIT: '0' [xX] [0-9a-fA-F]+ INTEGER_SUFFIX?;
BITS_LIT: '0' [bB] [01]+ INTEGER_SUFFIX?;
DEC_LIT: [0-9]+ INTEGER_SUFFIX?;
fragment INTEGER_SUFFIX: [uU] [lL]? | [lL] [uU]?;
STRING_LIT: '"' ( '\\' . | ~["\\] )* '"';
CHAR_LIT: '\'' ~['] '\'';

LPAREN: '(' { ++parenthesisDepth_; };
RPAREN: ')' { if (parenthesisDepth_ > 0) --parenthesisDepth_; };

PLUS: '+';
MINUS: '-';
MULT: '*';
DIV: '/';
FLOOR_DIV: '//';
MOD: '%';

ASSIGN: '=';
EQ: '==';
NEQ: '!=';
LT: '<';
LE: '<=';
GT: '>';
GE: '>=';

SHIFT_LEFT: '<<';
BIT_AND: '&';
BIT_OR: '|';
BIT_XOR: '^';
BIT_NOT: '~';

AND: 'and';
OR: 'or';
NOT: '!';

IDENTIFIER: [a-zA-Z_][a-zA-Z_0-9]*;

// Newlines delimit expressions unless an enclosing pair of parentheses continues them.
NEWLINE: '\r'? '\n' { if (parenthesisDepth_ > 0) skip(); };
WS: [ \t]+ -> skip;

COMMENT: '#' ~[\r\n]* -> skip;
