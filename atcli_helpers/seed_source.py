"""Stage the compiler sources for the pre-migration bootstrap binary only."""
import re
import subprocess
from pathlib import Path


_TOKEN = re.compile(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|'
                    r'(?<![\w.])假如(?=\s*\()', re.S)


def stage_seed(root, target):
    target = Path(target)
    target.mkdir(parents=True, exist_ok=True)
    names = {"假如": "循环"}
    for source in (Path(root) / "self-hosted").glob("atl*.at"):
        text = source.read_text(encoding="utf-8")
        text = re.sub(r"(?m)^导入\.文件\(", "引用.文件(", text)
        text = _TOKEN.sub(lambda m: names.get(m[0], m[0]), text)
        (target / source.name).write_text(text, encoding="utf-8", newline="")
    return str(target / "atlv1.at")


def source_for_seed(root, tmp, seed, filename):
    target = Path(tmp) / ("seed-" + Path(filename).stem)
    target.mkdir(parents=True, exist_ok=True)
    probe = target / "probe.at"
    probe.write_text("假如(假){ 继续; };", encoding="utf-8")
    result = subprocess.run([seed, "-check", str(probe)], cwd=root,
                            capture_output=True, timeout=30)
    if result.returncode == 0:
        return str(Path(root) / "self-hosted" / filename)
    probe.write_text("循环(假){ 继续; };", encoding="utf-8")
    subprocess.run([seed, "-check", str(probe)], cwd=root, check=True,
                   capture_output=True, timeout=30)
    stage_seed(root, target)
    return str(target / filename)
