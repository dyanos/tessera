def main(): Int {
    val n = 2;
    if (U"${n}\n" != "\${n}\n" or u"${n}" != "\${n}" or "${n}" != "2") { return 1; }
    if (R"\n" != "\\n" or r"\t" != "\\t") { return 2; }
    val s = "a27";
    val digits = s match { case R"a\d+" => 4; case _ => 0; };
    val miss = s match { case r"b.*" => 0; case _ => 2; };
    if (digits != 4 or miss != 2) { return 3; }
    return 0;
}
