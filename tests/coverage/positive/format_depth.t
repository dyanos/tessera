def main(): Int {
    val a = [3, 5, 7];
    if ("${(a[1] + 1):04d}" != "0006") { return 1; }
    if ("${"v=\"${a[0]}\"":s}" != "v=\"3\"") { return 2; }
    if ("${7:*^5}" != "**7**") { return 3; }
    return 0;
}
