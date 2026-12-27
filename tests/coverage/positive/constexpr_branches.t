def chosen(): Int {
    if constexpr (false) { return 1; } else { return 40; }
}

def skipped(): Int {
    if constexpr (false) { return 1; }
    return 2;
}

def main(): Int {
    if (chosen() + skipped() != 42) { return 1; }
    if constexpr (true) { return 0; } else { return 2; }
}
