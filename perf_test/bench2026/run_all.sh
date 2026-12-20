#!/bin/bash
# 全语言基准跑 3 轮, 输出原始结果供汇总取最小值
# 用法: ./run_all.sh [轮数]
cd "$(dirname "$0")" || exit 1
ROUNDS=${1:-3}
OUT=results_raw.txt
: > "$OUT"

RSCRIPT="/c/Program Files/R/R-4.6.1/bin/Rscript.exe"
export PATH="/c/Users/31243/sdk/go1.25.0/bin:$PATH"

run_one() {
    local tag="$1"; shift
    for ((r=1; r<=ROUNDS; r++)); do
        timeout 300 "$@" 2>/dev/null | while IFS= read -r line; do
            case "$line" in
                *"|"*"|"*) echo "$tag|$line" >> "$OUT" ;;
            esac
        done
    done
    echo "  [$tag] 完成"
}

echo "=== 基准采集 ($ROUNDS 轮, 取各项最小值) ==="
run_one "AT"        ./bench_at.exe
run_one "C-O0"      ./bench_c_o0.exe 20000000
run_one "C-O2"      ./bench_c_o2.exe 20000000
run_one "Go"        ./bench_go.exe
run_one "Python"    python bench.py
run_one "R"         "$RSCRIPT" bench.R

echo "=== 采集完成: $(wc -l < "$OUT") 条记录 ==="
