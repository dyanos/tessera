macro bracket {
    [$n:literal] => { $n };
}
def main(): Int = bracket![4)
