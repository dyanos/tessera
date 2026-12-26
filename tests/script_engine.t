import std.script;

def hostDouble(n: Int): Int = n * 2

def main(): Int {
    val isolated = newScriptEngine();
    if (!isolated.ready()) { println(isolated.error()); return 1; }
    if (isolated.bindSafe("doubleIt", hostDouble)) { return 11; }
    if (!isolated.exec("val base = 6;")) { println(isolated.error()); return 2; }
    if (isolated.evalInt("base * 7") != 42) { println(isolated.error()); return 3; }
    if (isolated.evalInt("missing") != 0 || isolated.error() == "") { return 4; }
    if (isolated.evalInt("base - 6") != 0 || isolated.error() != "") { return 5; }
    isolated.close();
    isolated.close();
    if (isolated.ready() || isolated.error() == "") { return 6; }

    val restricted = newScriptEngineWith(scriptRestricted());
    if (restricted.bindSensitive("privileged", hostDouble)) { return 12; }
    if (!restricted.bindSafe("doubleIt", hostDouble)) { println(restricted.error()); return 13; }
    if (restricted.evalInt("doubleIt(21)") != 42) { println(restricted.error()); return 14; }
    restricted.close();
    val limited = newScriptEngineWith(scriptMemoryLimited());
    if (!limited.bindSensitive("privileged", hostDouble)) { println(limited.error()); return 15; }
    if (limited.evalInt("privileged(21)") != 42) { return 16; }
    limited.close();
    val trusted = newScriptEngineWith(scriptFull());
    if (!trusted.ready()) { println(trusted.error()); return 7; }
    if (!trusted.bindSafe("doubleIt", hostDouble)) { println(trusted.error()); return 17; }
    if (trusted.evalInt("doubleIt(21)") != 42) { println(trusted.error()); return 18; }
    if (!trusted.exec("def twice(n: Int): Int { return n * 2; }")) { println(trusted.error()); return 8; }
    if (trusted.evalInt("twice(21)") != 42) { println(trusted.error()); return 9; }
    trusted.close();

    val invalid = newScriptEngineWith(99);
    if (invalid.ready() || invalid.error() == "") { return 10; }
    invalid.close();
    return 0;
}
