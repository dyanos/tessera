import std.script;
import macro std.script_bind;

[@Derive(ScriptStruct)]
struct Snapshot(id: Int, title: String) {}

[@Derive(ScriptStruct)]
struct Profile(rank: Int, owner: Snapshot) {}

def passObject(id: Long): Long = id

def objectScore(id: Long): Int {
    if (id == 42) { return 91; }
    return 0;
}

def checkObjects(engine: &ScriptEngine, full: Boolean): Boolean {
    if (engine.isFull() != full) { return false; }
    if (engine.bindObjectValue("hero", 42, scriptSafe()) != full) { return false; }
    if (engine.bindObject("passObject", passObject, scriptSafe()) != full) { return false; }
    if (engine.bindObjectInt("objectScore", objectScore, scriptSafe()) != full) { return false; }
    if (full) {
        return engine.evalObject("passObject(hero)") == 42 && engine.evalInt("objectScore(passObject(hero))") == 91;
    }
    return engine.evalObject("passObject(hero)") == 0 && engine.error() != "";
}

def checkProfile(engine: &ScriptEngine, full: Boolean): Boolean {
    val profile = new Profile(1, new Snapshot(42, "Ada"));
    if (bindProfile(&engine, "profile", &profile, scriptSafe()) != full) { return false; }
    if (full) {
        return engine.evalInt("profile.rank + profile.owner.id") == 43 && engine.evalString("profile.owner.title") == "Ada";
    }
    if (engine.evalInt("profile.rank") != 0 || engine.error() == "") { return false; }
    return engine.evalInt("profile.owner.id") == 0 && engine.error() != "";
}

def hostDouble(n: Int): Int = n * 2
def addInts(a: Int, b: Int): Int = a + b
def addFloats(a: Float, b: Float): Float = a + b
def addDoubles(a: Double, b: Double): Double = a + b
def greet(name: String): String = "Hi " + name
def invert(flag: Boolean): Boolean = !flag
def health(): Int = 42
interface Actor {
    def healthPoints(): Int;
    def updateHp(n: Int): Unit;
    def damage(n: Int): Unit;
}

class Avatar() implements Actor {
    def healthPoints(): Int = hp
    var hp: Int = 100;
    def updateHp(n: Int): Unit { hp = n; }
    def damage(n: Int): Unit { hp = hp - n; }
}

def readHp(actor: Actor): () => Int {
    val getter = [=]() -> { return actor.healthPoints(); };
    return getter;
}
def setHp(actor: Actor): (Int) => Unit {
    val setter = [=](n: Int) -> { actor.updateHp(n); };
    return setter;
}
def hurt(actor: Actor): (Int) => Unit {
    val action = [=](n: Int) -> { actor.damage(n); };
    return action;
}

def bonus(n: Int): () => Int {
    return [=]() -> { return n + 1; };
}

def bindAvatar(engine: &ScriptEngine, actor: Actor): Boolean {
    if (!engine.bindIntGetter("avatar.hp", readHp(actor), scriptSafe())) { return false; }
    if (!engine.bindIntAction("avatar.hp=", setHp(actor), scriptSafe())) { return false; }
    if (!engine.bindIntGetter("avatar.bonus", bonus(4), scriptSafe())) { return false; }
    return engine.bindIntAction("avatar.damage", hurt(actor), scriptSafe());
}
def checkDamage(amount: Int): Unit {
    assert(amount == 7);
}

def checkBindings(level: Int): Int {
    val engine = newScriptEngineWith(level);
    val safe = scriptSafe();
    if (!engine.bindInt2("add", addInts, safe)) { println(engine.error()); return 21; }
    if (!engine.bindFloat2("addF", addFloats, safe)) { println(engine.error()); return 22; }
    if (!engine.bindDouble2("addD", addDoubles, safe)) { println(engine.error()); return 23; }
    if (!engine.bindString("hello", greet, safe)) { println(engine.error()); return 24; }
    if (!engine.bindBoolean("flip", invert, safe)) { println(engine.error()); return 25; }
    if (!engine.bindIntValue("offset", 2, safe)) { println(engine.error()); return 26; }
    if (!engine.bindFloatValue("position.x", 1.5f, safe)) { println(engine.error()); return 27; }
    if (!engine.bindDoubleValue("distance", 2.5, safe)) { println(engine.error()); return 28; }
    if (!engine.bindStringValue("who", "Tessera", safe)) { println(engine.error()); return 29; }
    if (!engine.bindBooleanValue("enabled", false, safe)) { println(engine.error()); return 30; }
    if (!engine.bindIntGetter("player.hp", health, safe)) { println(engine.error()); return 31; }
    if (!engine.bindIntAction("player.damage", checkDamage, safe)) { println(engine.error()); return 32; }
    if (engine.evalInt("add(40, offset)") != 42) { println(engine.error()); return 33; }
    if (engine.evalFloat("addF(position.x, 2.5f)") != 4.0f) { println(engine.error()); return 34; }
    if (engine.evalDouble("addD(distance, 1.5)") != 4.0) { println(engine.error()); return 35; }
    if (engine.evalString("hello(who)") != "Hi Tessera") { println(engine.error()); return 36; }
    if (!engine.evalBoolean("flip(enabled)")) { println(engine.error()); return 37; }
    if (engine.evalFloat("player.hp") != 0.0f || engine.error() == "") { return 38; }
    if (engine.evalInt("player.hp") != 42 || engine.error() != "") { println(engine.error()); return 39; }
    if (!engine.exec("player.damage(7);")) { println(engine.error()); return 40; }
    val actor: Actor = new Avatar();
    if (!bindAvatar(&engine, actor)) { println(engine.error()); return 41; }
    if (!engine.exec("avatar.hp = 50; avatar.damage(8);")) { println(engine.error()); return 42; }
    if (actor.healthPoints() != 42 || engine.evalInt("avatar.hp") != 42) { return 43; }
    if (engine.evalInt("avatar.bonus") != 5) { return 44; }
    val stats = new Snapshot(77, "Ada");
    if (!bindSnapshot(&engine, "stats", &stats, safe)) { return 45; }
    if (engine.evalString("stats.title") != "Ada" || engine.evalInt("stats.id") != 77) { return 46; }
    if (!checkProfile(&engine, level == scriptFull())) { println(engine.error()); return 47; }
    if (!checkObjects(&engine, level == scriptFull())) { println(engine.error()); return 49; }
    engine.close();
    return 0;
}

def main(): Int {
    val isolated = newScriptEngine();
    if (!isolated.ready()) { println(isolated.error()); return 1; }
    if (!checkProfile(&isolated, false)) { return 48; }
    if (!checkObjects(&isolated, false)) { return 50; }
    if (isolated.bindSafe("doubleIt", hostDouble)) { return 11; }
    if (isolated.bindInt2("add", addInts, scriptSafe())) { return 19; }
    if (!isolated.exec("val base = 6;")) { println(isolated.error()); return 2; }
    if (isolated.evalInt("base * 7") != 42) { println(isolated.error()); return 3; }
    if (isolated.evalInt("missing") != 0 || isolated.error() == "") { return 4; }
    if (isolated.evalInt("base - 6") != 0 || isolated.error() != "") { return 5; }
    isolated.close();
    isolated.close();
    if (isolated.ready() || isolated.error() == "") { return 6; }

    val restricted = newScriptEngineWith(scriptRestricted());
    if (restricted.bindInt2("add", addInts, scriptSensitive())) { return 20; }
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
    val a = checkBindings(scriptRestricted());
    if (a != 0) { return a; }
    val b = checkBindings(scriptMemoryLimited());
    if (b != 0) { return b; }
    return checkBindings(scriptFull());
}
