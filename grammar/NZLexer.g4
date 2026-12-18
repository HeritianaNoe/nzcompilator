lexer grammar NZLexer;

// Keywords (must precede IDENTIFIER)
KW_INT:'int'; KW_BOOL:'bool'; KW_DOUBLE:'double'; KW_STRING:'string'; KW_VOID:'void'; KW_CONST:'const';
KW_CLASS:'class'; KW_EXTENDS:'extends'; KW_INTERFACE:'interface'; KW_ABSTRACT:'abstract'; KW_IMPLEMENTS:'implements'; KW_OVERRIDE:'override';
KW_STATIC:'static'; KW_STRUCT:'struct'; KW_ENUM:'enum'; KW_IF:'if'; KW_ELSE:'else'; KW_SWITCH:'switch'; KW_CASE:'case'; KW_DEFAULT:'default';
KW_FOR:'for'; KW_WHILE:'while'; KW_DO:'do';
KW_BREAK:'break'; KW_CONTINUE:'continue'; KW_TRY:'try'; KW_CATCH:'catch'; KW_THROW:'throw'; KW_RETURN:'return';
KW_IMPORT:'import'; KW_PACKAGE:'package'; KW_THIS:'this'; KW_TRUE:'true'; KW_FALSE:'false'; KW_NULL:'null';
KW_PUBLIC:'public'; KW_PRIVATE:'private'; KW_PROTECTED:'protected';
KW_FINALLY:'finally';

SHL_ASSIGN:'<<='; SHR_ASSIGN:'>>='; PLUS_ASSIGN:'+='; MINUS_ASSIGN:'-='; STAR_ASSIGN:'*='; SLASH_ASSIGN:'/='; MOD_ASSIGN:'%=';
BIT_OR_ASSIGN:'|='; BIT_AND_ASSIGN:'&='; BIT_XOR_ASSIGN:'^=';
PLUS_PLUS:'++'; MINUS_MINUS:'--'; OR_OR:'||'; AND_AND:'&&'; EQ:'=='; NE:'!='; LE:'<='; GE:'>='; SHL:'<<'; SHR:'>>';
PLUS:'+'; MINUS:'-'; STAR:'*'; SLASH:'/'; PERCENT:'%'; BIT_OR:'|'; BIT_AND:'&'; BIT_XOR:'^'; BIT_NOT:'~'; BANG:'!';
LT:'<'; GT:'>'; ASSIGN:'='; QUESTION:'?'; COLON:':';
LPAREN:'('; RPAREN:')'; LBRACE:'{'; RBRACE:'}'; LBRACK:'['; RBRACK:']'; SEMICOLON:';'; COMMA:','; DOT:'.';

HEX_LITERAL: '0' [xX] HEX_DIGIT+;
BINARY_LITERAL: '0' [bB] [01]+;
OCTAL_LITERAL: '0' [oO] [0-7]+;
DOUBLE_LITERAL: DIGIT+ '.' DIGIT+ ([eE] [+-]? DIGIT+)? | DIGIT+ [eE] [+-]? DIGIT+;
INT_LITERAL: DIGIT+;
STRING_LITERAL: '"' (ESCAPE | ~["\\\r\n])* '"';
CHAR_LITERAL: '\'' (ESCAPE | ~['\\\r\n]) '\'';
IDENTIFIER: [a-zA-Z_] [a-zA-Z_0-9]*;
fragment DIGIT: [0-9]; fragment HEX_DIGIT: [0-9a-fA-F]; fragment ESCAPE: '\\' .;
LINE_COMMENT: '//' ~[\r\n]* -> skip;
BLOCK_COMMENT: '/*' .*? '*/' -> skip;
WS: [ \t\r\n]+ -> skip;
ERROR_CHAR: .;
