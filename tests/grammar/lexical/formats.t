def main(): Int {
    val v = 3.5;
    if ("${v:.1F} ${v:.1E} ${v:.1e}" != "3.5 3.5E+00 3.5e+00") { return 1; }
    if ("${v:.2g} ${v:.2G} ${"ok":s} ${7: d}" != "3.5 3.5 ok  7") { return 2; }
    if ("${"v=${v:.1f}":*^7}" != "*v=3.5*") { return 3; }
    return 0;
}
