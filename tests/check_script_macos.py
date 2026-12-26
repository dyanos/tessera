import ctypes
import pathlib
import plistlib
import shutil
import subprocess
import sys
import tempfile


def run(*args):
    return subprocess.run(args, check=True, stdout=subprocess.PIPE).stdout


def expect_closed(api):
    for level in range(3):
        engine = api.tess_script_create_with(level)
        if engine:
            api.tess_script_close(engine)
            raise RuntimeError(f"Unprotected worker accepted at level {level}")
        if not api.tess_script_error(None):
            raise RuntimeError("No worker startup diagnostic")


def main():
    source = pathlib.Path(sys.argv[1]).resolve()
    bundle = source / "TesseraScript.app"
    service = pathlib.Path("Contents/XPCServices/Worker.xpc")
    run("codesign", "--verify", "--strict", "--deep", bundle)
    entitlements = run("codesign", "-d", "--entitlements", "-", "--xml", bundle / service)
    if plistlib.loads(entitlements) != {"com.apple.security.app-sandbox": True}:
        raise RuntimeError("Unexpected XPC service entitlements")

    with tempfile.TemporaryDirectory() as temp:
        stage = pathlib.Path(temp).resolve()
        binary = "Tessera.Engine.dylib"
        shutil.copy2(source / binary, stage / binary)
        shutil.copy2(source / "libSystem.Native.dylib", stage / "libSystem.Native.dylib")
        api = ctypes.CDLL(str(stage / binary))
        api.tess_script_create_with.argtypes = [ctypes.c_int]
        api.tess_script_create_with.restype = ctypes.c_void_p
        api.tess_script_error.argtypes = [ctypes.c_void_p]
        api.tess_script_error.restype = ctypes.c_char_p
        api.tess_script_close.argtypes = [ctypes.c_void_p]
        api.tess_script_close.restype = None
        expect_closed(api)

        app = shutil.copytree(bundle, stage / bundle.name)
        engine = api.tess_script_create_with(0)
        if not engine:
            raise RuntimeError(api.tess_script_error(None))
        api.tess_script_close(engine)

        app.rename(stage / "original.app")
        app = shutil.copytree(bundle, stage / bundle.name)
        run("codesign", "--force", "--sign", "-", "--options", "runtime", app / service)
        run("codesign", "--force", "--sign", "-", "--options", "runtime", app)
        run("codesign", "--verify", "--strict", "--deep", app)
        if run("codesign", "-d", "--entitlements", "-", "--xml", app / service):
            raise RuntimeError("Test worker still carries entitlements")
        expect_closed(api)


if __name__ == "__main__":
    main()
