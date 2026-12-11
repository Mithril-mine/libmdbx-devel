"""Тесты сканера явных якорей кода (tools/scan_anchors.py).

Чистый Python: фикстуры пишутся в tmp_path, БД не открывается. Строки
hash-семейства с тегом собираются функцией hash_tag(), чтобы сканер
репозитория не увидел тег в самом тесте.
"""

import json
import os
import sys

TOOLS = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                     "tools")
sys.path.insert(0, TOOLS)
import scan_anchors as sa  # noqa: E402

MODULE_DIR = os.path.dirname(TOOLS)

# маркер тега без лидера комментария: для тестов «не-исходники не сканируются»
_MARK = "@" + "anchor:"


def hash_tag(slug):
    return "#" + " @anchor: " + slug


def _write(root, rel, *lines):
    path = os.path.join(str(root), rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="") as fh:
        fh.write("".join(ln + "\n" for ln in lines))
    return path


def _slugs(anchors):
    return [a["slug"] for a in anchors]


def _summary_line(out):
    """Итоговая строка JSON сканера."""
    return next(l for l in out.splitlines() if l.startswith("{"))


def test_c_forms_three_anchors(tmp_path):
    """Блочная, строчная (с отступом) и компактная формы: line/context."""
    _write(tmp_path, "a.c",
           "    /* @anchor: a-one */",
           "    int one(void);",
           "    // @anchor: a-two",
           "    int two(void);",
           "/*@anchor:a-three*/",
           "int three(void);")
    anchors, errors = sa.scan([str(tmp_path)], [], str(tmp_path))
    assert errors == []
    assert _slugs(anchors) == ["a-one", "a-two", "a-three"]
    by_slug = {a["slug"]: a for a in anchors}
    assert by_slug["a-one"]["line"] == 2
    assert by_slug["a-one"]["context"] == "int one(void);"
    assert by_slug["a-two"]["line"] == 4
    assert by_slug["a-two"]["context"] == "int two(void);"
    assert by_slug["a-three"]["line"] == 6
    assert by_slug["a-three"]["context"] == "int three(void);"
    assert by_slug["a-one"]["file"] == "a.c"


def test_context_truncated_to_120(tmp_path):
    _write(tmp_path, "long.c",
           "/* @anchor: long-one */",
           "x" * 200)
    anchors, errors = sa.scan([str(tmp_path)], [], str(tmp_path))
    assert errors == []
    assert len(anchors) == 1
    assert len(anchors[0]["context"]) == 120


def test_hash_family_files(tmp_path):
    _write(tmp_path, "mod.py", hash_tag("py-one"), "x = 1")
    _write(tmp_path, "CMakeLists.txt", hash_tag("cmake-one"),
           "cmake_minimum_required(VERSION 3.16)")
    _write(tmp_path, "flow.yml", hash_tag("yaml-one"), "job: build")
    _write(tmp_path, "GNUmakefile", hash_tag("make-one"), "all:")
    anchors, errors = sa.scan([str(tmp_path)], [], str(tmp_path))
    assert errors == []
    assert sorted(_slugs(anchors)) == ["cmake-one", "make-one", "py-one",
                                       "yaml-one"]


def test_non_source_files_ignored(tmp_path):
    assert sa.family_of("doc.md") == ""
    assert sa.family_of("data.json") == ""
    assert sa.family_of("notes.txt") == ""
    _write(tmp_path, "doc.md", "упоминание: " + _MARK + " some-slug")
    _write(tmp_path, "data.json", '{"k": "' + _MARK + ' some-slug"}')
    _write(tmp_path, "notes.txt", _MARK + " some-slug")
    anchors, errors = sa.scan([str(tmp_path)], [], str(tmp_path))
    assert anchors == []
    assert errors == []


def test_doxygen_rejected(tmp_path):
    """Пять форм док-комментариев: E_DOXYGEN на строке тега."""
    _write(tmp_path, "d.c",
           "/** @anchor: d1 */",
           "int a;",
           "/**",
           " * @anchor: d2",
           " */",
           "int b;",
           "/// @anchor: d3",
           "int c;",
           "//! @anchor: d4",
           "int d;",
           "/*! @anchor: d5 */",
           "int e;")
    anchors, errors = sa.scan([str(tmp_path)], [], str(tmp_path))
    assert anchors == []
    assert [e["code"] for e in errors] == ["E_DOXYGEN"] * 5
    assert [e["line"] for e in errors] == [1, 4, 7, 9, 11]


def test_form_errors(tmp_path):
    _write(tmp_path, "f.c",
           "/* @anchor: f1 */ int x;",
           "/* see @anchor: f2 */")
    anchors, errors = sa.scan([str(tmp_path)], [], str(tmp_path))
    assert anchors == []
    assert [e["code"] for e in errors] == ["E_FORM", "E_FORM"]
    assert [e["line"] for e in errors] == [1, 2]


def test_slug_errors(tmp_path):
    _write(tmp_path, "s.c", "/* @anchor: Bad_Slug */", "int x;")
    _write(tmp_path, "s.py", hash_tag("bad_slug"), "x = 1")
    anchors, errors = sa.scan([str(tmp_path)], [], str(tmp_path))
    assert anchors == []
    assert sorted(e["code"] for e in errors) == ["E_SLUG", "E_SLUG"]


def test_duplicate_slug_reports_first_place(tmp_path):
    _write(tmp_path, "a.c", "/* @anchor: dup-one */", "int a;")
    _write(tmp_path, "b.c", "/* @anchor: dup-one */", "int b;")
    anchors, errors = sa.scan([str(tmp_path)], [], str(tmp_path))
    assert _slugs(anchors) == ["dup-one"]  # только первое вхождение
    assert len(errors) == 1
    assert errors[0]["code"] == "E_DUP"
    # у второго вхождения: file/line — строка места (как у якоря)
    assert errors[0]["file"] == "b.c" and errors[0]["line"] == 2
    assert errors[0]["message"] == "слаг занят: a.c:2"


def test_gap_cases(tmp_path):
    _write(tmp_path, "gap_last.c", "/* @anchor: g-last */")
    _write(tmp_path, "gap_blank.c", "/* @anchor: g-blank */", "", "int a;")
    _write(tmp_path, "gap_comment.c", "/* @anchor: g-comm */",
           "// комментарий", "int a;")
    anchors, errors = sa.scan([str(tmp_path)], [], str(tmp_path))
    assert anchors == []
    assert len(errors) == 3
    assert {e["code"] for e in errors} == {"E_GAP"}
    assert sorted(e["file"] for e in errors) == ["gap_blank.c", "gap_comment.c",
                                                 "gap_last.c"]
    assert all(e["line"] == 1 for e in errors)


def test_excluded_directories(tmp_path):
    for rel, slug in ((".git/x.c", "t-x"), ("dist/y.c", "t-y"),
                      ("@build/z.c", "t-z"), ("src/keep.c", "t-keep"),
                      ("extra/w.c", "t-w")):
        _write(tmp_path, rel, "/* @anchor: " + slug + " */", "int x;")
    anchors, errors = sa.scan([str(tmp_path)], [], str(tmp_path))
    assert errors == []
    # .git, dist, @build пропущены всегда; extra — обычный каталог, сканируется
    assert _slugs(anchors) == ["t-w", "t-keep"]
    anchors, errors = sa.scan([str(tmp_path)],
                              [os.path.join(str(tmp_path), "extra")],
                              str(tmp_path))
    assert errors == []
    assert _slugs(anchors) == ["t-keep"]  # --exclude убрал extra


def test_check_references(tmp_path):
    _write(tmp_path, "a.c", "/* @anchor: a-one */", "int one(void);")
    anchors, errors = sa.scan([str(tmp_path)], [], str(tmp_path))
    assert errors == []
    docs = tmp_path / "docs"
    _write(docs, "readme.md",
           "Живой слаг: `" + _MARK + "a-one`.",
           "Мёртвый: `" + _MARK + "no-such`.",
           "Кривой: `" + _MARK + "Bad`.",
           "Без кавычек: " + _MARK + " a-one.",
           "Код, не ссылка: `" + "/* " + _MARK + " a-one */`.")
    ref_errors, checked = sa.check_references([str(docs)],
                                              {a["slug"] for a in anchors},
                                              str(tmp_path))
    assert checked == 3
    assert len(ref_errors) == 2
    assert ref_errors[0]["file"] == "docs/readme.md"
    assert ref_errors[0]["code"] == "E_REF_UNKNOWN"
    assert ref_errors[0]["line"] == 2
    assert ref_errors[1]["code"] == "E_REF_FORM"
    assert ref_errors[1]["line"] == 3
    file_errors, file_checked = sa.check_references(
        [str(docs / "readme.md")], {a["slug"] for a in anchors}, str(tmp_path))
    assert file_checked == 3 and len(file_errors) == 2


def test_io_error_is_reported(tmp_path, monkeypatch):
    """Нечитаемый файл даёт E_IO (line 0), а не молчаливый пропуск."""
    import builtins
    import errno
    _write(tmp_path, "locked.c", "/* @anchor: io-one */", "int a;")
    _write(tmp_path, "docs/locked.md", "Ссылка: `" + _MARK + "io-one`.")
    real_open = builtins.open

    def fake_open(file, *args, **kwargs):
        if os.fspath(file).endswith(("locked.c", "locked.md")):
            raise OSError(errno.EACCES, "denied")
        return real_open(file, *args, **kwargs)

    monkeypatch.setattr(builtins, "open", fake_open)
    anchors, errors = sa.scan([str(tmp_path)], [], str(tmp_path))
    assert anchors == []
    assert len(errors) == 1
    assert errors[0]["code"] == "E_IO"
    assert errors[0]["file"] == "locked.c"
    assert errors[0]["line"] == 0
    ref_errors, checked = sa.check_references([str(tmp_path / "docs")],
                                              set(), str(tmp_path))
    assert checked == 0
    assert len(ref_errors) == 1
    assert ref_errors[0]["code"] == "E_IO"
    assert ref_errors[0]["file"] == "docs/locked.md"


def test_main_missing_check_root_rc2(tmp_path):
    assert sa.main(["--root", str(tmp_path),
                    "--check", str(tmp_path / "no-such")]) == 2


def test_main_ok_writes_sorted_artifact(tmp_path):
    root = tmp_path / "repo"
    _write(root, "b.py", hash_tag("main-one"), "x = 1")
    _write(root, "a.c", "/* @anchor: main-two */", "int y;")
    artifact = tmp_path / "out" / "anchors.json"
    rc = sa.main(["--root", str(root), "--out", str(artifact), "--quiet"])
    assert rc == 0
    with open(artifact, encoding="utf-8") as fh:
        artifact_anchors = json.load(fh)
    assert isinstance(artifact_anchors, list)
    keys = [(a["file"], a["line"]) for a in artifact_anchors]
    assert keys == sorted(keys)
    assert _slugs(artifact_anchors) == ["main-two", "main-one"]


def test_main_tag_error_rc1_no_artifact(tmp_path):
    root = tmp_path / "repo"
    _write(root, "bad.c", "/* @anchor: Bad_Slug */", "int x;")
    artifact = tmp_path / "out" / "anchors.json"
    rc = sa.main(["--root", str(root), "--out", str(artifact), "--quiet"])
    assert rc == 1
    assert not artifact.exists()


def test_char_literal_is_not_a_reference(tmp_path):
    """Спан внутри символьного литерала — не ссылка (случай спецификации)."""
    _write(tmp_path, "a.c",
           "const char c = '`" + _MARK + "chr-lit`';",
           "int x;")
    segments = []
    anchors, errors = sa.scan([str(tmp_path)], [], str(tmp_path), segments)
    assert anchors == [] and errors == []
    ref_errors, checked = sa.check_comment_references(segments, set())
    assert ref_errors == [] and checked == 0


def test_comment_splice_backslash_parity(tmp_path):
    """Продолжение строчного комментария — только при нечётном числе
    хвостовых слешей: два слеша — экранированный слеш, следующая строка
    код (её спан в коде — не ссылка); три — экранированный слеш и склейка,
    следующая строка целиком комментарий (её спан — ссылка)."""
    _write(tmp_path, "a.c",
           "// path C:\\\\",
           'char *a = "`' + _MARK + 'no-continuation`";',
           "// foo \\",
           "// see `" + _MARK + "cont-two`",
           "// path D:\\\\\\",
           'char *b = "`' + _MARK + 'swallowed`";')
    segments = []
    sa.scan([str(tmp_path)], [], str(tmp_path), segments)
    errors, checked = sa.check_comment_references(segments, {"cont-two"})
    # no-continuation (строка 2) сидит в коде — не ссылка; swallowed (строка 6)
    # внутри склеенного комментария — ссылка на незарегистрированный слаг
    assert checked == 2
    assert [(e["file"], e["line"], e["code"]) for e in errors] == \
        [("a.c", 6, "E_REF_UNKNOWN")]


def test_string_literal_escape_parity(tmp_path):
    """Два слеша на конце строки литерала съедаются парами как escape —
    литерал не переходит на следующую строку: комментарий на следующей
    строке — настоящий комментарий, ссылка проверяется."""
    _write(tmp_path, "a.c",
           'const char *s = "abc\\\\',
           "// see `" + _MARK + "after-escaped`",
           "int x;")
    segments = []
    sa.scan([str(tmp_path)], [], str(tmp_path), segments)
    errors, checked = sa.check_comment_references(segments, {"after-escaped"})
    assert errors == [] and checked == 1


def test_raw_strings_and_line_continuation(tmp_path):
    """Сырая строка лексится по завершителю (кавычки внутри — обычные
    символы) и продолжается на следующие строки; незакрытый литерал
    возвращается в код на следующей строке; строчный комментарий
    продолжается обратным слешем на следующую строку. Комментарий-ссылка
    после всего этого проверяется."""
    _write(tmp_path, "a.c",
           'auto q = R"(SELECT "x")";',
           "// see `" + _MARK + "raw-next`",
           'auto sql = R"(multi',
           'line "quoted")";',
           "// see `" + _MARK + "raw-ml`",
           'char *broken = "no close;',
           "// see `" + _MARK + "after-broken`",
           "// продолжение комментария: \\",
           "ещё текст `" + _MARK + "line-cont`",
           "int y;")
    slugs = {"raw-next", "raw-ml", "after-broken", "line-cont"}
    segments = []
    sa.scan([str(tmp_path)], [], str(tmp_path), segments)
    errors, checked = sa.check_comment_references(segments, slugs)
    assert errors == [] and checked == 4


def test_doc_block_reference_is_checked_not_doxygen(tmp_path):
    """Ссылка в док-блоке проверяется как ссылка (E_REF_UNKNOWN),
    а не отвергается как тег (E_DOXYGEN)."""
    _write(tmp_path, "a.c",
           "/**",
           " * see `" + _MARK + "no-such-doc`",
           " */",
           "int x;")
    segments = []
    anchors, tag_errors = sa.scan([str(tmp_path)], [], str(tmp_path), segments)
    assert anchors == [] and tag_errors == []
    ref_errors, checked = sa.check_comment_references(segments, set())
    assert [(e["file"], e["line"], e["code"]) for e in ref_errors] == \
        [("a.c", 2, "E_REF_UNKNOWN")]
    assert checked == 1


def test_scan_module_itself_is_clean():
    anchors, errors = sa.scan([MODULE_DIR], [], MODULE_DIR)
    assert anchors == []
    assert errors == []


def test_comment_references_resolve(tmp_path):
    """Ссылка в комментарии исходника резолвится: блочный и строчный
    комментарии, комментарий после кода, док-блок, hash Python и CMake."""
    _write(tmp_path, "a.c",
           "/* see `" + _MARK + "cmt-block` */",
           "// see `" + _MARK + "cmt-line`",
           "int x; /* see `" + _MARK + "cmt-tail` */",
           "/** doc: `" + _MARK + "cmt-doc` */",
           "int y;")
    _write(tmp_path, "m.py", "# see `" + _MARK + "cmt-py`", "x = 1")
    _write(tmp_path, "CMakeLists.txt", "# see `" + _MARK + "cmt-cmake`",
           "project(x)")
    slugs = {"cmt-block", "cmt-line", "cmt-tail", "cmt-doc", "cmt-py",
             "cmt-cmake"}
    segments = []
    sa.scan([str(tmp_path)], [], str(tmp_path), segments)
    errors, checked = sa.check_comment_references(segments, slugs)
    assert errors == [] and checked == 6


def test_comment_reference_unknown_fails(tmp_path):
    """Независимый слаг в каждом виде комментария → E_REF_UNKNOWN с верными
    файлом и строкой; через main() — код выхода 1."""
    _write(tmp_path, "a.c",
           "/* see `" + _MARK + "no-such-block` */",
           "// see `" + _MARK + "no-such-line`",
           "int x; /* see `" + _MARK + "no-such-tail` */",
           "/** doc: `" + _MARK + "no-such-doc` */")
    _write(tmp_path, "m.py", "# see `" + _MARK + "no-such-py`", "x = 1")
    _write(tmp_path, "CMakeLists.txt", "# see `" + _MARK + "no-such-cmake`",
           "project(x)")
    segments = []
    sa.scan([str(tmp_path)], [], str(tmp_path), segments)
    errors, checked = sa.check_comment_references(segments, set())
    assert checked == 6
    assert len(errors) == 6
    assert {e["code"] for e in errors} == {"E_REF_UNKNOWN"}
    places = {(e["file"], e["line"]) for e in errors}
    assert places == {("a.c", 1), ("a.c", 2), ("a.c", 3), ("a.c", 4),
                      ("m.py", 1), ("CMakeLists.txt", 1)}
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1


def test_code_and_literals_are_not_references(tmp_path):
    """Спан в строковом литерале C, после символьного литерала со кавычкой
    внутри, в коде Python и в Python-строке до `#` — не ссылки."""
    _write(tmp_path, "a.c",
           "const char nl = '\\n';",
           'const char *s = "see `" + _MARK + "in-str`";',
           "const char q = '\"';",
           'int t = 1;')
    _write(tmp_path, "m.py",
           'note = "see `' + _MARK + 'py-str`"',
           'x = "see `' + _MARK + 'py-before`"  # пример')
    segments = []
    sa.scan([str(tmp_path)], [], str(tmp_path), segments)
    errors, checked = sa.check_comment_references(segments, set())
    assert errors == [] and checked == 0


def test_references_count_sums_documents_and_comments(tmp_path, capsys):
    """`references` итоговой строки — сумма ссылок документов и комментариев."""
    _write(tmp_path, "reg.c",
           "/* @anchor: sum-one */", "int a;", "/* @anchor: sum-two */", "int b;")
    _write(tmp_path, "a.c", "// see `" + _MARK + "sum-one`", "int x;")
    docs = tmp_path / "docs"
    _write(docs, "r.md", "см. `" + _MARK + "sum-two`.")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 0
    summary = json.loads(_summary_line(capsys.readouterr().out))
    assert summary["references"] == 2
    assert summary["errors"] == 0


def test_without_check_comments_are_not_checked(tmp_path, capsys):
    """Без `--check` ссылки в комментариях не проверяются."""
    _write(tmp_path, "a.c", "// see `" + _MARK + "no-such`", "int x;")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet"])
    assert rc == 0
    summary = json.loads(_summary_line(capsys.readouterr().out))
    assert summary["references"] == 0


def test_line_ref_forms_fail(tmp_path, capsys):
    """Четыре формы «файл:строка» в документе → E_LINE_REF с верными
    файлом и строкой, код выхода 1."""
    docs = tmp_path / "docs"
    _write(docs, "r.md",
           "основа — file.c:12.",
           "диапазон file.c:12-20.",
           "список file.c:12, 14-16.",
           "эн-дэш file.c:12–20.")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    flagged = sorted(l for l in capsys.readouterr().out.splitlines()
                     if "E_LINE_REF" in l)
    assert len(flagged) == 4
    assert [l.split(":")[1] for l in flagged] == ["1", "2", "3", "4"]
    assert all(l.startswith("docs/r.md:") for l in flagged)


def test_line_ref_in_comments_fail(tmp_path, capsys):
    """Та же форма в комментариях: блочном, строчном, hash → E_LINE_REF."""
    _write(tmp_path, "a.c",
           "/* x.c:12 */",
           "// y.c:30-31",
           "int z;")
    _write(tmp_path, "m.py", "# " + "w" + ".c:5", "x = 1")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    flagged = sorted(l for l in capsys.readouterr().out.splitlines()
                     if "E_LINE_REF" in l)
    assert len(flagged) == 3
    assert [l.split(":")[0] for l in flagged] == ["a.c", "a.c", "m.py"]
    assert [l.split(":")[1] for l in flagged] == ["1", "2", "1"]


def test_line_ref_ignores_literals_and_code(tmp_path, capsys):
    """Форма в строковом литерале C и в Python-коде до `#` — не ссылка."""
    _write(tmp_path, "a.c",
           'const char *s = "x.c:12";',
           'const char *s = "см. `:34`";',
           "int y;")
    _write(tmp_path, "m.py",
           'v = "see q.c:7"  # комментарий',
           "w = 1")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 0
    summary = json.loads(_summary_line(capsys.readouterr().out))
    assert summary["errors"] == 0 and summary["references"] == 0


def test_line_ref_excluded_file_and_shrink(tmp_path, capsys, monkeypatch):
    """Файл из списка исключений не проверяется; список сократился —
    файл вне списка снова ловится."""
    docs = tmp_path / "docs"
    _write(docs, "x.md", "см. old.c:9.")
    monkeypatch.setattr(sa, "EXCLUDE_LINE_REF", frozenset({"docs/x.md"}))
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 0
    monkeypatch.setattr(sa, "EXCLUDE_LINE_REF", frozenset())
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    assert "E_LINE_REF" in capsys.readouterr().out


def test_bare_line_ref_form():
    """Код-спан `:N`, `:N-M`, `:N,M`, наследующий файл от предыдущей
    ссылки, — та же ошибка E_LINE_REF; не-ссылки мимо: хвост после числа
    в спане, число без кавычек, URL с портом, время."""
    for text in ("`:34`", "`:34-36`", "`:12,15`"):
        assert sa._is_line_ref("наследует " + text), text
    for text in ("`:34abc`", ":34", "https://host:8080/path", "в 12:30",
                 "`:12,15 tail`"):
        assert not sa._is_line_ref(text), text


def test_bare_line_ref_fails(tmp_path, capsys):
    """Голое число в код-спане в документе и в комментариях исходников —
    E_LINE_REF: код возврата 1, верные файлы и строки."""
    docs = tmp_path / "docs"
    _write(docs, "r.md", "наследует `:34-36`.")
    _write(tmp_path, "a.c", "int x;", "// см. `:34`")
    hash_leader = "#"
    bare = "см. `" + ":12,15" + "`"
    _write(tmp_path, "m.py", "v = 1  " + hash_leader + " " + bare, "w = 2")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    flagged = [l for l in capsys.readouterr().out.splitlines()
               if "E_LINE_REF" in l]
    assert [l.split(":")[0] + ":" + l.split(":")[1] for l in flagged] == \
        ["docs/r.md:1", "a.c:2", "m.py:1"]


def test_line_ref_guards(tmp_path, capsys):
    """Абсолютный путь, сегмент-версия и путь внутри URL — не ссылки."""
    docs = tmp_path / "docs"
    _write(docs, "r.md",
           "версия gcc/12.2.0/include/x.h:1.",
           "абсолютный /usr/include/x.h:42.",
           "url https://host/o/r/blob/master/x.c:12.")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 0
    summary = json.loads(_summary_line(capsys.readouterr().out))
    assert summary["errors"] == 0


def test_line_ref_extension_sets(tmp_path, capsys):
    """Расширения — ровно множества сканера: `.bash` и `.inc` ловятся,
    шаблон `.in` — нет."""
    docs = tmp_path / "docs"
    _write(docs, "r.md",
           "скрипт runner.bash:12.",
           "заголовок header.inc:12.",
           "шаблон version.c.in:12.")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    flagged = sorted(l for l in capsys.readouterr().out.splitlines()
                     if "E_LINE_REF" in l)
    assert len(flagged) == 2
    assert flagged[0].startswith("docs/r.md:1:")
    assert flagged[1].startswith("docs/r.md:2:")


def test_exclude_line_ref_entries_are_alive():
    """Инвариант списка исключений: каждый путь существует и содержит хотя
    бы одну форму «файл:строка» — иначе запись мёртвая, удаляется из
    списка (список только сокращается)."""
    for rel in sorted(sa.EXCLUDE_LINE_REF):
        path = os.path.join(sa.REPO_ROOT, rel.replace("/", os.sep))
        assert os.path.isfile(path), "мёртвая запись: нет файла: %s" % rel
        with open(path, encoding="utf-8", errors="replace") as fh:
            body = fh.read()
        assert sa._is_line_ref(body), "мёртвая запись: нет форм: %s" % rel


def test_line_ref_counted_in_errors_references_unchanged(tmp_path, capsys):
    """E_LINE_REF входит в итоговый errors и не портит подсчёт references."""
    docs = tmp_path / "docs"
    _write(docs, "r.md", "место `" + _MARK + "doc-anchor` и file.c:12.")
    _write(tmp_path, "reg.c", "/* @anchor: doc-anchor */", "int a;")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    summary = json.loads(_summary_line(capsys.readouterr().out))
    assert summary["references"] == 1
    assert summary["errors"] == 1


def test_relative_links_resolved(tmp_path, capsys):
    """Живые формы резолвятся: файл, каталог, файл с фрагментом,
    проценты-кодирование цели, картинка; relative_links — число
    проверенных целей."""
    _write(tmp_path, "README.md",
           "[файл](AGENTS.md)",
           "[каталог](docs/engineering)",
           "[фрагмент](docs/engineering/x.md#раздел)",
           "[проценты](mdbx.h%2B%2B)",
           "![картинка](docs/img.png)")
    _write(tmp_path, "AGENTS.md", "правила")
    _write(tmp_path, "docs/engineering/x.md", "документ")
    _write(tmp_path, "mdbx.h++", "// api")
    _write(tmp_path, "docs/img.png", "png")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 0
    summary = json.loads(_summary_line(capsys.readouterr().out))
    assert summary["relative_links"] == 5
    assert summary["errors"] == 0


def test_relative_link_dead_fail(tmp_path, capsys):
    """Мёртвая относительная ссылка → E_LINK_DEAD с верными файлом и
    строкой, сообщение называет цель; фрагмент не спасает; через main() —
    код выхода 1."""
    _write(tmp_path, "README.md",
           "живая [файл](AGENTS.md).",
           "мёртвая [нет](no-such.md).",
           "с фрагментом [нет](no-such.md#раздел).")
    _write(tmp_path, "AGENTS.md", "правила")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    flagged = [l for l in capsys.readouterr().out.splitlines()
               if "E_LINK_DEAD" in l]
    assert len(flagged) == 2
    assert flagged[0].startswith("README.md:2:")
    assert "no-such.md" in flagged[0]
    assert flagged[1].startswith("README.md:3:")


def test_relative_links_scope(tmp_path, capsys):
    """Проверяются только документы из LINK_SCOPE: мёртвая ссылка в файле
    вне набора — не проверяется, в подкаталоге docs/engineering —
    проверяется."""
    _write(tmp_path, "docs/other/x.md", "[вне набора](missing.md)")
    _write(tmp_path, "skynet/x.md", "[вне набора](missing.md)")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 0
    _write(tmp_path, "docs/engineering/sub/x.md", "[подкаталог](missing.md)")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    flagged = [l for l in capsys.readouterr().out.splitlines()
               if "E_LINK_DEAD" in l]
    assert len(flagged) == 1
    assert flagged[0].startswith("docs/engineering/sub/x.md:1:")


def test_relative_links_guards(tmp_path, capsys):
    """Формы, которые ссылкой на файл репозитория не являются, не
    проверяются: цель-фрагмент, внешние со схемой, абсолютная, с
    заголовком, с незакрытой скобкой в пути, ведущая вне репозитория."""
    _write(tmp_path, "README.md",
           "[фрагмент](#раздел)",
           "[внешняя](https://host/x.md)",
           "[почта](mailto:a@b.c)",
           "[абсолютная](/etc/x.md)",
           "[заголовок](x.md \"титул\")",
           "[скобка](x(1).md)",
           "[угловая](<a>b>)",
           "[вне](../outside.md)")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 0
    summary = json.loads(_summary_line(capsys.readouterr().out))
    assert summary["relative_links"] == 0
    assert summary["errors"] == 0


def test_relative_links_fenced_code(tmp_path, capsys):
    """Ссылки внутри ограждённых блоков кода — примеры, не ссылки; после
    закрывающего ограждения проверяются снова; ~~~ тоже ограждение."""
    _write(tmp_path, "docs/engineering/x.md",
           "```text",
           "[внутри](missing-inside.md)",
           "```",
           "[снаружи](missing-outside.md)",
           "~~~",
           "[тильда](missing-tilde.md)",
           "~~~")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    flagged = [l for l in capsys.readouterr().out.splitlines()
               if "E_LINK_DEAD" in l]
    assert len(flagged) == 1
    assert flagged[0].startswith("docs/engineering/x.md:4:")


def test_relative_links_not_in_code_spans(tmp_path, capsys):
    """Ссылка внутри инлайн код-спана — не ссылка: одиночные и двойные
    бэктики, спан через строку (незакрытый ран закрывается на следующей);
    та же ссылка вне спана на той же строке ловится."""
    _write(tmp_path, "README.md",
           "спан: `[x](dead-code.md)` и [нет](dead-out.md).",
           "двойной: ``[x](dead-dd.md)`` [нет](dead-out2.md).",
           "через строку: `",
           "[x](dead-cross.md)` [нет](dead-out3.md).",
           "закрытый перед: `раз` [нет](dead-out4.md)")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    flagged = [l for l in capsys.readouterr().out.splitlines()
               if "E_LINK_DEAD" in l]
    assert [l.split(":")[1] for l in flagged] == ["1", "2", "4", "5"]
    assert all("dead-code" not in l and "dead-dd" not in l
               and "dead-cross" not in l for l in flagged)


def test_relative_links_not_in_html_comment(tmp_path, capsys):
    """Ссылка внутри HTML-комментария — не ссылка: однострочный и
    многострочный; ссылка после закрытия ловится — на той же строке и
    на строке после многострочного комментария."""
    _write(tmp_path, "README.md",
           "однострочный: <!-- [x](dead-html.md) --> [нет](dead-out.md).",
           "многострочный: <!--",
           "[x](dead-html-ml.md)",
           "всё ещё комментарий --> [нет](dead-out2.md).")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    flagged = [l for l in capsys.readouterr().out.splitlines()
               if "E_LINK_DEAD" in l]
    assert [l.split(":")[1] for l in flagged] == ["1", "4"]
    assert all("dead-html" not in l for l in flagged)


def test_relative_links_nested_fence(tmp_path, capsys):
    """Ограждение закрывается раном того же символа не меньшей длины,
    чем открывшее: ``` внутри ```` не закрывает — ссылка во вложенном
    ограждении не проверяется; после закрытия внешнего — ловится."""
    _write(tmp_path, "docs/engineering/x.md",
           "````text",
           "```python",
           "[внутри](missing-nested.md)",
           "```",
           "````",
           "[снаружи](missing-outside.md)")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    flagged = [l for l in capsys.readouterr().out.splitlines()
               if "E_LINK_DEAD" in l]
    assert len(flagged) == 1
    assert flagged[0].startswith("docs/engineering/x.md:6:")


def test_case_exact_ignores_case_insensitive_hit(tmp_path):
    """Имя цели сверяется с фактическим с точностью до байта: цель в
    другом регистре (exists() отвечает на нечувствительной к регистру ФС)
    не считается существующей; точное имя и нечитаемый каталог — да."""
    _write(tmp_path, "docs/Alive.md", "документ")
    exact = os.path.join(str(tmp_path), "docs", "Alive.md")
    other = os.path.join(str(tmp_path), "docs", "alive.md")
    listings = {}
    assert sa._case_exact(exact, listings) is True
    assert sa._case_exact(other, listings) is False
    missing = os.path.join(str(tmp_path), "no-such", "x.md")
    assert sa._case_exact(missing, listings) is True


def test_exclude_link_dead_suppresses(tmp_path, capsys, monkeypatch):
    """Пара (файл, цель) из списка исключений не проверяется; без списка
    — E_LINK_DEAD (список только сокращается)."""
    _write(tmp_path, "docs/engineering/x.md", "[d](missing.md)")
    pair = ("docs/engineering/x.md", "missing.md")
    monkeypatch.setattr(sa, "EXCLUDE_LINK_DEAD", frozenset({pair}))
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 0
    monkeypatch.setattr(sa, "EXCLUDE_LINK_DEAD", frozenset())
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    assert "E_LINK_DEAD" in capsys.readouterr().out


def test_exclude_link_dead_entries_are_alive():
    """Инвариант списка исключений ссылок: файл существует, содержит
    ссылку на цель, и цель по-прежнему не существует — иначе запись
    мёртвая, удаляется из списка (список только сокращается)."""
    for rel, target in sorted(sa.EXCLUDE_LINK_DEAD):
        path = os.path.join(sa.REPO_ROOT, rel.replace("/", os.sep))
        assert os.path.isfile(path), "мёртвая запись: нет файла: %s" % rel
        resolved = os.path.normpath(
            os.path.join(os.path.dirname(path), target))
        assert not os.path.exists(resolved), \
            "исключение разрешилось, верните проверку: %s -> %s" % (rel,
                                                                    target)
        with open(path, encoding="utf-8", errors="replace") as fh:
            body = fh.read()
        targets = [sa._md_link_target(m.group(1))
                   for m in sa._MD_LINK_RE.finditer(body)]
        assert target in targets, \
            "мёртвая запись: нет ссылки: %s -> %s" % (rel, target)


def test_link_scope_entries_are_alive():
    """Инвариант набора LINK_SCOPE: каждый корень существует в
    репозитории — иначе мёртвая запись набора."""
    for entry in sa.LINK_SCOPE:
        assert os.path.exists(
            os.path.join(sa.REPO_ROOT, entry.replace("/", os.sep))), entry


def test_doc_paths_resolved(tmp_path):
    """Живой путь docs/** и skynet/** в комментарии src/** резолвится;
    doc_paths — число проверенных путей."""
    _write(tmp_path, "docs/engineering/probe-bus.md", "каталог маркеров")
    _write(tmp_path, "skynet/tools/probes.py", "# инструмент")
    _write(tmp_path, "src/a.c",
           "/* see docs/engineering/probe-bus.md */",
           "// skynet/tools/probes.py — инструмент",
           "int x;")
    segments = []
    sa.scan([str(tmp_path)], [], str(tmp_path), segments)
    errors, checked = sa.check_doc_paths(str(tmp_path), segments)
    assert errors == [] and checked == 2


def test_doc_path_dead_fail(tmp_path, capsys):
    """Мёртвый путь в комментарии src/** → E_PATH_DEAD с верными файлом и
    строкой, сообщение называет путь; через main() — код выхода 1."""
    _write(tmp_path, "src/b.c",
           "/* see skynet/probes.md */",
           "int y;")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    flagged = [l for l in capsys.readouterr().out.splitlines()
               if "E_PATH_DEAD" in l]
    assert len(flagged) == 1
    assert flagged[0].startswith("src/b.c:1:")
    assert "skynet/probes.md" in flagged[0]


def test_doc_path_scope_limits(tmp_path, capsys):
    """Комментарии src/** и верхнего уровня tests/ (*.h, *.c) проверяются;
    глубже tests/ и вне их — нет."""
    _write(tmp_path, "docs/engineering/alive.md", "документ")
    _write(tmp_path, "tests/ut/x.c++", "// docs/engineering/missing.md",
           "int x;")
    _write(tmp_path, "examples/e.c", "// docs/engineering/missing.md",
           "int x;")
    _write(tmp_path, "tests/api.h", "// docs/engineering/missing.md")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    flagged = [l for l in capsys.readouterr().out.splitlines()
               if "E_PATH_DEAD" in l]
    assert [l.split(":")[0] for l in flagged] == ["tests/api.h"]


def test_doc_path_guards(tmp_path):
    """Формы, которые указателем на файл репозитория не являются, не
    проверяются: путь внутри URL, содержимое литерала, .html страницы
    сайта (в том числе усечённое «…index.h»), префикс вне docs|skynet,
    путь без расширения."""
    _write(tmp_path, "src/g.c",
           "// url https://android.googlesource.com/platform/bionic/+/master"
           "/docs/32-bit-abi.md",
           'const char *lit = "docs/missing.md";',
           "// страница сайта docs/en/overview/index.html",
           "// префикс docsx/missing.md и docs/missing без расширения",
           "// не множество docs/missing.mdq",
           "int z;")
    segments = []
    sa.scan([str(tmp_path)], [], str(tmp_path), segments)
    errors, checked = sa.check_doc_paths(str(tmp_path), segments)
    assert errors == [] and checked == 0


def test_doc_path_extension_continuation(tmp_path, capsys):
    """Подчёркивание после расширения продолжает имя файла:
    `docs/real.md_old` не матчится как `docs/real.md` — ложной ошибки
    нет; мёртвый путь той же формы в соседней строке находится."""
    _write(tmp_path, "docs/engineering/real.md_old", "старая копия")
    _write(tmp_path, "src/h.c",
           "// see docs/engineering/real.md_old",
           "// see docs/engineering/gone.md",
           "int x;")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    flagged = [l for l in capsys.readouterr().out.splitlines()
               if "E_PATH_DEAD" in l]
    assert len(flagged) == 1
    assert flagged[0].startswith("src/h.c:2:")
    assert "gone.md" in flagged[0] and "real.md" not in flagged[0]


def test_new_regexes_no_catastrophic_backtracking(tmp_path, capsys):
    """Новые регулярные выражения и строчный разбор на незакрытых
    ограничителях завершаются за доли секунды: 10 000 символов без
    закрывающей скобки, без ограждения блока, без конца расширения; стек
    открывающих скобок; незакрытый HTML-комментарий — хвост на 100 000+
    символов и 20 000 открывающих `<!--` с код-спанами и ссылкой до них:
    ссылка до комментария проверяется, открытый хвост regex-ом не
    сканируется."""
    import time
    cases = (
        "[" + "a" * 10000 + "](" + "b" * 10000,
        "[t](" + " " * 10000,
        "docs/" + "c" * 10000,
        "docs/x." + "d" * 10000,
        "[" * 5000 + "(" * 5000,
    )
    started = time.monotonic()
    for text in cases:
        for m in sa._MD_LINK_RE.finditer(text):
            sa._md_link_target(m.group(1))
        list(sa._DOC_PATH_RE.finditer(text))
    _write(tmp_path, "docs/engineering/x.md",
           "`sp` [x](missing-a.md) `sp` <!-- " + "t" * 100000
           + " <!-- " * 20000,
           " --> [z](missing-c.md)")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    flagged = [l for l in capsys.readouterr().out.splitlines()
               if "E_LINK_DEAD" in l]
    assert rc == 1
    assert [l.split(":")[1] for l in flagged] == ["1", "2"]
    assert time.monotonic() - started < 2.0
