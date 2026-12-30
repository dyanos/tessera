import argparse
import os
import subprocess
import tempfile
from pathlib import Path


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("compiler", type=Path)
    parser.add_argument("--device", choices=["amd", "nvidia"])
    args = parser.parse_args()
    root = Path(__file__).resolve().parent
    sample = root / "positive/11_tensor/134_gpu_kernel.csec"

    def run(source, mode, vendor="", status=0, message="", launches=0):
        env = dict(os.environ, TESS_GPU=mode, TESS_GPU_VENDOR=vendor, TESS_GPU_TRACE="1")
        env.pop("TESS_GPU_MIN_ELEMENTS", None)
        p = subprocess.run([args.compiler.resolve(), "--run", "-O2", source], env=env,
                           capture_output=True, text=True, errors="replace", timeout=45)
        log = p.stdout + p.stderr
        if p.returncode != status or message not in log or log.count("status=0 kernel_ns=") != launches:
            raise RuntimeError(f"{source.name} ({mode}, {vendor}) returned {p.returncode}\n{log}")

    run(sample, "off")
    run(sample, "auto", "no-such-device")
    run(sample, "force", "no-such-device", 1, "requested GPU kernel execution failed")
    for name, diagnostic in [("capture", "capture-free"), ("shape", "equal input shapes")]:
        run(root / f"semantic_negative/gpu_kernel_{name}.csec", "off", status=1, message=diagnostic)
    if args.device:
        run(sample, "force", args.device, launches=4)
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / "fused.t"
        expr = "a"
        for _ in range(32):
            expr = f"({expr} * 0.5 + b)"
        path.write_text(f"""def main(): Int {{
    val a = new Tensor<Double, 262144>(0.0);
    val b = new Tensor<Double, 262144>(1.0);
    val z = {expr};
    if (sum(z) != 524287.9998779296875) {{ return 1; }}
    val x = new Tensor<Double, 512, 512>(2.0);
    val y = new Tensor<Double, 512, 512>(3.0);
    val p = x @ y;
    if (sum(p) != 805306368.0) {{ return 2; }}
    return 0;
}}
""", encoding="ascii")
        run(path, "off")
        if args.device:
            run(path, "auto", args.device, launches=2)
    print(f"Tensor kernel checks passed ({args.device or 'CPU and fallback'})")


if __name__ == "__main__":
    main()
