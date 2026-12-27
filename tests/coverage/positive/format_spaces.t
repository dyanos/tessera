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
    return 0;
}
