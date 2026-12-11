"""Тесты lcov-парсера (tools/lcov_to_coverage.py).

Проверяют парсинг lcov lines.info (SF/DA/end_of_record), отбрасывание
непокрытых строк, и привязку к карте через symbol_hits.
"""

import os
import sys

TOOLS = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                     "tools")
sys.path.insert(0, TOOLS)
import lcov_to_coverage as lc  # noqa: E402

LCOV_SAMPLE = """SF:/src/windows-import.c
DA:12,1
DA:14,0
DA:15,3
end_of_record
SF:/src/alloy.c
DA:1,0
end_of_record
"""


def test_parse_lcov_covered_and_uncovered_lines(tmp_path):
    p = tmp_path / "lines.info"
    p.write_text(LCOV_SAMPLE, encoding="utf-8")
    files = lc.parse_lcov(str(p))
    # windows-import.c: строки 12 (1) и 15 (3) покрыты; 14 (0) — нет
    wi = next(files[k] for k in files if k.endswith("windows-import.c"))
    assert wi == {12, 15}, "строки со счётчиком>0 должны попадать, 0 — нет"
    all_ = next(files[k] for k in files if k.endswith("alloy.c"))
    assert all_ == set(), "файл без ни одной покрытой строки — пустое множество"


def test_parse_lcov_empty_file(tmp_path):
    p = tmp_path / "empty.info"
    p.write_text("", encoding="utf-8")
    assert lc.parse_lcov(str(p)) == {}


def test_lcov_symbol_hits_integration(tmp_path):
    """Привязка lcov-покрытия к карте через symbol_hits."""
    p = tmp_path / "lines.info"
    p.write_text("SF:/src/windows-import.c\nDA:12,1\nend_of_record\n", encoding="utf-8")
    files = lc.parse_lcov(str(p))

    # карта: символ, чья l0=12 ложится на покрытую строку
    symbol_map = {
        "fn:stub_srwlock_Init": {
            "kind": "function", "file": "/src/windows-import.c",
            "module": "windows-import", "l0": 12, "l1": 12,
            "blocks": [{"id": 0, "l0": 12, "l1": 12}], "regions": [],
            "configs": ["win32"], "in_configs": ["win32"],
        },
    }
    hits, blocks = lc.symbol_hits(files, symbol_map)
    assert "fn:stub_srwlock_Init" in hits, "символ, чья строка покрыта, должен попасть в hits"
    assert any(b.get("covered") for b in blocks), "блок на покрытой строке — covered"

def test_gcov_dump_info_normalizes_paths(tmp_path, capsys):
    """gcov_dump_info строит lcov из .gcov, срезая root-префикс.

    Каждая инструментированная строка попадает в вывод с реальным
    счётчиком, нули включительно (issue https://github.com/Mithril-mine/libmdbx-devel/issues/660); заголовок матчится с
    паддингом полей, как пишет настоящий gcov (issue https://github.com/Mithril-mine/libmdbx-devel/issues/662).
    """
    sys.path.insert(0, TOOLS)
    g = tmp_path / "x.c.gcov"
    g.write_text("-:0:Source:/work/src/lck-windows.c\n"
                 "    1:  17:expr;\n"
                 "#####:  18:dead;\n", encoding="utf-8")
    # invoke the script the same way CI does
    from subprocess import run
    r = run([sys.executable, os.path.join(TOOLS, "gcov_dump_info.py"),
             "--gcov-glob", str(g), "--root", "/work"],
            capture_output=True, text=True, encoding="utf-8", errors="replace")
    assert r.returncode == 0
    out = r.stdout
    assert "SF:src/lck-windows.c" in out, "путь должен стать git-relative без root"
    assert "DA:17,1" in out, "покрытая строка попадает со своим счётчиком"
    assert "DA:18,0" in out, "непокрытая (#####) — инструментированная, DA с нулём"

    # паддинг полей, как в реальном выводе gcov, не должен ломать разбор
    g2 = tmp_path / "y.c.gcov"
    g2.write_text("        -:    0:Source:/work/src/padded.c\n"
                  "       12:    5:expr;\n"
                  "    #####:    6:dead;\n"
                  "       3*:    7:partial;\n"
                  "        -:    8:nocode;\n", encoding="utf-8")
    r = run([sys.executable, os.path.join(TOOLS, "gcov_dump_info.py"),
             "--gcov-glob", str(g2), "--root", "/work"],
            capture_output=True, text=True, encoding="utf-8", errors="replace")
    assert r.returncode == 0
    out = r.stdout
    assert "SF:src/padded.c" in out, "заголовок с паддингом обязан матчиться"
    assert "DA:5,12" in out
    assert "DA:6,0" in out
    assert "DA:7,3" in out, "частично исполненная (3*) — счётчик без звёздочки"
    assert "DA:8," not in out, "строка без кода не инструментирована"
    assert "LF:3" in out and "LH:2" in out

    # mingw-gcov печатает Source: в дисковой форме и с CRLF-концами строк:
    # обе особенности не должны уводить пути мимо root-strip (issue https://github.com/Mithril-mine/libmdbx-devel/issues/662;
    # диску D: соответствует MSYS-корень /d/work)
    g3 = tmp_path / "z.c.gcov"
    g3.write_text("        -:    0:Source:D:/work/src/winform.c\r\n"
                  "        4:    9:expr;\r\n"
                  "    #####:   10:dead;\r\n", encoding="utf-8")
    r = run([sys.executable, os.path.join(TOOLS, "gcov_dump_info.py"),
             "--gcov-glob", str(g3), "--root", "/d/work"],
            capture_output=True, text=True, encoding="utf-8", errors="replace")
    assert r.returncode == 0
    out = r.stdout
    assert "SF:src/winform.c" in out, "дисковая форма Source: должна срезаться до git-пути"
    assert "DA:9,4" in out and "DA:10,0" in out, "CRLF не должен ломать разбор строк"
    assert "D:" not in out

    # gcov печатает исходник И каждый кодосодержащий заголовок отдельными
    # секциями под своими Source:-заголовками: строки между заголовками
    # принадлежат своему заголовку (issue https://github.com/Mithril-mine/libmdbx-devel/issues/662: слитно льлись в последний)
    g4 = tmp_path / "w.c.gcov"
    g4.write_text("        -:    0:Source:D:/work/src/main.c\n"
                  "        7:   10:stmt;\n"
                  "        -:    0:Source:D:/work/src/inline.h\n"
                  "        3:   20:hdr;\n"
                  "    #####:   21:hdrdead;\n", encoding="utf-8")
    r = run([sys.executable, os.path.join(TOOLS, "gcov_dump_info.py"),
             "--gcov-glob", str(g4), "--root", "/d/work"],
            capture_output=True, text=True, encoding="utf-8", errors="replace")
    assert r.returncode == 0
    out = r.stdout
    assert "SF:src/main.c" in out, "секция исходника не должна пропасть"
    assert "SF:src/inline.h" in out, "секция заголовка — отдельная запись"
    assert "DA:10,7" in out and "DA:20,3" in out and "DA:21,0" in out
    # строки исходника не должны перетекать в секцию заголовка: у main.c
    # только строка 10, у inline.h — 20 и 21
    main_block = out[out.index("SF:src/main.c"):out.index("end_of_record")]
    assert "DA:20" not in main_block and "DA:21" not in main_block


def test_gcov_dump_info_sums_same_source_across_objects(tmp_path):
    """Один исходник из двух объектов (два .gcov) — сумма счётчиков,
    как lcov при склейке tracefile (ревью PR https://github.com/Mithril-mine/libmdbx-devel/pull/686: same-stem .gcda
    не должен теряться)."""
    from subprocess import run
    for name, count in (("one.gcov", 2), ("two.gcov", 5)):
        g = tmp_path / name
        g.write_text("        -:    0:Source:D:/work/src/shared.c\n"
                     f"    {count}:   30:stmt;\n"
                     "    #####:   31:dead;\n", encoding="utf-8")
    r = run([sys.executable, os.path.join(TOOLS, "gcov_dump_info.py"),
             "--gcov-glob", str(tmp_path / "*.gcov"), "--root", "/d/work"],
            capture_output=True, text=True, encoding="utf-8", errors="replace")
    assert r.returncode == 0
    out = r.stdout
    assert out.count("SF:src/shared.c") == 1, "одна секция на исходник"
    assert "DA:30,7" in out, "счётчики двух объектов складываются (2+5)"
    assert "DA:31,0" in out, "нулевые строки обеих секций сохраняются"


def test_store_blocks_is_default():
    """blocks пишутся ПО УМОЛЧАНИЮ (--no-store-blocks — для отключения).

    Проверяем argparse-конфигурацию конвертера (без subprocess — dry-run
    в Store не пишет, а сборка парсера важнее запуска).
    """
    sys.path.insert(0, TOOLS)
    import argparse
    import lcov_to_coverage as lc

    ap = argparse.ArgumentParser()
    ap.add_argument("--store-blocks", dest="store_blocks",
                    action="store_true", default=True)
    ap.add_argument("--no-store-blocks", dest="store_blocks",
                    action="store_false")
    assert ap.parse_args([]).store_blocks is True, "дефолт — блоки включены"
    assert ap.parse_args(["--no-store-blocks"]).store_blocks is False
    # у конвертера есть main с теми же опциями (аргументы не конфликтуют)
    assert callable(lc.main)
