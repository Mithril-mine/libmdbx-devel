"""Тесты llvm-cov → lcov конвертера (tools/llvm_cov_to_lcov.py).

Семантика — llvm-cov export -format=lcov (LineCoverageStats/
LineCoverageIterator): в tracefile попадает каждая инструментированная
строка с реальным счётчиком, нули включительно (issue https://github.com/Mithril-mine/libmdbx-devel/issues/660).
"""

import json
import os
import subprocess
import sys

TOOLS = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                     "tools")


def _run(json_doc, root="", extra=None):
    p = os.path.join(TOOLS, "llvm_cov_to_lcov.py")
    src = "/tmp/llvmcov_test.json" if os.path.exists("/tmp") else "llvmcov_test.json"
    with open(src, "w", encoding="utf-8") as fh:
        json.dump(json_doc, fh)
    r = subprocess.run([sys.executable, p, "--json", src, "--root", root]
                       + (extra or []),
                       capture_output=True, text=True,
                       encoding="utf-8", errors="replace")
    assert r.returncode == 0, r.stderr
    return r.stdout


def test_segments_basic_two_files():
    """Покрытый регион со счётчиком и его замыкающий сегмент."""
    doc = {"data": [{"files": [
        {"filename": "/repo/src/a.c",
         "segments": [[1, 1, 1, True, True, False], [3, 1, 0, True, False, False]]},
        {"filename": "/repo/src/b.c",
         "segments": [[5, 1, 7, True, True, False]]},
    ]}]}
    out = _run(doc, "/repo")
    assert "SF:src/a.c" in out
    assert "DA:1,1" in out, "первая строка региона с count=1 — покрыта"
    assert "DA:2,1" in out, "строка внутри региона до следующего сегмента — счётчик региона"
    assert "DA:3,1" in out, "строка замыкающего сегмента несёт счётчик накрытия (wrapped), не 0"
    assert "SF:src/b.c" in out and "DA:5,7" in out, "реальный счётчик, а не 1"


def test_uncovered_lines_listed_with_zero():
    """Каждая инструментированная строка в выводе, нули включительно."""
    doc = {"data": [{"files": [
        {"filename": "/repo/src/partial.c",
         "segments": [[1, 1, 1, True, True, False],
                      [2, 1, 0, True, True, False],
                      [4, 1, 1, True, True, False]]},
    ]}]}
    out = _run(doc, "/repo")
    assert "DA:1,1" in out
    assert "DA:2,1" in out, "на строке входа региона счётчик = max(wrapped, входы): wrapped 1 побеждает вход с 0 — семантика llvm LineCoverageStats"
    assert "DA:3,0" in out, "строка внутри неисполненного региона без своих сегментов — wrapped 0"
    assert "DA:4,1" in out
    assert "LF:4" in out and "LH:3" in out, "LF/LH — instrumented/covered итоги секции"


def test_skipped_region_unmapped():
    """Строка, открывающая skipped-регион (сегмент без счётчика-входа), не мапится."""
    doc = {"data": [{"files": [
        {"filename": "/repo/src/skip.c",
         "segments": [[1, 1, 0, False, True, False]]},
    ]}]}
    out = _run(doc, "/repo")
    assert "skip.c" not in out


def test_files_without_segments_skipped():
    doc = {"data": [{"files": [
        {"filename": "/repo/src/empty.c", "segments": []},
    ]}]}
    out = _run(doc, "/repo")
    assert "empty.c" not in out


def test_include_prefix_filter():
    doc = {"data": [{"files": [
        {"filename": "/repo/src/engine.c",
         "segments": [[1, 1, 1, True, True, False]]},
        {"filename": "/repo/tests/api.c++",
         "segments": [[1, 1, 1, True, True, False]]},
    ]}]}
    out = _run(doc, "/repo", ["--include", "src/"])
    assert "SF:src/engine.c" in out
    assert "tests/api.c++" not in out, "вне фильтра — как lcov --include в Linux-ветке"


def test_windows_paths_normalized():
    doc = {"data": [{"files": [
        {"filename": "D:\\repo\\src\\windows-import.c",
         "segments": [[10, 1, 2, True, True, False]]},
    ]}]}
    out = _run(doc, "D:\\repo")
    assert "SF:src/windows-import.c" in out
    assert "DA:10,2" in out


def test_drive_forms_of_root_and_mapping_normalized():
    """Root из bash в MSYS-форме (/d/repo), пути маппинга в дисковой
    (D:/repo) — strip обязан сработать (issue https://github.com/Mithril-mine/libmdbx-devel/issues/662: mingw-gcov печатает
    D:/-форму, тогда как $ROOT в ci-run — /d/-форму того же диска)."""
    doc = {"data": [{"files": [
        {"filename": "D:/repo/src/one.c",
         "segments": [[1, 1, 3, True, True, False]]},
        {"filename": "D:\\repo\\src\\two.c",
         "segments": [[2, 1, 0, True, True, False]]},
        {"filename": "/d/repo/src/three.c",
         "segments": [[3, 1, 1, True, True, False]]},
    ]}]}
    out = _run(doc, "/d/repo", ["--include", "src/"])
    assert "SF:src/one.c" in out and "DA:1,3" in out
    assert "SF:src/two.c" in out and "DA:2,0" in out
    assert "SF:src/three.c" in out
    assert "D:" not in out and "/d/repo" not in out, "без остатка префикса"
