def main(): Int {
    val path = "probe.txt";
    System.IO.File.writeAllText(path, "a");
    System.IO.File.appendAllText(path, "b");
    if (!System.IO.File.exists(path) or System.IO.File.readAllText(path) != "ab") { return 1; }
    System.IO.File.delete(path);
    System.IO.File.WriteAllText(path, "c");
    System.IO.File.Delete(path);
    if (System.IO.File.Exists(path)) { return 2; }
    return 0;
}
