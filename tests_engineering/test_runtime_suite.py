"""运行程序不能靠正确的 stdout 和退出码掩盖额外诊断。"""
from types import SimpleNamespace

import pytest

from engineering import runtime_suite as suite


@pytest.mark.parametrize("phase", ["first", "repeat", "module"])
def test_runtime_diagnostic_fails_even_when_output_matches(tmp_path, monkeypatch, phase):
    case = suite.RunCase("trial", "case_try_exit.at", ("ok",))

    def simulate(cmd, cwd, timeout):
        if "-exe" in cmd:
            (cwd / "app.exe").touch()
            out, err = "", ""
        else:
            out, err = "ok\n", "unexpected diagnostic\n"
        return dict(rc=0, stdout=out, stderr=err, timed_out=False, duration_ms=1)

    monkeypatch.setattr(suite, "_run_proc", simulate)
    if phase == "first":
        result = suite.run_run_case(case, tmp_path / "cc.exe", tmp_path, 1, 1)
    elif phase == "repeat":
        result = dict(status="pass", steps=[], checks=[])
        suite.repeat_case(case, tmp_path, SimpleNamespace(repeat=3, run_timeout=1), result)
        assert result["repeat_passed"] == 1
        assert result["steps"][-1]["iteration"] == 2
    else:
        module = suite.ModuleCase(id="module", desc="diagnostic", steps=(
            suite.Step("copy", (case.entry, "app.exe")),
            suite.Step("run", ("app.exe",), case.expect),
        ))
        result = suite.run_module_case(module, tmp_path / "cc.exe", tmp_path, 1, 1)
    assert result["status"] == "fail"
    assert result["steps"][-1]["stderr"] == "unexpected diagnostic\n"
