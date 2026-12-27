def main(): Int {
    val s = "${   }";
    if (s.length != 6) { return 1; }
    if ("${42: 4d}" != "  42") { return 2; }
    if ("${'}'}" != "}" or "${'{'}" != "{") { return 3; }
    if ("${'"'}" != "\"" or "${'\\'}" != "\\") { return 4; }
    if ("${42 /* " } */:>4d}" != "  42") { return 5; }
    if ("${42:>}" != "42") { return 6; }
    if ("${"a$${1}"}" != "a$1") { return 7; }
    if ("${{42}:d}" != "42") { return 8; }
    if ("${42:{>4d}" != "{{42" or "${42:}<4d}" != "42}}") { return 9; }
    if ("${42:">4d}" != "\"\"42") { return 10; }
    if ("${"x${42:{>4d}"}" != "x{{42") { return 11; }
    if ("${84 / 2::>4d}" != "::42") { return 12; }
    if ("${{1:42}[1]:>4d}" != "  42") { return 13; }
    if ("abc\0".length != 3) { return 14; }
    if ("${"a${"}" != "a${") { return 15; }
    return 0;
}
