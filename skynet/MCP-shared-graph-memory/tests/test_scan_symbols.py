"""Тесты пилотного сканера карты исходников (scan_symbols.py).

Требуют clang: на Windows — предпочтительно из состава установленного
Visual Studio (см. _clang_candidates); при отсутствии подходящего —
pytest.skip.
"""

import glob
import json
import os
import re
import shutil
import subprocess
import sys

import pytest

TOOLS = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                     "tools")
sys.path.insert(0, TOOLS)
import scan_symbols as s  # noqa: E402

FIXTURES = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                        "tests", "fixtures")

# MSVC STL 14.52 (VS 18 2026) статически требует clang >= 22 — STL1000
# "Unexpected compiler version, expected Clang 22 or newer" (yvals_core.h).
# Число взято из самого утверждения STL установленного Visual Studio.
_MSVC_STL_MIN_CLANG = 22

# C++-суффиксы для version-gate MSVC STL: не только .cxx — фикстура
# .cpp/.cc/.h++ проскочила бы проверку версии молча.
_CXX_SUFFIXES = (".cxx", ".cpp", ".cc", ".c++", ".C", ".h++", ".hpp")


def _clang_candidates():
    """clang в порядке предпочтения: сначала из состава установленного
    Visual Studio — та же инструментальная цепочка, что собирает
    библиотеку (те же корни Program Files, что пробует ci-run.yml для
    llvm-profdata), затем отдельно установленный clang из PATH.
    Glob по Llvm\\*\\bin вместо перечня выпусков/версий/arch-каталогов:
    ARM64-хост, новое имя выпуска или номер VS не выпадают из поиска
    (несовместимую версию всё равно отклоняет version-gate _clang).
    Заявленное ограничение раскладки: VS вне обоих корней Program Files
    не находится — такой хост громко пропускается («нет подходящего
    clang»), а не читается как «clang не установлен»."""
    if sys.platform != "win32":
        return [shutil.which("clang")]
    out = []
    for root in (os.environ.get("ProgramFiles", r"C:\Program Files"),
                 os.environ.get("ProgramFiles(x86)",
                                r"C:\Program Files (x86)")):
        found = glob.glob(os.path.join(root, "Microsoft Visual Studio", "*",
                                       "*", "VC", "Tools", "Llvm", "*",
                                       "bin", "clang.exe"))
        out.extend(sorted(found, reverse=True))
    out.append(shutil.which("clang"))
    return out


def _clang_major(path):
    """Мажорная версия clang; None — версия не снята (таймаут и весь класс
    ошибок запуска, SubprocessError включает TimeoutExpired): подвисший
    или задержанный антивирусом clang.exe даёт громкий skip с отдельным
    текстом «не ответил», а не ложное «младше минимума (LLVM 0)» и не
    подвешенный или красный прогон."""
    try:
        out = subprocess.run([path, "--version"], capture_output=True,
                             text=True, encoding="utf-8", errors="replace",
                             timeout=10).stdout
        return int(re.search(r"clang version (\d+)", out).group(1))
    except (OSError, subprocess.SubprocessError, AttributeError):
        return None


def _clang(cxx=False):
    """clang для AST-дампа. Для C++-фикстуры на Windows ЛЮБОЙ кандидат —
    из состава VS или отдельно установленный — принимается только при
    версии >= минимума MSVC STL (_MSVC_STL_MIN_CLANG), иначе STL1000:
    вместо красного прогона громкий пропуск. Bundled clang младшего VS
    (например 17-го при установленной VS 18) совместим «по построению»
    только со СВОЕЙ STL — против STL более нового VS он краснеет так же,
    как отдельный.
    Допущение: минимум общий для всех кандидатов — число из утверждения
    STL установленной VS 18 (STL, против которой компилируется фикстура
    на CI-образе); если на хосте установлен только более старый VS, его
    STL требует меньший clang, и фикстура будет громко пропущена вместо
    компиляции — видимая потеря покрытия, а не молчаливая подгонка
    порога."""
    rejected = []
    unresolved = []
    for path in _clang_candidates():
        if not path:
            continue
        if sys.platform == "win32" and cxx:
            major = _clang_major(path)
            if major is None:
                unresolved.append(path)
                continue
            if major < _MSVC_STL_MIN_CLANG:
                rejected.append("%s (LLVM %d)" % (path, major))
                continue
        return path
    if rejected or unresolved:
        reasons = rejected + ["%s (clang --version не ответил: таймаут "
                              "или ошибка запуска)" % p for p in unresolved]
        pytest.skip("нет подходящего clang для C++-фикстуры: %s — младше "
                    "минимума MSVC STL (clang >= %d, STL1000) или clang "
                    "не ответил"
                    % (", ".join(reasons), _MSVC_STL_MIN_CLANG))
    pytest.skip("clang not in PATH")
    return None  # pytest.skip() above aborts the run; an explicit return keeps the fall-through warning out


def _scan(filepath):
    f = os.path.abspath(filepath)
    cmd = [_clang(cxx=f.endswith(_CXX_SUFFIXES)), "-Xclang", "-ast-dump=json",
           "-Xclang", "-detailed-preprocessing-record", "-fsyntax-only", f]
    proc = subprocess.run(cmd, capture_output=True, text=True,
                          encoding="utf-8", errors="replace")
    assert proc.returncode == 0, proc.stderr[:800]
    ast = json.loads(proc.stdout)
    col = s.Collector(default_file=f, tu_dir=os.path.dirname(f))
    s.walk(ast, col)
    s.finalize_blocks(col)
    raw = {**col.functions, **col.types, **col.macros}
    symbols, key_map = s.canonicalize_symbols(raw)
    col.edges = [(key_map.get(c, c), n) for c, n in col.edges]
    edges = s.resolve_edges(col, symbols)
    return col, edges, symbols, key_map


def test_c_fixture_functions_and_edges():
    col, edges, symbols, _ = _scan(os.path.join(FIXTURES, "scan_fixture.c"))
    names = {v["name"] for v in col.functions.values()}
    assert {"helper_impl", "scan_fixture_entry"} <= names
    fn = col.functions["fn:scan_fixture:scan_fixture_entry"]
    assert fn["is_definition"] is True
    assert fn["l0"] == 9
    assert fn["l1"] == 22
    assert len(fn["blocks"]) >= 3  # for/if/while
    assert {e["callee"] for e in edges} == {"fn:helper_impl"}
    assert all(e["resolved"] for e in edges)


def test_c_fixture_types_and_macros():
    _clang()
    col, _, _, _ = _scan(os.path.join(FIXTURES, "scan_fixture.c"))
    assert "type:scan_fixture:fixture_record" in col.types
    entry = {"command": "", "file": os.path.join(FIXTURES, "scan_fixture.c"),
             "directory": FIXTURES}
    col2 = s.Collector(default_file=entry["file"], tu_dir=FIXTURES)
    s.scan_macros(_clang(), "fixture", entry, col2)
    macros = {k.rsplit(":", 1)[-1] for k in col2.macros}
    assert {"SCAN_FIXTURE_MAGIC", "SCAN_FIXTURE_DOUBLE"} <= macros


def test_cxx_fixture_class_methods_and_calls():
    col, edges, symbols, _ = _scan(os.path.join(FIXTURES, "scan_fixture.cxx"))
    keys = set(symbols)
    # канонизированные ключи: namespace из mangledName (fixture::Widget)
    assert "fn:fixture::Widget::Widget" in keys  # конструктор
    assert "fn:fixture::Widget::compute" in keys  # out-of-line метод
    assert "fn:fixture::Widget::helper" in keys   # inline static метод
    assert "fn:scan_fixture_cxx_entry" in keys
    # вызовы резолвятся в квалифицированные методы
    by_callee = {}
    for e in edges:
        by_callee.setdefault(e["callee"], []).append(e)
    helper_edges = by_callee.get("fn:fixture::Widget::helper", [])
    assert len(helper_edges) == 1
    assert helper_edges[0]["caller"] == "fn:fixture::Widget::compute"
    compute_edges = by_callee.get("fn:fixture::Widget::compute", [])
    assert len(compute_edges) == 1
    assert compute_edges[0]["caller"] == "fn:scan_fixture_cxx_entry"


def test_cxx_fixture_type():
    col, _, _, _ = _scan(os.path.join(FIXTURES, "scan_fixture.cxx"))
    assert "type:scan_fixture:Widget" in col.types


def test_module_of():
    assert s.module_of("src/alloy.c") == "alloy"
    assert s.module_of("src/mdbx.c++") == "mdbx"
    assert s.module_of("src/tools/copy.c") == "copy"


def test_block_id_stability_under_insertion():
    """Вставка строк ВЫШЕ функции не меняет path-based id блоков."""
    import tempfile
    base = os.path.join(FIXTURES, "block_stability_fixture.c")
    prefix = "/* %s */\n" % "x" * 40  # произвольные строки сверху
    with open(base, encoding="utf-8") as f:
        code = f.read()
    # собираем блоки исходной фикстуры
    with tempfile.NamedTemporaryFile("w", suffix=".c", dir=FIXTURES,
                                     delete=False,
                                     encoding="utf-8") as tmp:
        tmp.write(code)
        tmp_path = tmp.name
    col1, _, _, _ = _scan(tmp_path)
    os.unlink(tmp_path)
    # та же структура, но +40 строк выше (имитация правок до функции)
    with tempfile.NamedTemporaryFile("w", suffix=".c", dir=FIXTURES,
                                     delete=False,
                                     encoding="utf-8") as tmp:
        tmp.write(prefix + code)
        tmp_path2 = tmp.name
    col2, _, _, _ = _scan(tmp_path2)
    os.unlink(tmp_path2)

    b1 = next(v["blocks"] for v in col1.functions.values())
    b2 = next(v["blocks"] for v in col2.functions.values())
    ids1 = [b["id"] for b in b1]
    ids2 = [b["id"] for b in b2]
    assert ids1 == ids2, "block-id изменился при вставке строк выше"
    # структурный формат: B, B1.1, ...
    assert ids1[0] == "B1"
    assert any("." in i for i in ids1)


def test_canonicalize_tu_static():
    """Одинаковые имя+сигнатура в разных файлах (tools) — разные функции."""
    symbols = {
        "fn:copy:signal_handler": {"kind": "function", "name": "signal_handler",
                                   "signature": "void (int)", "file": "src/tools/copy.c",
                                   "module": "copy", "l0": 1, "l1": 5,
                                   "is_definition": True, "static": True},
        "fn:stat:signal_handler": {"kind": "function", "name": "signal_handler",
                                   "signature": "void (int)", "file": "src/tools/stat.c",
                                   "module": "stat", "l0": 1, "l1": 5,
                                   "is_definition": True, "static": True},
    }
    out, mapping = s.canonicalize_symbols(symbols)
    assert set(out) == {"fn:signal_handler@copy", "fn:signal_handler@stat"}
    assert mapping["fn:copy:signal_handler"] == "fn:signal_handler@copy"


def test_canonicalize_overloads():
    """Разные сигнатуры с одним qname (C++ перегрузки) — #sig-hash."""
    symbols = {
        "fn:mdbx:error::error": {"kind": "function", "name": "error::error",
                                 "signature": "void (MDBX_error_t)", "module": "mdbx",
                                 "file": "src/mdbx.c++", "l0": 1, "l1": 2,
                                 "is_definition": True, "static": False},
        "fn:mdbx:error::error~2": {"kind": "function", "name": "error::error",
                                   "signature": "void (const error &)", "module": "mdbx",
                                   "file": "src/mdbx.c++", "l0": 4, "l1": 6,
                                   "is_definition": True, "static": False},
    }
    out, _ = s.canonicalize_symbols(symbols)
    keys = set(out)
    assert len(keys) == 2
    assert all(k.startswith("fn:error::error#") for k in keys)


def test_add_function_keeps_cxx_overloads():
    """Сборщик не теряет перегрузки: два определения одного qname в одном файле."""
    col = s.Collector()
    for sig, l0 in [("env &(const wchar_t *, bool, bool)", 10),
                    ("env &(filehandle, bool, bool)", 50)]:
        col.add_function("/x/mdbx.c++", {
            "name": "mdbx::env::copy",
            "type": {"qualType": sig},
            "loc": {"line": l0},
            "range": {"end": {"line": l0 + 5}},
            "storageClass": None,
            "inner": [{"kind": "CompoundStmt"}]})
    assert len(col.functions) == 2
    sigs = {v["signature"] for v in col.functions.values()}
    assert sigs == {"env &(const wchar_t *, bool, bool)",
                    "env &(filehandle, bool, bool)"}
    # канонизация даёт оба #sig-hash ключа
    out, _ = s.canonicalize_symbols(dict(col.functions))
    assert len([k for k in out if k.startswith("fn:mdbx::env::copy#")]) == 2


def test_canonicalize_inline_dedup():
    """Inline-функция хидера, видимая в 2 TU — один символ + extra_defs."""
    symbols = {
        "fn:mdbx:__inline_mdbx_env_stat": {
            "kind": "function", "name": "__inline_mdbx_env_stat",
            "signature": "int (const MDBX_env *)", "module": "mdbx",
            "file": "src/../mdbx.h", "l0": 10, "l1": 40,
            "is_definition": True, "static": False},
        "fn:alloy:__inline_mdbx_env_stat": {
            "kind": "function", "name": "__inline_mdbx_env_stat",
            "signature": "int (const MDBX_env *)", "module": "alloy",
            "file": "src/../mdbx.h", "l0": 10, "l1": 39,
            "is_definition": True, "static": False},
    }
    out, _ = s.canonicalize_symbols(symbols)
    # дедуп: один символ, большее определение — главное
    assert "fn:__inline_mdbx_env_stat" in out
    assert out["fn:__inline_mdbx_env_stat"]["extra_defs"]


def test_canonicalize_decl_only():
    """Декларации без тела: одна запись на qname+модуль."""
    symbols = {
        "fn:mdbx:mdbx_env_open": {"kind": "function", "name": "mdbx_env_open",
                                  "signature": "int (MDBX_env *)", "module": "mdbx",
                                  "file": "src/mdbx.c++", "l0": 50, "l1": 50,
                                  "is_definition": False, "static": False},
    }
    out, _ = s.canonicalize_symbols(symbols)
    assert out["fn:mdbx_env_open"]["is_definition"] is False


def _mk_sym(name, file, module, l0, l1, blocks=()):
    return {"kind": "function", "name": name, "signature": "int (void)",
            "file": file, "module": module, "l0": l0, "l1": l1,
            "is_definition": True, "static": True,
            "blocks": [{"id": b, "kind": "compoundstmt", "l0": l0, "l1": l1}
                       for b in blocks]}


def test_merge_configs_single_config_flat():
    """Символ только в одном конфиге — остаётся плоским, без implementations."""
    linux = {"config": "linux", "symbols": {
        "fn:lck_seize": _mk_sym("lck_seize", "src/lck-posix.c", "lck-posix",
                                1, 20, ["B1"])}, "edges": []}
    out, edges, _sem = s.merge_configs([linux])
    assert "fn:lck_seize" in out
    sym = out["fn:lck_seize"]
    assert "implementations" not in sym
    assert sym["in_configs"] == ["linux"]
    assert sym["file"] == "src/lck-posix.c"
    assert sym["blocks"][0]["id"] == "B1"


def test_merge_configs_twins_become_implementations():
    """Одинаковое имя в разных файлах конфигов — implementations с общими полями."""
    linux = {"config": "linux", "symbols": {
        "fn:lck_seize": _mk_sym("lck_seize", "src/lck-posix.c", "lck-posix",
                                1, 20, ["B1"])}, "edges": []}
    win32 = {"config": "win32", "symbols": {
        "fn:lck_seize": _mk_sym("lck_seize", "src/lck-windows.c", "lck-windows",
                                30, 55, ["B1"])}, "edges": []}
    out, _, _sem = s.merge_configs([linux, win32])
    sym = out["fn:lck_seize"]
    assert sym["in_configs"] == ["linux", "win32"]
    assert "implementations" in sym
    impls = sym["implementations"]
    assert len(impls) == 2
    by_cfg = {i["config"]: i for i in impls}
    assert by_cfg["linux"]["file"] == "src/lck-posix.c"
    assert by_cfg["win32"]["file"] == "src/lck-windows.c"
    assert sym["name"] == "lck_seize"          # общие поля наверху
    assert "file" not in sym                    # тело ушло в implementations
    assert by_cfg["linux"]["blocks"][0]["id"] == "B1"   # блоки внутри impl
    assert by_cfg["win32"]["blocks"][0]["id"] == "B1"


def test_merge_configs_identical_body_dedup():
    """Одно и то же тело (файл+диапазон) в двух конфигах — без дублирования."""
    body = _mk_sym("mdbx_env_open", "src/api-env.c", "api-env", 100, 200, ["B1"])
    scans = [
        {"config": "linux", "symbols": {"fn:mdbx_env_open": dict(body)}, "edges": []},
        {"config": "win32", "symbols": {"fn:mdbx_env_open": dict(body)}, "edges": []},
    ]
    out, _, _sem = s.merge_configs(scans)
    sym = out["fn:mdbx_env_open"]
    assert "implementations" not in sym
    assert sym["in_configs"] == ["linux", "win32"]
    assert sym["file"] == "src/api-env.c"


def test_merge_configs_edges_dedup_across_configs():
    """Идентичные рёбра из разных конфигов дедуплицируются."""
    edge = {"caller": "fn:lck_seize", "callee": "fn:mdbx_env_open",
            "kind": "syntax", "resolved": True, "ambiguous": False}
    sym = {"kind": "function", "name": "lck_seize", "file": "src/lck-posix.c",
           "module": "lck-posix", "l0": 1, "l1": 2, "blocks": [], "regions": []}
    scans = [
        {"config": "linux", "symbols": {"fn:lck_seize": dict(sym)}, "edges": [dict(edge)]},
        {"config": "win32", "symbols": {"fn:lck_seize": dict(sym)}, "edges": [dict(edge)]},
    ]
    _, edges, _sem = s.merge_configs(scans)
    assert len(edges) == 1


def test_link_symbols_regions_with_implementations():
    """Регионы связываются для каждого тела implementations отдельно."""
    regs = [
        {"id": "region:lck-posix:1", "file": "src/lck-posix.c",
         "l0": 1, "l1": 100, "cond": "!IS_WINDOWS", "parent": None,
         "kind": "if", "platform": "linux"},
        {"id": "region:lck-windows:1", "file": "src/lck-windows.c",
         "l0": 1, "l1": 100, "cond": "IS_WINDOWS", "parent": None,
         "kind": "if", "platform": "win32"},
    ]
    posix = _mk_sym("lck_seize", "src/lck-posix.c", "lck-posix", 10, 20, ["B1"])
    win = _mk_sym("lck_seize", "src/lck-windows.c", "lck-windows", 10, 20, ["B1"])
    merged, _, _sem = s.merge_configs([
        {"config": "linux", "symbols": {"fn:lck_seize": posix}, "edges": []},
        {"config": "win32", "symbols": {"fn:lck_seize": win}, "edges": []},
    ])
    linked = s.link_symbols_to_regions(merged, regs)
    sym = linked["fn:lck_seize"]
    by_cfg = {i["config"]: i for i in sym["implementations"]}
    assert by_cfg["linux"]["regions"] == ["region:lck-posix:1"]
    assert by_cfg["win32"]["regions"] == ["region:lck-windows:1"]
    annotated = s.annotate_configs(linked, regs)
    assert "win32" in annotated["fn:lck_seize"]["configs"]
    assert "linux" in annotated["fn:lck_seize"]["configs"]


def test_select_test_tus_domains():
    """Тестовые домены дают синтетические TU с тестовыми дефайнами."""
    ut = s.select_test_tus("ut")
    assert len(ut) >= 10
    assert ut[0][0] == "ut"
    assert ut[0][1]["file"].endswith(".c++") or ut[0][1]["file"].endswith(".c")
    assert "-DMDBX_BUILD_TEST=1" in ut[0][1]["command"]
    # MDBX_CONFIG_H с путём должен пережить двойной shlex-разбор
    cfg = s.ScanConfig()
    args = cfg.args_for(ut[0][1], ut[0][1]["file"])
    cfg_h = [a for a in args if a.startswith("-DMDBX_CONFIG_H=")]
    assert cfg_h and '"' in cfg_h[0], cfg_h
    fw = s.select_test_tus("framework")
    assert all(f[0] == "framework" for f in fw)
    assert not any("main.c++" in f[1]["file"] for f in fw)


# ---------------------------------------------------------------------------
# Многоплатформенное сканирование: AppleClang raw_decode, fail-loudly, merge
# ---------------------------------------------------------------------------

class _FakeProc:
    def __init__(self, returncode, stdout, stderr=""):
        self.returncode = returncode
        self.stdout = stdout
        self.stderr = stderr


def _fake_run(monkeypatch, proc):
    monkeypatch.setattr(subprocess, "run", lambda *a, **kw: proc)


def _sample_ast_json():
    """Минимальный валидный AST (Collector.walk не разберёт, но run_tu не ходит в walk)."""
    return ('{"kind":"TranslationUnitDecl","loc":{"file":"src/alloy.c"},"inner":['
            '{"kind":"FunctionDecl","name":"mdbx_env_open","loc":{"file":"src/alloy.c","line":1,"col":1},'
            '"type":{"qualType":"int (void)"},"storageClass":"none"}]}')


def test_run_tu_accepts_partial_ast_with_nonzero_exit(monkeypatch):
    """clang отдаёт валидный JSON-хвост даже при ошибках (returncode != 0).

    Сканер должен принимать partial AST (как делает clang-mingw на ошибках
    заголовков), а не терять весь TU. Ошибки попадают в err-строку для errors[].
    """
    _fake_run(monkeypatch, _FakeProc(1, _sample_ast_json(), "EWOULDBLOCK undeclared"))
    tu = ("library", {"file": "src/alloy.c", "directory": ".", "command": "clang -c src/alloy.c"})
    _tu, ast, err = s.run_tu("clang", tu, tu[1], s.ScanConfig(name="win32"))
    assert ast is not None, "partial AST не должен теряться при returncode!=0"
    assert ast["kind"] == "TranslationUnitDecl"
    assert "EWOULDBLOCK" in (err or "")


def test_run_tu_appleclang_extra_data_taken_via_raw_decode(monkeypatch):
    """AppleClang 17: -ast-dump=json даёт один объект + хвост (Extra data).

    Должен браться ПЕРВЫЙ валидный JSON-объект через raw_decode, хвост
    отбрасываться — иначе macOS-скан молча даёт functions:0.
    """
    payload = _sample_ast_json() + "\n}\n{\"trailing\":true}\n"
    _fake_run(monkeypatch, _FakeProc(0, payload, ""))
    tu = ("library", {"file": "src/alloy.c", "directory": ".", "command": "clang -c src/alloy.c"})
    _tu, ast, err = s.run_tu("clang", tu, tu[1], s.ScanConfig())
    assert ast is not None, "Extra data (AppleClang) должен разбираться raw_decode"
    assert ast["kind"] == "TranslationUnitDecl"
    assert err is None, "хвост отбрасывается без ошибки"


def test_run_tu_returns_none_on_garbage(monkeypatch):
    """Полный мусор в stdout — честный None (не мусорный AST)."""
    _fake_run(monkeypatch, _FakeProc(0, "not json at all", ""))
    tu = ("library", {"file": "src/alloy.c", "directory": ".", "command": "clang -c src/alloy.c"})
    _tu, ast, err = s.run_tu("clang", tu, tu[1], s.ScanConfig())
    assert ast is None
    assert "JSON parse" in (err or "")


def test_scan_configuration_walks_partial_ast(monkeypatch):
    """TU с ошибками препроцессора: символы из partial AST сохраняются.

    run_tu возвращает (name, ast, err) при returncode!=0; scan_configuration
    обязан продолжить walk (иначе конфиг молча пустеет на нестабильных
    заголовках, что уже случалось: functions:0 в macos-скане).
    """
    ast = {"kind": "TranslationUnitDecl", "loc": {"file": "src/alloy.c"}, "inner": []}
    walked = []

    def fake_run_tu(clang, name, entry, cfg):
        # library — «сломанный» TU (partial AST), tools — чистый
        if name == "library":
            return name, ast, "EWOULDBLOCK undeclared"
        return name, ast, None

    def fake_walk(node, collector):
        walked.append(node)

    monkeypatch.setattr(s, "run_tu", fake_run_tu)
    monkeypatch.setattr(s, "walk", fake_walk)
    # scan_macros тоже мокаем (не зовёт clang)
    monkeypatch.setattr(s, "scan_macros", lambda *a, **k: None)

    tus = [("library", {"file": "src/alloy.c", "directory": ".", "command": "c"}),
           ("tools", {"file": "src/tools/copy.c", "directory": ".", "command": "c"})]
    res = s.scan_configuration("clang", None, tus, s.ScanConfig(name="win32"))
    # оба TU разобраны (walk вызван дважды), включая library с partial AST
    assert len(walked) == 2, "partial AST должен обрабатываться walk-ом"
    assert "library" in res["errors"], "предупреждение об ошибке должно попасть в errors[]"
    # символы не теряются (canonicalize пустой col не падает)
    assert res["symbols"] is not None


def test_merge_configs_rejects_empty_config():
    """Конфиг, внёсший 0 символов, не должен молча вливаться в merged."""
    linux = {"config": "linux",
             "symbols": {"fn:lck_seize": {"kind": "function", "name": "lck_seize",
                                           "file": "src/lck-posix.c", "module": "lck-posix",
                                           "l0": 1, "l1": 2, "blocks": [], "regions": []}},
             "edges": []}
    empty = {"config": "macos", "symbols": {}, "edges": []}
    with pytest.raises(SystemExit) as exc:
        s.merge_configs([linux, empty])
    assert exc.value.code != 0


def test_merge_configs_empty_first_config_also_rejected():
    linux = {"config": "linux",
             "symbols": {"fn:lck_seize": {"kind": "function", "name": "lck_seize",
                                           "file": "src/lck-posix.c", "module": "lck-posix",
                                           "l0": 1, "l1": 2, "blocks": [], "regions": []}},
             "edges": []}
    empty = {"config": "macos", "symbols": {}, "edges": []}
    with pytest.raises(SystemExit) as exc:
        s.merge_configs([empty, linux])
    assert exc.value.code != 0
