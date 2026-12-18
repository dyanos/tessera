// expect-error: exceeded the depth limit
macro loop { () => { loop!() }; }
def main(): Int = loop!()
