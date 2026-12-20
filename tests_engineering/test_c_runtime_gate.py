"""C runtime checks require both valid output and real collections."""
import pytest

from engineering import c_runtime_gate as gate


def test_gc_counts_are_case_specific():
	report = '[mem:concurrent] gc=67(full=35,young=32) boxes=123'
	assert gate.check_gc('c_gc_concurrent', report) == (35, 32)
	for bad in ('', report + '\n' + report, report.replace('concurrent', 'promoted'),
				report.replace('gc=67', 'gc=68'), '[mem:concurrent] gc=66(full=34,young=32)',
				'[mem:concurrent] gc=66(full=35,young=31)'):
		with pytest.raises(ValueError):
			gate.check_gc('c_gc_concurrent', bad)


def test_only_gc_cases_may_write_one_report_to_stderr():
	report = '[mem:auto] gc=2(full=2,young=0) heap=3MB str=514(3897B)'
	assert gate.check_stderr('c_gc_auto', '\n' + report + '\r\n') == (2, 0)
	assert gate.check_stderr('sync', '') is None
	for bad in (report + '\nwarning', 'warning\n' + report, report + ' warning'):
		with pytest.raises(ValueError):
			gate.check_stderr('c_gc_auto', bad)
	for bad in (report, 'warning', '\n'):
		with pytest.raises(ValueError):
			gate.check_stderr('sync', bad)


@pytest.mark.parametrize('case_id,suffix', [('c_counter_abi', '__fast'), ('c_counter_normal', '')])
def test_counter_must_be_in_the_called_function(case_id, suffix):
	name = '__atl_func_1' + suffix
	call = f'    call {name}\n'
	label = f'{name}:\n'
	body = '    mov r12, [rbp + -8]  ; load counter\n    ret\n'
	gate.check_counter_asm(case_id, call + label + body)
	for bad in (body, label * 2 + body, label + '    ret\n' + body, label + 'global other\nother:\n' + body):
		with pytest.raises(ValueError):
			gate.check_counter_asm(case_id, call + bad)


def test_c_runtime_cases_have_distinct_ids_and_sources():
	cases = (*gate.suite.RUN_CASES, *gate.C_CASES)
	assert len({case.id for case in cases}) == len(cases)
	assert gate.GC_MINIMUM.keys() <= {case.id for case in gate.C_CASES}
	for case in cases:
		assert case.expect and (gate.suite.CASES_DIR / case.entry).is_file()


def test_gc_auto_exercises_the_default_budget():
	case = next(c for c in gate.C_CASES if c.id == 'c_gc_auto')
	source = (gate.suite.CASES_DIR / case.entry).read_text(encoding='utf-8')
	assert 'gc_collect' not in source and 'gc_set_min_budget' not in source
	assert gate.check_gc(case.id, '[mem:auto] gc=2(full=2,young=0)') == (2, 0)
	with pytest.raises(ValueError):
		gate.check_gc(case.id, '[mem:auto] gc=2(full=1,young=1)')
