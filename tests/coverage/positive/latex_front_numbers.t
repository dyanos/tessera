def main(): Int {
    if ($$0b101 + 0O17 + 0x10 + 052 + 08$$ != 86.0) { return 1; }
    if ($$2147483648$$ != 2147483648.0) { return 2; }
    if ($$1e-8$$ <= 0.0 or $$2.5f$$ != 2.5) { return 3; }
    if ($$\left[ {+6} \div 3 \right]$$ != 2.0) { return 4; }
    if (!$$2 = 2$$ or $$1 = 2$$) { return 5; }
    if (!$$1 < 2$$ or !$$2 > 1$$ or !$$1 <= 1$$ or !$$1 >= 1$$ or !$$1 != 2$$) { return 6; }
    if (!$$1 \leq 1$$ or !$$1 \geq 1$$ or !$$1 \neq 2$$) { return 7; }
    if ($$2 \leq 1$$ or $$1 \geq 2$$ or $$1 \neq 1$$) { return 8; }
    if ($$\sum^{3}_{i=1} i$$ != 6.0) { return 9; }
    if ($\prod^{4}_{i=1} i$ != 24.0) { return 10; }
    val x_i = 14;
    val x_1 = 28;
    if ($x _ {i} + x _ {1}$ != 42) { return 11; }
    return 0;
}
