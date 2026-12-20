"""独立校验销售协议的边界、绝对行号和并列语义。"""
from engineering import app_suite as app


def fixture(name):
    case = next(c for c in app.CASES if c.id == name)
    data = app.case_input(case)
    return data, app.expected_for(case, data)


def test_zero_tie_and_empty_filter_have_different_winners():
    _, (rc, zero) = fixture("zero_tie")
    assert rc == 0
    assert zero[3:6] == ["KEY=first|2|0|0", "KEY=second|1|0|0", "TOP=first|0"]
    _, (_, filtered) = fixture("filtered_all")
    assert filtered[3:6] == ["TOP=-|0", "FILTERED=0", "TOTAL=0"]


def test_split_data_crosses_real_byte_boundaries():
    data, (rc, lines) = fixture("split_records")
    n = app.BLOCK
    assert data[n-1:n+2] == "华".encode()
    assert data[2*n-2:2*n+2] == b"1234"
    assert data[3*n-1:3*n+1] == b"\r\n"
    assert not data.endswith(b"\n")
    assert rc == 0
    assert lines[1:4] == ["RECORDS=4", "SKIPPED=3", "KEY=华北|2|1234|1224"]
    assert lines[-4:] == ["TOP=华北|1234", "FILTERED=3", "TOTAL=2469", "APP_SALES_END"]


def test_final_newline_and_absolute_bad_line():
    data, (_, lines) = fixture("exact_block")
    assert len(data) == app.BLOCK
    assert lines[1:3] == ["RECORDS=16384", "SKIPPED=1"]
    _, error = fixture("late_error")
    assert error == (3, ["APP_SALES_ERROR=BAD_RECORD:16387"])


def test_large_dataset_filters_only_some_channels():
    data, (rc, lines) = fixture("large_sales")
    assert len(data) > 1 << 20 and rc == 0
    assert lines[1:3] == ["RECORDS=100000", "SKIPPED=1"]
    assert lines[-3] == "FILTERED=16"


def test_decimal_boundaries_and_overflow_are_checked_before_aggregation():
    assert fixture("decimal")[1][1][3:5] == ["KEY=A|1|10|10", "TOP=A|10"]
    assert fixture("i64_max")[1][1][-2] == "TOTAL=9223372036854775807"
    assert fixture("amount_overflow")[1] == (3, ["APP_SALES_ERROR=BAD_RECORD:1"])
    assert fixture("total_overflow")[1] == (3, ["APP_SALES_ERROR=BAD_RECORD:2"])
    assert fixture("threshold_overflow")[1] == (2, ["APP_SALES_ERROR=BAD_THRESHOLD"])
    assert app.parse_dataset("A|" + "0" * 5000 + "8") == (0, [("A", 8)], None)
