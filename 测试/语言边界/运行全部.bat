@echo off
setlocal enabledelayedexpansion
chcp 65001 >nul
rem Atlanage 语言边界测试
rem 逐项编译并运行，结果写入 _结果.log
set "ATLV1=W:\ARTI_Language Actuators New_age(atlanage)\atlv1.exe"
set DIR=%~dp0
cd /d %DIR%
if not exist atl_rt.obj copy /Y "W:\ARTI_Language Actuators New_age(atlanage)\atl_rt.obj" . >nul
if not exist runtime.obj copy /Y "W:\ARTI_Language Actuators New_age(atlanage)\runtime.obj" . >nul

echo ==== ARTI_Language Actuators New_age(atlanage) 瑕疵探测 ==== > _结果.log
for %%f in (t01_*.at t02_*.at t03_*.at t04_*.at t05_*.at t06_*.at t06b_*.at t07_*.at t08_*.at t09_*.at t10_*.at) do (
    echo ========== %%~nf ========== >> _结果.log
    "%ATLV1%" "%%f" > "%%~nf.asm" 2> "%%~nf.err"
    if errorlevel 1 ( echo [编译失败] 见 %%~nf.err >> _结果.log ) else (
        "%ATLV1%" --obj "%%~nf.asm" --out="%%~nf.obj" >nul 2>&1
        "%ATLV1%" --link "%%~nf.obj" --out="%%~nf.exe" >nul 2>&1
        echo --- 输出 --- >> _结果.log
        "%%~nf.exe" >> _结果.log 2>&1
        echo [exit=!ERRORLEVEL!] >> _结果.log
    )
)
rem 崩溃类单独跑 (每文件独立)
for %%f in (t05b_*.at t09b_*.at t10b_*.at t11_*.at t12_*.at t13_*.at) do (
    echo ========== %%~nf (崩溃类) ========== >> _结果.log
    "%ATLV1%" "%%f" > "%%~nf.asm" 2> "%%~nf.err"
    if errorlevel 1 ( echo [编译失败] >> _结果.log ) else (
        "%ATLV1%" --obj "%%~nf.asm" --out="%%~nf.obj" >nul 2>&1
        "%ATLV1%" --link "%%~nf.obj" --out="%%~nf.exe" >nul 2>&1
        echo --- 输出 --- >> _结果.log
        "%%~nf.exe" >> _结果.log 2>&1
        echo [exit=!ERRORLEVEL!] >> _结果.log
    )
)
echo. >> _结果.log
echo 完成! 结果在 _结果.log >> _结果.log
type _结果.log | find /c "=========="
echo 完成, 详见 _结果.log
pause
