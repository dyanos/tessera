macro lit { ($v:literal) => { 1 }; }
def main(): Int {
    return lit!(true) + lit!(false) + lit!(r"[a-z]") + lit!('a') + lit!(0o7) + lit!(1.0f) - 6;
}
