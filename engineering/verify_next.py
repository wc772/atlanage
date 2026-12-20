"""Exercise the compiler, runtime, standard library and deployed language adapter together."""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from build_next import ROOT, build


def verify(compiler, jobs, gpu, atm_only=False):
    compiler = compiler.resolve(strict=True)
    env = dict(os.environ, ATL_TEST_CC=str(compiler), ATL_TEST_REAL_CC=str(compiler))

    def run(*args):
        print(">", *args, flush=True)
        subprocess.run(args, cwd=ROOT, env=env, check=True, timeout=3600)

    if atm_only:
        run(sys.executable, "tests_engineering/language_next.py", compiler,
            "Language.test_atm", "Language.test_conflicts", "Language.test_automatic_tasks",
            "Language.test_dependent", "Language.test_merge", "Language.test_parallel")
        run(sys.executable, "tests_engineering/compiler_depth.py", compiler,
            "Depth.test_schedule_scope", "Depth.test_atm_boundaries", "Depth.test_atm_branch",
            "Depth.test_atm_async_conflict", "Depth.test_parallel_semantics", "Depth.test_merge_scopes",
            "Depth.test_millisecond_wait", "Depth.test_atm_off", "Depth.test_atm_reuse",
            "Depth.test_atm_parameters", "Depth.test_atm_vector_loop", "Depth.test_file_workers",
            "Depth.test_atm_expression", "Depth.test_atm_map", "Depth.test_atm_serial_dependency",
            "Depth.test_atm_cpu_vector", "Depth.test_atm_budget", "Depth.test_atm_target_share",
            "Depth.test_atm_bad_configuration", "Depth.test_atm_waves",
            "Depth.test_atm_scoped_workers", "Depth.test_atm_gpu_import", "Depth.test_atm_gpu_failure",
            "Depth.test_atm_map_exception")
        run(sys.executable, "tests_engineering/static_numeric.py", compiler,
            "StaticNumeric.test_static_tasks", "StaticNumeric.test_broadcast",
            "StaticNumeric.test_atm_counter_overflow")
    else:
        for name in ("loop_syntax", "language_next", "compiler_depth", "static_numeric", "foreign_programs"):
            run(sys.executable, f"tests_engineering/{name}.py", compiler)
        run(sys.executable, "-m", "pytest", "-q", "tests_engineering/test_compiler.py",
            "tests_engineering/test_differential.py", "tests_engineering/test_native_gate.py",
            "tests_engineering/test_native_integrity.py")
    if gpu:
        verify_gpu(compiler)
    if not atm_only:
        run(sys.executable, "run_tests_native.py", "--cc", compiler, "--jobs", str(jobs),
            "--out", "temp/next-verified")


def verify_gpu(compiler):
    expected = {
        "gpu_vector": ["[5, 3, 306]", "[-3, -7, 294]", "[4, -10, 1800]", "[5, 3, 306]"],
        "atm_loop": ["GPU 0 24573 8192", "CPU 4.500000 6.500000 2"],
        "atm_static": ["GPU 6 -24570 8193 0", "GPU 3 -24573 8193 0"],
        "atm_vector": ["GPU 0 24573", "CPU [4, 6]"],
        "atm_session": ["GPU -3 24570", "GPU -4 11", "GPU 2 23 1 3 65544",
                        "CPU 2 23", "0 0", "GPU 102 2 4"],
        "atm_hybrid": ["CPU+GPU 131073 0 131073 true true true"],
        "gpu_task": ["[4, -10, 1800]", "[-2147483648, 2147483647]"],
    }
    with tempfile.TemporaryDirectory(dir=ROOT / "temp") as folder:
        for name, lines in expected.items():
            exe = Path(folder) / (name + ".exe")
            subprocess.run([compiler, "-exe", f"tests_engineering/{name}.at", f"-out={exe}"],
                           cwd=ROOT, timeout=120, check=True)
            actual = subprocess.check_output([exe], timeout=60, cwd=ROOT).decode().splitlines()
            print(name, actual, flush=True)
            if actual[-len(lines):] != lines:
                raise RuntimeError(f"unexpected OpenCL output: {name}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--cc", type=Path, default=ROOT / "release/atlanage-next/AT-V2.exe")
    parser.add_argument("--build", type=Path, help="build in a separate directory before testing")
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--gpu", action="store_true", help="require a working physical OpenCL GPU")
    parser.add_argument("--atm-only", action="store_true", help="run the focused scheduling suite")
    args = parser.parse_args()
    (ROOT / "temp").mkdir(exist_ok=True)
    if args.build:
        build(args.cc, args.build)
        args.cc = args.build / "AT-V2.exe"
    verify(args.cc, args.jobs, args.gpu, args.atm_only)
