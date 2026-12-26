macro getter {
    ($name:ident, $value:expr) => { def $name(): Int = $value };
}

class Data {
    getter!(left, 2);
    getter![right, 5];
}

def main(): Int {
    val data = new Data();
    return data.left() + data.right() - 7;
}
