// TensorScript grammar sketch.
//
// This PEG file documents the current hand-written C++ parser. It is not used
// to generate parser.cpp; keep parser.cpp, lexer.cpp, and this file in sync.

Start
  = _ Program _

Program
  = TopStatement*

TopStatement
  = PrecedenceGroup
  / MemoryRegion
  / OperatorDeclaration
  / MacroDefinition
  / TypedMacroDefinition
  / MacroAttribute TopStatement
  / MacroCall StatementEnd?
  / EnumDeclaration
  / InterfaceDeclaration
  / Attribute? TemplateDeclaration
  / Attribute? Modifier* ImportDeclaration
  / Attribute? Modifier* ClassDeclaration
  / Attribute? Modifier* ObjectDeclaration
  / Attribute? Modifier* FunctionDeclaration
  / Statement

MemoryRegion
  = "unsafe" __ "region" __ Identifier _ "=" _ "std" _ "." _ "memory" _ "." _ ("mmio" / "ram") _
    "(" _ RegionInteger _ "," _ RegionInteger _ "," _ ("ui8" / "ui16" / "ui32" / "ui64") _
    "," _ ("ro" / "wo" / "rw") _ ")" StatementEnd

RegionInteger
  = HexLiteral / BinaryLiteral / OctalLiteral / IntegerLiteral

PrecedenceGroup
  = "precedencegroup" __ Identifier _ "{" _ (PrecedenceField _ ";" _)* "}" _

PrecedenceField
  = ("higherThan" / "lowerThan") _ ":" _ Identifier (_ "," _ Identifier)*
  / "associativity" _ ":" _ ("left" / "right" / "none")

OperatorDeclaration
  = "infix" __ "operator" _ OperatorSymbol _ ":" _ Identifier _ ";" _
  / ("prefix" / "postfix") __ "operator" _ OperatorSymbol _ ";" _

OperatorSymbol
  = [+\-*/%&|^~!=<>@\u2200-\u22FF\u2A00-\u2AFF]+

Modifier
  = "constexpr" __
  / "async" __
  / "external" __
  / "unsafe" __

Attribute
  = "[@" _ AttributeExpression _ "]" _

AttributeExpression
  = MemberName CallArguments?

ImportDeclaration
  = "import" __ "macro" __ (StringLiteral / QualifiedName) StatementEnd?   // procedural macro module
  / "import" __ (StringLiteral / QualifiedName) (_ "=" _ Identifier)? StatementEnd?

TypedMacroDefinition
  = "typed" __ "macro" __ Identifier _ "(" _ (Identifier (_ "," _ Identifier)*)? _ ")" _
    ((":" _ Identifier _)? "{" _ TypedCheck* TypedYield+ "}" / "{" _ TypedCheck+ "}")

TypedCheck
  = "require" __ (TypeTest / Dimension _ "==" _ Dimension) _ ";" _

Dimension
  = "dim" _ "(" _ Identifier _ "," _ IntegerLiteral _ ")"

TypeTest
  = "type" _ "(" _ Identifier _ ")" _ "==" _ Identifier

TypedYield
  = ("when" __ (TypeTest / "known" _ "(" _ Identifier _ ")") _)? "yield" __ Expression _ ";" _

MacroDefinition
  = "macro" __ Identifier _ "{" _ (MacroRule _ ";"? _)* "}"   // `macro` is contextual; top level only

MacroRule
  = DelimitedTokens _ "=>" _ DelimitedTokens   // pattern => body; `$x:kind`, `$( ... ) sep? (*|+|?)`, `$$`

MacroCall
  = Identifier "!" DelimitedTokens   // declarative, procedural or built-in macro; expanded while parsing

MacroAttribute
  = "[@" _ "Derive" _ "(" _ Identifier (_ "," _ Identifier)* _ ")" _ "]" _
  / "[@" _ Identifier _ ("(" TokenTree* ")")? _ "]" _   // an attribute macro from `import macro`

DelimitedTokens
  = "(" TokenTree* ")" / "[" TokenTree* "]" / "{" TokenTree* "}"

TokenTree
  = _ (DelimitedTokens / [^()\[\]{}]) _

TemplateDeclaration
  = "template" _ "<" _ TemplateParameter (_ "," _ TemplateParameter)* _ ">" _
    ("def" __ FunctionRest / ("partial" __)? "class" __ ClassRest / ("partial" __)? "struct" __ StructRest)

TemplateParameter
  = ("typename" / "class") __ Identifier (_ ":" _ Identifier (_ "+" _ Identifier)*)?   // interface bounds
  / IntegralType __ Identifier

EnumDeclaration
  = "enum" __ Identifier _ ("<" _ Identifier (_ "," _ Identifier)* _ ">" _)? Implements?
    "{" _ EnumVariant (_ ("," / ";") _ EnumVariant)* _ (","/";")? _ FunctionDeclaration* _ "}"

EnumVariant
  = Identifier _ ParameterList?

InterfaceDeclaration
  = "interface" __ Identifier _ "{" _ (InterfaceMethod _)* "}"   // `interface` is contextual

InterfaceMethod
  = "def" __ MemberName _ "(" _ Parameters? _ ")" _ (":" _ Type)? _ (FunctionBody / StatementEnd)?

Implements
  = "implements" __ Identifier (_ "," _ Identifier)* _

ClassDeclaration
  = ("partial" __)? "class" __ ClassRest
  / ("partial" __)? "struct" __ StructRest

ParameterList
  = "(" _ Parameters? _ ")"

Constructor
  = "(" _ (ConstructorField (_ "," _ ConstructorField)*)? _ ")"

ConstructorField
  = (("val" / "var") __)? Parameter

StructRest
  = Identifier _ Constructor? _ ("extends" __ QualifiedTypeName _ ParentArguments? _)? Implements? (ClassBody / ";")?

ParentArguments
  = "(" _ (ParentArgument (_ "," _ ParentArgument)*)? _ ")"

ParentArgument
  = Identifier _ "=" !"=" _ Expression

ClassRest
  = Identifier _ Constructor? _ ("extends" __ QualifiedTypeName _)? Implements? (ClassBody / ";")?

ClassBody
  = "{" _ ((ClassDeclaration / "override" __ FunctionDeclaration / FunctionDeclaration / MacroCall / VariableDeclaration / "val" __ Identifier _ ":" _ Type) StatementEnd? _)* _ "}"

ObjectDeclaration
  = "object" __ Identifier _ ("{" _ Statement* _ "}" / "=" _ ("{" _ Statement* _ "}" / Expression))

FunctionDeclaration
  = "def" __ FunctionRest

FunctionRest
  = ("operator" _ OperatorSymbol / MemberName) _ "(" _ Parameters? _ ")" _ (":" _ Type)? _ ((ContractClause / FunctionSpecBlock / FunctionExtra) _)*
    ("=" _ Expression / "{" _ Statement* _ "}")?

FunctionExtra
  = "effects" _ "{" _ (Identifier (_ "," _ Identifier)*)? _ "}"
  / ("cost" / "memory") _ "O" _ "(" _ CostSum _ ")"
  / "parallelizable"

CostSum
  = CostProduct (_ "+" _ CostProduct)*

CostProduct
  = CostAtom (_ "*" _ CostAtom)*

CostAtom
  = Identifier / IntegerLiteral / "(" _ CostSum _ ")"

ContractClause
  = ("requires" / "ensures" / "decreases") __ (Identifier _ ":" _)? Expression

FunctionSpecBlock
  = "[%" _ ((ContractClause / "def" __ FunctionRest) _ (";" _)?)* "%]"

SpecificationDeclarations
  = "[%" _ (("def" / "lemma") __ FunctionRest _ (";" _)?)* "%]"

GhostBlock
  = "[%" _ Statement* _ "%]"

LoopSpec
  = ("invariant" / "decreases") __ (Identifier _ ":" _)? Expression
  / "[%" _ (("invariant" / "decreases") __ (Identifier _ ":" _)? Expression _ (";" _)?)* "%]"

Parameters
  = Parameter (_ "," _ Parameter)*

Parameter
  = Identifier _ ":" _ Type (_ "=" _ Expression)?   // default value

VariableDeclaration
  = "val" __ VariantPattern _ "=" _ Expression _ "else" _ Block   // the else block must return, break or continue
  / "val" __ (Identifier / "$" _ LatexCommand _ "$") _ ":" _ (!FunctionType / &{ return options.experimentalDeferredLambda === true; }) Type (_ "=" _ Expression)?
  / ("val" / "var") __ (Identifier / "$" _ LatexCommand _ "$") _ (":" _ Type)? _ "=" _ Expression

VariantPattern
  = (Identifier _ "." _)? Identifier _ "(" _ Pattern (_ "," _ Pattern)* _ ")"
  / Identifier _ "." _ Identifier

Statement
  = MathStatements
  / MacroCall StatementEnd?
  / "constexpr" __ Statement
  / "unsafe" __ "access" _ "(" _ Identifier _ ")" _ Block _
  / "unsafe" _ ("{" _ Statement* _ "}" / FunctionDeclaration)
  / "unatomic" _ "{" _ Statement* _ "}"
  / VariableDeclaration StatementEnd?
  / IfStatement
  / ForStatement
  / WhileStatement
  / FunctionDeclaration
  / ReturnStatement
  / LoopControl
  / MapStatement
  / PMapStatement
  / ReduceStatement
  / PReduceStatement
  / FilterStatement
  / ObjectDeclaration
  / Expression StatementEnd?

IfStatement
  = "if" _ "constexpr"? _ "(" _ Expression _ ")" _ Block (_ "else" _ (Block / IfStatement))?

ForStatement
  = "for" _ "(" _ Identifier _ "<-" _ Expression (_ ("to" / "until") __ Expression)? _ ")" _ (LoopSpec _)* Block

WhileStatement
  = "while" _ "(" _ Expression _ ")" _ (LoopSpec _)* Block

MapStatement
  = "map" _ "(" _ Identifier _ "<-" _ Expression _ ")" _ Block

PMapStatement
  = "pmap" _ "(" _ (PMapBackend _ "," _)? Identifier _ "<-" _ Expression _ ")" _ Block

PMapBackend
  = "cpu" / "openmp" / "gpu" / "simd"

ReduceStatement
  = "reduce" _ "(" _ Identifier _ "<-" _ Expression _ "," _ Expression _ ")" _ Block

PReduceStatement
  = "preduce" _ "(" _ PMapBackend _ "," _ Identifier _ "," _ Identifier _ "<-" _ Expression _ "," _ Expression _ ")" _ Block

FilterStatement
  = "filter" _ "(" _ Identifier _ "<-" _ Expression _ ")" _ Block

ReturnStatement
  = "return" (__ Expression)? StatementEnd?

LoopControl
  = ("break" / "continue") ![A-Za-z0-9_] StatementEnd?

Block
  = "{" _ Statement* _ "}"

Expression
  = MatchExpression
  / AssignmentExpression

MatchExpression
  = PipelineExpression (_ "match" _ "{" _ MatchCase* _ "}")?

MatchCase
  = "case" __ Pattern (_ "|" _ Pattern)* (_ "if" __ Expression)? _ "=>" _ Expression

Pattern
  = "_"
  / "-" _ (FloatLiteral / IntegerLiteral)
  / Literal
  / (Identifier _ "." _)? Identifier (_ "(" _ Pattern (_ "," _ Pattern)* _ ")")?

AssignmentExpression
  = CoalesceExpression (_ ("=" / "<-" / "+=" / "-=" / "**=" / "*=" / "/=" / "%=" / "<<=" / ">>=" / "&=" / "|=" / "^=") _ Expression)?

CoalesceExpression
  = PipelineExpression (_ "??" _ CoalesceExpression)?   // Some/Ok payload, else the right side

PipelineExpression
  = (CollectionStage _ "<<|" _ OrExpression / OrExpression)
    (_ (">>|" _ (CollectionStage / OrExpression) / "<<|" _ OrExpression))*

CollectionStage
  = ("map" / "filter") _ "(" _ Expression _ ")"

OrExpression
  = AndExpression (_ "or" __ AndExpression)*

AndExpression
  = BitwiseOrExpression (_ "and" __ BitwiseOrExpression)*

BitwiseOrExpression
  = XorExpression (_ "|" _ XorExpression)*

XorExpression
  = BitwiseAndExpression (_ ("xor" / "^") _ BitwiseAndExpression)*

BitwiseAndExpression
  = EqualityExpression (_ "&" _ EqualityExpression)*

EqualityExpression
  = ComparisonExpression (_ ("==" / "!=") _ ComparisonExpression / __ "is" __ Pattern (_ "|" _ Pattern)*)*

ComparisonExpression
  = ShiftExpression (_ ("<=" / ">=" / "<" / ">") _ ShiftExpression)*   // a < b <= c is a < b and b <= c

ShiftExpression
  = AdditiveExpression (_ ("<<" / ">>") _ AdditiveExpression)*

AdditiveExpression
  = MultiplicativeExpression (_ ("+" / "-") _ MultiplicativeExpression)*

MultiplicativeExpression
  = PrefixExpression (_ ("*" / "/" / "%" / "@" / "inner" / "outer" / "tensor") _ PrefixExpression)*

PrefixExpression
  = ("++" / "--" / "<-" / "&mut" / "&" / "+" / "-" / "!" / "~" / "*") _ PrefixExpression
  / "await" ![A-Za-z0-9_] _ PrefixExpression
  / ("async" / "go") ![A-Za-z0-9_] _ PostfixExpression   // operand must be a call f(...)
  / PostfixExpression

PostfixExpression
  = PrimaryExpression (_ ("++" / "--" / "?" / IndexSuffix))*   // `e?` unwraps an Option/Result

IndexSuffix
  = "[" _ Expression (_ "," _ Expression)* _ "]"

PrimaryExpression
  = MacroCall
  / IfStatement
  / MapStatement
  / PMapStatement
  / ReduceStatement
  / PReduceStatement
  / FilterStatement
  / LambdaExpression
  / ShortLambda
  / NewExpression
  / ArrayLiteral
  / DictLiteral
  / SetLiteral
  / Block
  / "(" _ Expression (_ "," _ Expression)+ _ ")"
  / "(" _ Expression _ ")"
  / QualifiedName TemplateArguments? CallArguments?
  / Literal
  / InlineMath
  / BlockMath
  / "_"

LambdaExpression
  = "[" _ ("&" / "=" / IdentifierList?) _ "]" _ "(" _ LambdaParameters? _ ")" _ "->" _ Block

ShortLambda
  = "(" _ LambdaParameters? _ ")" _ "->" _ (Block / Expression)   // captures by value, like [=]

LambdaParameters
  = LambdaParameter (_ "," _ LambdaParameter)*

LambdaParameter
  = Identifier (_ ":" _ Type)?

NewExpression
  = "new" __ QualifiedTypeName TemplateArguments? (_ "[" _ Expression (_ "," _ Expression)* _ "]" / CallArguments)?

ArrayLiteral
  = "[" _ (Expression (_ ".." _ Expression / (_ "," _ Expression)*))? _ "]"

DictLiteral
  = "{" _ DictEntry (_ "," _ DictEntry)* (_ ",")? _ "}"
  / "{" _ "}"

DictEntry
  = Expression _ ":" _ Expression

SetLiteral
  = "{" _ Expression (_ "," _ Expression)* _ "," _ "}"
  / "{" _ Expression (_ "," _ Expression)+ _ "}"

CallArguments
  = "(" _ (CallArgument (_ "," _ CallArgument)*)? _ ")"

CallArgument
  = Identifier _ "=" !"=" _ Expression   // named argument
  / Expression

TemplateArguments
  = "<" _ TemplateArgument (_ "," _ TemplateArgument)* _ ">"

TemplateArgument
  = Type
  / Literal

Type
  = TypePrimary (_ "?")?

TypePrimary
  = "box" __ Type
  / "&" _ "mut"? _ Type
  / "unsafe" _ "*" _ Type
  / FunctionType
  / "(" _ Type _ ")"
  / QualifiedTypeName (TemplateArguments / "[" _ Type _ "]")?

QualifiedTypeName
  = Identifier (_ "." _ Identifier)*

FunctionType
  = "(" _ (Type (_ "," _ Type)*)? _ ")" _ "=>" _ Type

Literal
  = BooleanLiteral
  / CharLiteral
  / RegexLiteral
  / StringLiteral
  / HexLiteral
  / BinaryLiteral
  / OctalLiteral
  / FloatLiteral
  / IntegerLiteral

MathStatements
  = "math" ![A-Za-z0-9_] _ "{" _ (MathLine _)* "}" _

MathLine
  = ("return" ![A-Za-z0-9_] / "\\"? Identifier [ \t]* (MathIndex [ \t]* "=" / ":"? "="))
    [ \t]* MathPart+ (";" / [\r\n] / &"}")

MathPart
  = Comment / MathGroup / MathIndex / ![(){}[\];\r\n] .

MathGroup
  = "(" MathInner* ")" / "{" MathInner* "}"

MathIndex
  = "[" MathInner* "]"

MathInner
  = Comment / MathGroup / MathIndex / ![(){}[\]] .

InlineMath
  = "$" (!"$" .)* "$"

BlockMath
  = "$$" (!"$$" .)* "$$"

IdentifierList
  = Identifier (_ "," _ Identifier)*

QualifiedName
  = Identifier (_ "." _ MemberName)*

// After '.' (and as a method name) keywords are ordinary names: frame.filter(...), xs.map(...).
MemberName
  = [A-Za-z_\u0080-\uFFFF] [A-Za-z0-9_\u0080-\uFFFF]*

Identifier
  = !ReservedWord [A-Za-z_\u0080-\uFFFF] [A-Za-z0-9_\u0080-\uFFFF]*
  / "box"

ReservedWord
  = ("abstract" / "case" / "catch" / "class" / "def" / "do" / "else" /
     "extends" / "external" / "false" / "final" / "finally" / "for" /
     "if" / "import" / "match" / "mut" / "new" / "null" / "object" /
     "return" / "super" / "template" / "this" / "true" / "typename" /
     "unsafe" / "unatomic" / "val" / "var" / "while" / "preduce" /
     "async" / "await" / "go" / "break" / "continue" / "enum") ![A-Za-z0-9_]

IntegralType
  = "Int" / "Long" / "Short" / "Byte" / "Boolean" / "Bool" / "bool" / FixedIntegerType

FixedIntegerType
  = ("ui" / "i") ("8" / "16" / "32" / "64" / "128" / "256" / "512" / "1024")

BooleanLiteral
  = "true" / "false"

StringLiteral
  = [uU] "\"" ("\\" . / !"\"" .)* "\""
  / "\"" ("\\" . / Interpolation / !"\"" .)* "\""

Interpolation
  = "${" _ Expression (":" FormatSpec)? _ "}"   // plain (non-u) strings only

FormatSpec
  = (. [<>^] / [<>^])? [+ ]? [0-9]* ("." [0-9]+)? [dxXobfFeEgGrs%]?

RegexLiteral
  = [rR] "\"" (!"\"" .)* "\""

CharLiteral
  = "'" ("\\" . / !"'" .) "'"

HexLiteral
  = "0" [xX] [0-9a-fA-F]+

BinaryLiteral
  = "0" [bB] [01]+

OctalLiteral
  = "0" [oO] [0-7]+

FloatLiteral
  = [0-9]+ "." !"." [0-9]* ([eE] [+-]? [0-9]+)? [fF]?
  / [0-9]+ [eE] [+-]? [0-9]+ [fF]?

IntegerLiteral
  = [0-9]+

StatementEnd
  = _ ";" _

_
  = ([ \t\r\n\v\f] / Comment)*

__
  = ([ \t\r\n\v\f] / Comment)+

Comment
  = "//" (![\r\n] .)*
  / "/*" (!"*/" .)* "*/"

LatexCommand
  = "\\" [A-Za-z]+ ("{" [A-Za-z]+ "}")? / Identifier
