parser grammar NZParser;
options { tokenVocab=NZLexer; }

compilationUnit: topLevelItem* EOF;
topLevelItem: packageDecl | importDecl | declaration | statement;
packageDecl: KW_PACKAGE qualifiedName SEMICOLON;
importDecl: KW_IMPORT (qualifiedName | STRING_LITERAL) SEMICOLON;
qualifiedName: IDENTIFIER (DOT IDENTIFIER)*;

declaration: functionDecl | classDecl | interfaceDecl | structDecl | enumDecl | variableDecl;
functionDecl: type IDENTIFIER typeParameters? LPAREN parameterList? RPAREN block;
parameterList: parameter (COMMA parameter)*;
parameter: type IDENTIFIER (ASSIGN expression)?;
typeParameters: LT IDENTIFIER (COMMA IDENTIFIER)* GT;
typeArguments: LT type (COMMA type)* GT;
type: (primitiveType | qualifiedName typeArguments?) (LBRACK RBRACK)* QUESTION?;
primitiveType: KW_INT | KW_BOOL | KW_DOUBLE | KW_STRING | KW_VOID;

classDecl: KW_ABSTRACT? KW_CLASS IDENTIFIER typeParameters?
           (KW_EXTENDS type)? (KW_IMPLEMENTS typeList)?
           LBRACE classMember* RBRACE;
interfaceDecl: KW_INTERFACE IDENTIFIER typeParameters?
               (KW_EXTENDS typeList)?
               LBRACE classMember* RBRACE;
structDecl: KW_STRUCT IDENTIFIER typeParameters? LBRACE classMember* RBRACE;
enumDecl: KW_ENUM IDENTIFIER LBRACE (IDENTIFIER (COMMA IDENTIFIER)* COMMA?)? RBRACE;
typeList: type (COMMA type)*;

classMember
    : accessModifier? KW_STATIC? KW_OVERRIDE? functionDecl
    | accessModifier? KW_STATIC? KW_CONST? type IDENTIFIER (ASSIGN expression)? SEMICOLON
    | accessModifier? IDENTIFIER LPAREN parameterList? RPAREN block
    | accessModifier? type IDENTIFIER LPAREN parameterList? RPAREN (block | SEMICOLON)
    ;
accessModifier: KW_PUBLIC | KW_PRIVATE | KW_PROTECTED;

statement
    : block                 #blockStatement
    | variableDecl          #variableStatement
    | ifStmt                #ifStatement
    | whileStmt             #whileStatement
    | doWhileStmt           #doWhileStatement
    | forStmt               #forStatement
    | switchStmt            #switchStatement
    | returnStmt            #returnStatement
    | tryStmt               #tryStatement
    | throwStmt             #throwStatement
    | KW_BREAK SEMICOLON    #breakStatement
    | KW_CONTINUE SEMICOLON #continueStatement
    | expression SEMICOLON  #expressionStatement
    | SEMICOLON             #emptyStatement
    ;
block: LBRACE statement* RBRACE;
variableDecl: KW_CONST? type IDENTIFIER (ASSIGN expression)? SEMICOLON;
ifStmt: KW_IF LPAREN expression RPAREN statement (KW_ELSE statement)?;
whileStmt: KW_WHILE LPAREN expression RPAREN statement;
doWhileStmt: KW_DO statement KW_WHILE LPAREN expression RPAREN SEMICOLON;
forStmt
    : KW_FOR LPAREN forInit? SEMICOLON expression? SEMICOLON expression? RPAREN statement
    | KW_FOR LPAREN type IDENTIFIER COLON expression RPAREN statement
    ;
forInit: KW_CONST? type IDENTIFIER (ASSIGN expression)? | expression;
switchStmt: KW_SWITCH LPAREN expression RPAREN LBRACE switchArm* RBRACE;
switchArm: (KW_CASE expression | KW_DEFAULT) COLON statement*;
returnStmt: KW_RETURN expression? SEMICOLON;
tryStmt: KW_TRY block KW_CATCH LPAREN type? IDENTIFIER RPAREN block (KW_FINALLY block)?;
throwStmt: KW_THROW expression SEMICOLON;

expression: assignmentExpr;
assignmentExpr: conditionalExpr (assignmentOp assignmentExpr)?;
assignmentOp
    : ASSIGN | PLUS_ASSIGN | MINUS_ASSIGN | STAR_ASSIGN | SLASH_ASSIGN | MOD_ASSIGN
    | BIT_OR_ASSIGN | BIT_AND_ASSIGN | BIT_XOR_ASSIGN | SHL_ASSIGN | SHR_ASSIGN
    ;
conditionalExpr: logicalOrExpr (QUESTION expression COLON expression)?;
logicalOrExpr: logicalAndExpr (OR_OR logicalAndExpr)*;
logicalAndExpr: bitOrExpr (AND_AND bitOrExpr)*;
bitOrExpr: bitXorExpr (BIT_OR bitXorExpr)*;
bitXorExpr: bitAndExpr (BIT_XOR bitAndExpr)*;
bitAndExpr: equalityExpr (BIT_AND equalityExpr)*;
equalityExpr: relationalExpr ((EQ | NE) relationalExpr)*;
relationalExpr: shiftExpr ((LT | GT | LE | GE) shiftExpr)*;
shiftExpr: additiveExpr ((SHL | SHR) additiveExpr)*;
additiveExpr: multiplicativeExpr ((PLUS | MINUS) multiplicativeExpr)*;
multiplicativeExpr: unaryExpr ((STAR | SLASH | PERCENT) unaryExpr)*;
unaryExpr: (BANG | MINUS | PLUS | BIT_NOT | PLUS_PLUS | MINUS_MINUS) unaryExpr | postfixExpr;
postfixExpr: primaryExpr postfixPart*;
postfixPart
    : LPAREN argumentList? RPAREN
    | DOT IDENTIFIER
    | LBRACK expression RBRACK
    | PLUS_PLUS
    | MINUS_MINUS
    ;
argumentList: expression (COMMA expression)*;
primaryExpr
    : literal
    | KW_THIS
    | IDENTIFIER typeArguments? LPAREN argumentList? RPAREN
    | IDENTIFIER
    | LPAREN expression RPAREN
    | arrayLiteral
    | mapLiteral
    ;
arrayLiteral: LBRACK (expression (COMMA expression)*)? RBRACK;
mapLiteral: LBRACE (mapEntry (COMMA mapEntry)* COMMA?)? RBRACE;
mapEntry: expression COLON expression;
literal
    : INT_LITERAL | HEX_LITERAL | BINARY_LITERAL | OCTAL_LITERAL
    | DOUBLE_LITERAL | STRING_LITERAL | CHAR_LITERAL
    | KW_TRUE | KW_FALSE | KW_NULL
    ;
