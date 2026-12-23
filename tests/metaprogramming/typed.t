typed macro requireInt(x) { require type(x) == Int; }
typed macro compatible(x, y) { require dim(x, 1) == dim(y, 0); }
typed macro twice(x): Int { yield x + x; }
typed macro ordered(x, y): Int { yield y + x + y; }
typed macro badType(x): Int { yield "wrong"; }
typed macro badName(x): Int { yield missingValue + x; }
typed macro typeTag(x): Int { when type(x) == Int yield 1; when type(x) == Double yield 2; }
typed macro convertValue(x) { when type(x) == Int yield 1.5; when type(x) == Double yield "ok"; }
typed macro A(x) { yield B!(x); }
typed macro B(x) { yield A!(x); }
typed macro deep(x) { yield deep!(x + 1); }
typed macro wide(x) { yield x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x + x; }
typed macro identityOf(x) { yield x; }
typed macro known(x): Int { when known(x) yield value(x); yield -1; }
