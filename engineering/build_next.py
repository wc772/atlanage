"""Build a paired AT compiler/runtime in a separate directory from a working seed."""
import argparse
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[1]


def run(stage, *args, stdout=None):
    print(">", *args, flush=True)
    subprocess.run(args, cwd=stage, timeout=1800, check=True, stdout=stdout)


def build_runtime(seed, stage, sources):
    runtime = stage / "atl_rt.obj"
    with (stage / "_atl_build.asm").open("wb") as stream:
        run(stage, seed, sources / "atl_rt.at", stdout=stream)
    for script in ("_strip_tmp.py", "_rt_fix.py"):
        run(stage, sys.executable, ROOT / script)
    command = (seed, "-obj", "_atl_build.asm", "-out=atl_rt.obj")
    print(">", *command, flush=True)
    assembly = subprocess.run(command, cwd=stage, timeout=1800, stderr=subprocess.PIPE)
    if assembly.stderr:
        sys.stderr.buffer.write(assembly.stderr)
    assembly.check_returncode()
    if b"[asm-len-soft]" in assembly.stderr and b"enc=0" in assembly.stderr:
        raise RuntimeError("runtime contains an instruction with no encoding")
    if runtime.stat().st_size < 100000:
        raise RuntimeError("runtime build incomplete")
    return runtime


def build(seed, output):
    seed = seed.resolve(strict=True)
    output = output.resolve()
    if output in (ROOT, seed.parent):
        raise ValueError("build output must be separate from the seed and project root")
    output.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory(dir=output, prefix="stage-") as tmp:
        stage = Path(tmp)

        compiler = stage / "AT-V2.exe"
        shutil.copy2(seed, compiler)
        shutil.copytree(ROOT / "标准库", stage / "标准库")
        (stage / "工具").mkdir()
        shutil.copy2(ROOT / "工具/at_interop.py", stage / "工具")
        sources = stage / "self-hosted"
        sources.mkdir()
        for path in (ROOT / "self-hosted").glob("atl*.at"):
            shutil.copy2(path, sources)
        runtime = build_runtime(seed, stage, sources)
        run(stage, compiler, "-exe", sources / "atlv1.at", "-out=candidate.exe")
        candidate = stage / "candidate.exe"
        run(stage, candidate, "-check", sources / "atlv1.at")
        shutil.copytree(stage / "标准库", output / "标准库", dirs_exist_ok=True)
        (output / "工具").mkdir(exist_ok=True)
        shutil.copy2(stage / "工具/at_interop.py", output / "工具")
        shutil.copy2(runtime, output)
        shutil.copy2(candidate, output / "AT-V2.exe")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--seed", type=Path, default=ROOT / "release/atlanage-next/AT-V2.exe")
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    build(args.seed, args.out)
