"""Тесты сканера явных якорей кода (tools/scan_anchors.py).

Чистый Python: фикстуры пишутся в tmp_path, БД не открывается. Строки
hash-семейства с тегом собираются функцией hash_tag(), чтобы сканер
репозитория не увидел тег в самом тесте.
"""

import json
import os
import shutil
import subprocess
import sys

import pytest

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
    """`.md` — не исходник и не попадает в сегменты комментариев исходников
    (hash-проход видел бы только строки на `#` и задваивал бы ошибки);
    теги документов собирает отдельный обход (test_md_tag_forms)."""
    assert sa.family_of("doc.md") == ""
    assert sa.family_of("data.json") == ""
    assert sa.family_of("notes.txt") == ""
    _write(tmp_path, "doc.md", "упоминание: " + _MARK + " some-slug",
           "# reg" + ".c:12 и " + "AGENTS" + ".md §8")
    _write(tmp_path, "data.json", '{"k": "' + _MARK + ' some-slug"}')
    _write(tmp_path, "notes.txt", _MARK + " some-slug")
    anchors, errors = sa.scan([str(tmp_path)], [], str(tmp_path))
    assert anchors == []
    assert errors == []
    segments = []
    sa.scan([str(tmp_path)], [], str(tmp_path), segments)
    assert segments == []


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


@pytest.mark.git_walk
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
    anchors, errors = sa.scan([str(tmp_path)], [], str(tmp_path), segments)
    # строка-комментарий со ссылками — не кандидат в теги (код-спаны убраны
    # до распознавания), E_FORM/E_DOXYGEN нет — и в hash-семействе тоже
    assert anchors == [] and errors == []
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
    списка (список только сокращается). Единственное исключение —
    ADR-экспорт (`skynet/knowledge-adr.yaml`): формы «файл:строка»
    появляются в нём вместе с данными и сегодня допустимо отсутствуют;
    остальные сгенерированные экспорты живую форму держат и проверяются."""
    for rel in sorted(sa.EXCLUDE_LINE_REF):
        path = os.path.join(sa.REPO_ROOT, rel.replace("/", os.sep))
        assert os.path.isfile(path), "мёртвая запись: нет файла: %s" % rel
        if rel == "skynet/knowledge-adr.yaml":
            continue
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


@pytest.mark.git_walk
def test_untracked_not_scanned_and_git_fallback(tmp_path, monkeypatch, capsys):
    """В репозитории сканируется и проверяется только отслеживаемое
    (`git ls-files`, индекс = отслеживаемое + staged): неотслеживаемый файл
    с битым тегом и ссылкой «файл:строка» ошибки не порождает; `--exclude`
    действует и на отслеживаемое. При недоступном git обход возвращается
    к полному проходу — тот же файл пойман. Без git — skip."""
    if shutil.which("git") is None:
        pytest.skip("git недоступен")
    root = tmp_path / "repo"
    _write(root, "keep.c", "/* " + _MARK + " git-keep */", "int a;")
    _write(root, "docs/keep.md", "см. `" + _MARK + "git-keep`.")
    _write(root, "stray.c", "/* " + _MARK + " Bad_Slug */", "int b;")
    _write(root, "docs/stray.md", "см. file.c:12.")
    subprocess.run(["git", "-C", str(root), "init", "--quiet"], check=True)
    subprocess.run(["git", "-C", str(root), "add", "keep.c", "docs/keep.md"],
                   check=True)
    rc = sa.main(["--root", str(root), "--no-out", "--quiet",
                  "--check", str(root)])
    assert rc == 0
    summary = json.loads(_summary_line(capsys.readouterr().out))
    assert summary["anchors"] == 1
    assert summary["references"] == 1
    assert summary["errors"] == 0
    # --exclude действует и при обходе отслеживаемого
    anchors, errors = sa.scan([str(root)], [str(root / "docs")], str(root))
    assert errors == [] and _slugs(anchors) == ["git-keep"]

    def git_unavailable(*args, **kwargs):
        raise OSError("git недоступен")

    monkeypatch.setattr(sa.subprocess, "run", git_unavailable)
    anchors, errors = sa.scan([str(root)], [], str(root))
    assert _slugs(anchors) == ["git-keep"]
    assert [(e["file"], e["code"]) for e in errors] == [("stray.c", "E_SLUG")]
    line_refs = []
    ref_errors, checked = sa.check_references([str(root / "docs")],
                                              {"git-keep"}, str(root),
                                              line_refs)
    assert checked == 1 and ref_errors == []
    assert [(e["file"], e["code"]) for e in line_refs] == \
        [("docs/stray.md", "E_LINE_REF")]


def test_output_streams_reconfigured_utf8(tmp_path, monkeypatch):
    """stdout и stderr перенастраиваются на UTF-8: сообщение с кириллицей
    и тире печатается в поток с чужой кодовой страницей (cp1252, strict)
    без UnicodeEncodeError, байты потока — UTF-8; поток без reconfigure
    остаётся как есть."""
    import io
    root = tmp_path / "repo"
    _write(root, "bad.c", "/* " + _MARK + " Bad_Slug */", "int x;")
    out_buf, err_buf = io.BytesIO(), io.BytesIO()
    monkeypatch.setattr(sys, "stdout",
                        io.TextIOWrapper(out_buf, encoding="cp1252",
                                         errors="strict"))
    monkeypatch.setattr(sys, "stderr",
                        io.TextIOWrapper(err_buf, encoding="cp1252",
                                         errors="strict"))
    rc = sa.main(["--root", str(root), "--no-out", "--quiet"])
    sys.stdout.flush()
    assert rc == 1
    out_text = out_buf.getvalue().decode("utf-8")
    assert "E_SLUG" in out_text
    assert "слаг не соответствует" in out_text
    rc = sa.main(["--root", str(root), "--no-out", "--quiet",
                  "--check", str(root / "no-such")])
    sys.stderr.flush()
    assert rc == 2
    assert "корень не найден" in err_buf.getvalue().decode("utf-8")
    # поток без reconfigure (подмена в тестах) не ломает вывод
    plain = io.StringIO()
    monkeypatch.setattr(sys, "stdout", plain)
    rc = sa.main(["--root", str(root), "--no-out", "--quiet"])
    assert rc == 1
    assert "E_SLUG" in plain.getvalue()


def test_md_tag_forms_and_place(tmp_path):
    """Тег документа — HTML-комментарий на отдельной строке: свободная и
    компактная формы, отступ; line/context по общему правилу; не по форме —
    E_FORM; строка-место не может начинаться с opener'а комментария —
    E_GAP."""
    _write(tmp_path, "a.md",
           "<!-- @anchor: md-one -->",
           "### 8.7 Interrelations",
           "<!--@anchor:md-two-->",
           "text",
           "  <!-- @anchor: md-three -->  ",
           "indented place",
           "<!-- @anchor: md-form --> нет",
           "place",
           "<!-- @anchor: md-gap -->",
           "<!-- продолжение -->")
    anchors, errors = sa.scan_documents([str(tmp_path)], str(tmp_path))
    assert _slugs(anchors) == ["md-one", "md-two", "md-three"]
    by = {a["slug"]: a for a in anchors}
    assert by["md-one"]["line"] == 2
    assert by["md-one"]["context"] == "### 8.7 Interrelations"
    assert by["md-two"]["line"] == 4
    assert by["md-three"]["line"] == 6
    assert [(e["file"], e["line"], e["code"]) for e in errors] == \
        [("a.md", 7, "E_FORM"), ("a.md", 9, "E_GAP")]


def test_md_tags_in_every_run_and_dup_across_kinds(tmp_path, capsys):
    """Теги документов собираются каждым запуском: без `--check` артефакт
    содержит якорь документа; с `--check` ссылка на него резолвится; слаг,
    занятый исходником и документом, — один E_DUP по объединению, якорь
    один."""
    root = tmp_path / "repo"
    _write(root, "a.md", "<!-- @anchor: doc-tag -->", "place")
    _write(root, "m.py", hash_tag("src-tag"), "x = 1")
    artifact = tmp_path / "out" / "anchors.json"
    rc = sa.main(["--root", str(root), "--out", str(artifact), "--quiet"])
    assert rc == 0
    capsys.readouterr()
    with open(artifact, encoding="utf-8") as fh:
        assert _slugs(json.load(fh)) == ["doc-tag", "src-tag"]
    _write(root, "b.md", "см. `" + _MARK + "doc-tag`.")
    rc = sa.main(["--root", str(root), "--no-out", "--quiet",
                  "--check", str(root)])
    assert rc == 0
    summary = json.loads(_summary_line(capsys.readouterr().out))
    assert summary["anchors"] == 2 and summary["references"] == 1
    _write(root, "m.py", hash_tag("doc-tag"), "x = 1")
    rc = sa.main(["--root", str(root), "--no-out", "--quiet",
                  "--check", str(root)])
    assert rc == 1
    out = capsys.readouterr().out
    assert out.count(": E_DUP:") == 1
    # дубликат в anchors не попадает: якорь один, за исходником
    assert json.loads(_summary_line(out))["anchors"] == 1


def test_md_hash_lines_counted_once(tmp_path, capsys):
    """Строка документа на решётке с обеими формами даёт ровно одну
    E_LINE_REF и одну E_SECTION_REF: hash-проход исходников `.md` не видит,
    строка не считается дважды."""
    docs = tmp_path / "docs"
    _write(docs, "r.md",
           "# " + "see r" + ".c:5",
           "# " + "RULES" + ".md §8")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    out = capsys.readouterr().out
    assert out.count(": E_LINE_REF:") == 1
    assert out.count(": E_SECTION_REF:") == 1


def test_section_ref_forms_fail(tmp_path, capsys):
    """Формы «документ.md §N» из корпуса: простой хвост, кавычки « » ` ' ",
    хвост markdown-ссылки с сегментами «..», точечное число, диапазон и
    списки — E_SECTION_REF с верными файлом и строкой, код возврата 1."""
    docs = tmp_path / "docs"
    _write(docs, "r.md",
           "основа (AGENTS.md §8.7).",
           "код-спан `AGENTS.md` §7.",
           "кавычки «AGENTS.md» §15.",
           "одинарная 'AGENTS.md' §7.",
           "двойная \"AGENTS.md\" §15.",
           "хвост ссылки [AGENTS.md](../../AGENTS.md) §8.7 —",
           "другой (tests/AGENTS.md) §3,",
           "точечное build.md §6.4.",
           "список inv.md §5, §7.",
           "точка-с-запятой inv.md §10.1, §17.2;",
           "диапазон probe.md §1–§5.")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    flagged = [l for l in capsys.readouterr().out.splitlines()
               if ": E_SECTION_REF:" in l]
    assert [l.split(":")[1] for l in flagged] == \
        [str(n) for n in range(1, 12)]
    assert all(l.startswith("docs/r.md:") for l in flagged)


def test_section_ref_guards(tmp_path, capsys):
    """Не ссылки: абсолютный путь, сегмент-версия, голый знак без
    документа, обращённый порядок, знак в заголовке без пути, знак без
    числа, число без знака."""
    docs = tmp_path / "docs"
    _write(docs, "r.md",
           "абсолютный /usr/include/x.md §3.",
           "версия gcc/12.2.0/x.md §1.",
           "голый знак (§8.7) без документа.",
           "обращённый §2 of cursor-mechanics.md.",
           "заголовок ## §4.1.",
           "знак без числа AGENTS.md §.",
           "число без знака AGENTS.md 8.7.")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 0
    summary = json.loads(_summary_line(capsys.readouterr().out))
    assert summary["errors"] == 0


def test_section_ref_multi_run_one_edit_rule():
    """Многочисленная ссылка — одно совпадение на весь ряд чисел, в обоих
    порядках; после замены первого числа в любом порядке остаток теряет
    смежный путь (якорь-спан рвёт смежность пути, хвоста и знака) и гейтом
    не виден — правило миграции: весь ряд заменяется одной правкой."""
    assert sa._is_section_ref("правило (inv.md §5, §7).")
    assert sa._is_section_ref("правило (inv.md §7, §5).")
    assert not sa._is_section_ref("(inv.md, `@anchor:inv-x`), §7.")
    assert not sa._is_section_ref("(inv.md, `@anchor:inv-x`), §5.")
    assert not sa._is_section_ref(
        "(inv.md, `@anchor:inv-x`, `@anchor:inv-y`).")


def test_section_ref_excluded_and_generated(tmp_path, capsys, monkeypatch):
    """Файл из списка исключений свободен от ссылок на другие документы;
    сгенерированный экспорт не проверяется вовсе, даже с живой формой;
    список сократился — файл снова ловится целиком."""
    docs = tmp_path / "docs"
    _write(docs, "x.md", "см. build.md §6.4.")
    _write(docs, "gen.md", "см. AGENTS.md §8.")
    monkeypatch.setattr(sa, "EXCLUDE_SECTION_REF",
                        frozenset({"docs/x.md", "docs/gen.md"}))
    monkeypatch.setattr(sa, "GENERATED_SECTION_REF",
                        frozenset({"docs/gen.md"}))
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 0
    monkeypatch.setattr(sa, "EXCLUDE_SECTION_REF", frozenset())
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    out = capsys.readouterr().out
    assert "docs/x.md:1: E_SECTION_REF:" in out
    assert "docs/gen.md" not in out


def _gate_texts(rel):
    """Тексты файла, которые гейт проверяет: тело `.md`, сегменты
    комментариев из scan_file (один механизм с гейтом), для `.md` — строки
    целиком."""
    path = os.path.join(sa.REPO_ROOT, rel.replace("/", os.sep))
    rel_repo = os.path.relpath(path, sa.REPO_ROOT).replace(os.sep, "/")
    if sa.family_of(os.path.basename(path)) == "":
        with open(path, encoding="utf-8", errors="replace") as fh:
            return fh.read().splitlines()
    segments = []
    _, _ = sa.scan_file(path, rel_repo, segments)
    assert segments and segments[0][0] == rel_repo
    return [t for _, t in segments[0][1]]


def test_section_ref_entries_are_alive():
    """Инвариант списка исключений E_SECTION_REF: каждая запись существует;
    записи GENERATED_SECTION_REF (постоянные — файл перезаписывается
    экспортом хранилища) живой формой не проверяются, остальные содержат
    живую форму — иначе запись мёртвая и удаляется из списка."""
    for rel in sorted(sa.EXCLUDE_SECTION_REF):
        path = os.path.join(sa.REPO_ROOT, rel.replace("/", os.sep))
        assert os.path.isfile(path), "мёртвая запись: нет файла: %s" % rel
        if rel in sa.GENERATED_SECTION_REF:
            continue
        assert any(sa._is_section_ref(t) for t in _gate_texts(rel)), \
            "мёртвая запись: нет живой формы: %s" % rel
    for rel in sorted(sa.GENERATED_SECTION_REF):
        path = os.path.join(sa.REPO_ROOT, rel.replace("/", os.sep))
        assert os.path.isfile(path), "нет сгенерированного файла: %s" % rel


def test_generated_skill_copies_inherit_on_real_tree():
    """Инвариант наследования на реальном дереве: маркер каждой
    сгенерированной копии скилла называет существующий канонический
    файл; копия судится в режиме канона (guideline_only, если канон в
    EXCLUDE_SECTION_REF) и живой формы «документ.md §N» не несёт —
    гейт реального дерева остаётся зелёным без записей копий в списке.
    Копией считается лишь файл, распознанный штатным
    `_generated_copy_source()` (маркер в шапке, сразу после
    фронтматтера): генератор сохраняет и локальные несгенерированные
    скиллы, инвариант копии на них не распространяется."""
    for tree in sa.GENERATED_COPY_ROOTS:
        base = os.path.join(sa.REPO_ROOT, tree.rstrip("/"))
        if not os.path.isdir(base):
            continue
        for entry in sorted(os.listdir(base)):
            copy_dir = os.path.join(base, entry)
            skill = os.path.join(copy_dir, "SKILL.md")
            if not os.path.isfile(skill):
                continue
            with open(skill, encoding="utf-8") as fh:
                lines = fh.read().splitlines()
            rel = os.path.relpath(skill, sa.REPO_ROOT).replace(os.sep, "/")
            source = sa._generated_copy_source(rel, list(enumerate(lines, 1)))
            if source is None:
                continue  # локальный несгенерированный скилл — он сохраняется
            canonical = os.path.join(sa.REPO_ROOT,
                                     source.replace("/", os.sep))
            assert os.path.isfile(canonical), \
                "маркер называет отсутствующий канон: %s" % source
            guideline_only = source in sa.EXCLUDE_SECTION_REF
            live = [sa._is_section_ref(t, guideline_only) for t in lines]
            assert not any(live), \
                "копия несёт живую форму «документ.md §N»: %s" % skill


def test_generated_copy_carries_no_tag(tmp_path):
    """Сгенерированная копия скилла тегов не несёт: тот же слаг в каноне
    и в двух деревьях копий не даивает якорь и не краснеет E_DUP —
    тег собирается один раз, из канона; файл в дереве копий без маркера
    тегом остаётся (пропуск — по маркеру, не по пути)."""
    marker = ("<!-- generated from skills/profiles/coordinator/SKILL.md "
              "by tests/ci/sync_skills.py; do not edit -->")
    _write(tmp_path, "skills/profiles/coordinator/SKILL.md",
           "<!-- " + _MARK + " coord-peak-hours -->", "place")
    for tree in (".agents/skills/coordinator", ".opencode/skills/coordinator"):
        _write(tmp_path, tree + "/SKILL.md",
               "---", "name: coordinator", "---", "", marker, "",
               "<!-- " + _MARK + " coord-peak-hours -->", "place")
    _write(tmp_path, ".agents/skills/stranger/SKILL.md",
           "---", "name: stranger", "---", "",
           "<!-- " + _MARK + " coord-stranger-tag -->", "place")
    anchors, errors = sa.scan_documents([str(tmp_path)], str(tmp_path))
    assert _slugs(anchors) == ["coord-stranger-tag", "coord-peak-hours"]
    assert errors == []


def test_marker_quote_is_not_a_generated_copy(tmp_path):
    """Файл с цитатой маркера — не сгенерированная копия: README дерева
    копий (.opencode/skills/README.md) приводит маркер как пример текста,
    и распознавание копии требует SKILL.md с маркером в шапке, сразу
    после фронтматтера (render() генератора tests/ci/sync_skills.py).
    Цитата в глубине файла копией не считается: тег README собирается,
    SKILL.md с маркером в теле — тоже."""
    marker = ("<!-- generated from skills/profiles/x/SKILL.md "
              "by tests/ci/sync_skills.py; do not edit -->")
    _write(tmp_path, ".opencode/skills/README.md",
           "# Active skills",
           "",
           "после него маркер",
           "  `" + marker + "`,",
           "<!-- " + _MARK + " readme-quote-tag -->", "place")
    _write(tmp_path, ".opencode/skills/x/SKILL.md",
           "---", "name: x", "---", "",
           "Тело цитирует маркер: `" + marker + "`.",
           "<!-- " + _MARK + " body-quote-tag -->", "place")
    anchors, errors = sa.scan_documents([str(tmp_path)], str(tmp_path))
    assert sorted(_slugs(anchors)) == ["body-quote-tag", "readme-quote-tag"]
    assert errors == []


def test_md_symlink_skipped(tmp_path):
    """Обход документов берёт только обычные файлы: символическая ссылка
    на файл с тегами не задаивает якорь и не даёт ложный E_DUP; обход
    валидации пропускает её так же."""
    docs = tmp_path / "docs"
    _write(docs, "a.md", "<!-- @anchor: link-check -->", "place")
    try:
        os.symlink(docs / "a.md", docs / "link.md")
    except (OSError, NotImplementedError, AttributeError):
        pytest.skip("символические ссылки недоступны")
    _write(docs, "r.md", "см. `" + _MARK + "link-check`.")
    anchors, errors = sa.scan_documents([str(docs)], str(tmp_path))
    assert _slugs(anchors) == ["link-check"] and errors == []
    ref_errors, checked = sa.check_references([str(docs)], {"link-check"},
                                              str(tmp_path))
    # ссылка из символьной копии не задваивается: посчитана один раз
    assert checked == 1 and ref_errors == []


def test_section_ref_in_comments_fail(tmp_path, capsys):
    """Та же ссылка на раздел в комментариях исходников — блочном,
    док-блоке Doxygen и хвосте решётки — E_SECTION_REF (близнец
    проверки «файл:строка» в комментариях)."""
    _write(tmp_path, "a.c",
           "/* x.md §3 */",
           "/** см. x.md §3 */",
           "int z;")
    _write(tmp_path, "m.py", "# " + "RULES" + ".md §8", "x = 1")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    flagged = [l for l in capsys.readouterr().out.splitlines()
               if ": E_SECTION_REF:" in l]
    assert [l.split(":")[0] for l in flagged] == ["a.c", "a.c", "m.py"]
    assert [l.split(":")[1] for l in flagged] == ["1", "2", "1"]


def test_section_ref_exemption_is_per_target(tmp_path, capsys, monkeypatch):
    """Список исключений освобождает файл только от ссылок на другие
    документы: новая ссылка на руководство проверяется и в нём;
    сгенерированный экспорт не проверяется вовсе."""
    docs = tmp_path / "docs"
    _write(docs, "listed.md", "другой build.md §6.4.")
    _write(docs, "listed2.md", "новая AGENTS.md §8.")
    _write(docs, "gen.md", "новая AGENTS.md §8.")
    monkeypatch.setattr(sa, "EXCLUDE_SECTION_REF",
                        frozenset({"docs/listed.md", "docs/listed2.md"}))
    monkeypatch.setattr(sa, "GENERATED_SECTION_REF",
                        frozenset({"docs/gen.md"}))
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    out = capsys.readouterr().out
    assert "docs/listed2.md:1: E_SECTION_REF:" in out
    assert "docs/listed.md" not in out
    assert "docs/gen.md" not in out


def test_section_ref_generated_copy_inherits_exclusion(tmp_path, capsys,
                                                       monkeypatch):
    """Сгенерированная копия скилла (маркер tests/ci/sync_skills.py)
    наследует исключение канонического источника: ссылка копии на другой
    документ не ловится, когда канон в списке; ссылка на руководство
    проверяется и в копии (наследование — тот же режим guideline_only,
    что и у канона); без маркера или с каноном вне списка копия
    ловится целиком."""
    marker = ("<!-- generated from skills/superpowers/x/SKILL.md "
              "by tests/ci/sync_skills.py; do not edit -->")
    _write(tmp_path, ".agents/skills/x/SKILL.md",
           "---", "name: x", "---", "", marker, "",
           "другой build.md §6.4.")
    _write(tmp_path, ".agents/skills/g/SKILL.md",
           "---", "name: g", "---", "", marker, "",
           "новая AGENTS.md §8.")
    _write(tmp_path, ".opencode/skills/y/SKILL.md",
           "---", "name: y", "---", "",
           "другой build.md §6.4.")
    _write(tmp_path, ".agents/skills/z/SKILL.md",
           "---", "name: z", "---", "",
           "<!-- generated from docs/plain.md "
           "by tests/ci/sync_skills.py; do not edit -->",
           "", "другой build.md §6.4.")
    monkeypatch.setattr(sa, "EXCLUDE_SECTION_REF",
                        frozenset({"skills/superpowers/x/SKILL.md"}))
    monkeypatch.setattr(sa, "GENERATED_SECTION_REF", frozenset())
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    out = capsys.readouterr().out
    # канон в списке: ссылка копии на другой документ не ловится
    assert ".agents/skills/x/SKILL.md" not in out
    # ссылка на руководство проверяется и в копии
    assert ".agents/skills/g/SKILL.md:7: E_SECTION_REF:" in out
    # без маркера и с каноном вне списка — ловится
    assert ".opencode/skills/y/SKILL.md:5: E_SECTION_REF:" in out
    assert ".agents/skills/z/SKILL.md:7: E_SECTION_REF:" in out


def test_section_ref_separators(tmp_path, capsys):
    """Между документом и знаком допускаются тире (дефис, эн- и эм-даш)
    и двоеточие; голый знак без документа по-прежнему не ссылка."""
    docs = tmp_path / "docs"
    _write(docs, "r.md",
           "дефис AGENTS.md - §8.7.",
           "эн-даш AGENTS.md – §10.5.",
           "эм-даш AGENTS.md — §8.7.",
           "двоеточие AGENTS.md: §15.",
           "без знака AGENTS.md - 8.7.",
           "обращённый §8.7 of AGENTS.md.")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    flagged = [l for l in capsys.readouterr().out.splitlines()
               if ": E_SECTION_REF:" in l]
    assert [l.split(":")[1] for l in flagged] == ["1", "2", "3", "4"]


def test_md_code_blocks_skipped(tmp_path, capsys):
    """Тег в блоке кода документа — не якорь: HTML-комментарий внутри
    ограждённого блока (backticks и tildes) и строка с отступом от четырёх
    пробелов или за табуляцией пропускаются; длинная ограда держит вложенный
    блок со своей оградой; ограда с отступом в четыре пробела не
    открывается."""
    fence = "`" * 3
    tilde = "~" * 3
    outer = "`" * 5
    _write(tmp_path, "a.md",
           fence + "c",
           "/* " + _MARK + " in-fence */",
           "<!-- " + _MARK + " md-in-fence -->",
           "int a;",
           fence,
           tilde,
           "<!-- " + _MARK + " md-in-tilde-fence -->",
           tilde,
           "    <!-- " + _MARK + " indented -->",
           "\t<!-- " + _MARK + " tab-indented -->",
           "int b;",
           outer,
           fence,
           "<!-- " + _MARK + " md-in-nested -->",
           fence,
           outer,
           "<!-- " + _MARK + " md-after-outer -->",
           "int c;")
    anchors, errors = sa.scan_documents([str(tmp_path)], str(tmp_path))
    assert _slugs(anchors) == ["md-after-outer"] and errors == []
    indented = tmp_path / "b.md"
    _write(indented.parent, "b.md",
           "    " + fence,
           "<!-- " + _MARK + " md-not-a-fence -->",
           fence,
           "x")
    anchors, errors = sa.scan_documents([str(tmp_path)], str(tmp_path))
    assert sorted(_slugs(anchors)) == ["md-after-outer", "md-not-a-fence"]
    assert errors == []


def test_md_ref_spans_are_not_tags(tmp_path):
    """Код-спан ссылки в строке документа — не кандидат в теги, как в
    других семействах: комментарий с ссылкой формы не ломает."""
    _write(tmp_path, "a.md",
           "<!-- TODO: перечитать `" + _MARK + "x` перед правкой -->",
           "place")
    anchors, errors = sa.scan_documents([str(tmp_path)], str(tmp_path))
    assert anchors == [] and errors == []


def test_exclude_reaches_document_walk(tmp_path, capsys):
    """`--exclude` действует на обход тегов документов: битый тег под
    исключённым путём ошибки не порождает, вне его — порождает."""
    root = tmp_path / "repo"
    _write(root, "scratch/w.md", "<!-- " + _MARK + " Bad_Slug -->", "x")
    rc = sa.main(["--root", str(root), "--no-out", "--quiet",
                  "--exclude", "scratch"])
    assert rc == 0
    rc = sa.main(["--root", str(root), "--no-out", "--quiet"])
    assert rc == 1
    assert "scratch/w.md:1: E_SLUG:" in capsys.readouterr().out


@pytest.mark.git_walk
def test_tracked_files_git_failure_reports(tmp_path, capsys, monkeypatch):
    """Ошибка git (не «вне репозитория») — одна строка на stderr и обход
    без фильтра; отказ вне репозитория — молча."""
    import subprocess

    def failing(*args, **kwargs):
        raise subprocess.CalledProcessError(128, "git", stderr=
                                            "fatal: что-то иное".encode())

    monkeypatch.setattr(sa.subprocess, "run", failing)
    assert sa._tracked_files(str(tmp_path)) is None
    err = capsys.readouterr().err
    assert "обход без фильтра" in err and "git ls-files" in err

    def not_a_repo(*args, **kwargs):
        raise subprocess.CalledProcessError(128, "git",
                                            stderr=b"fatal: not a git "
                                            b"repository")

    monkeypatch.setattr(sa.subprocess, "run", not_a_repo)
    assert sa._tracked_files(str(tmp_path)) is None
    assert capsys.readouterr().err == ""

    def missing(*args, **kwargs):
        raise FileNotFoundError("git")

    monkeypatch.setattr(sa.subprocess, "run", missing)
    assert sa._tracked_files(str(tmp_path)) is None
    assert capsys.readouterr().err == ""

    def timing_out(*args, **kwargs):
        raise subprocess.TimeoutExpired("git", sa.GIT_LS_FILES_TIMEOUT)

    monkeypatch.setattr(sa.subprocess, "run", timing_out)
    assert sa._tracked_files(str(tmp_path)) is None
    assert str(sa.GIT_LS_FILES_TIMEOUT) in capsys.readouterr().err

    def real_call(*args, **kwargs):
        fake = subprocess.CompletedProcess(args[0], 0, stdout=b"", stderr=b"")
        captured["env"] = kwargs["env"]
        captured["timeout"] = kwargs["timeout"]
        return fake

    captured = {}
    monkeypatch.setattr(sa.subprocess, "run", real_call)
    assert sa._tracked_files(str(tmp_path)) == set()
    assert captured["env"]["LC_ALL"] == "C"
    assert captured["timeout"] == sa.GIT_LS_FILES_TIMEOUT


def test_section_ref_leading_and_markup_forms(tmp_path, capsys):
    """Ещё три формы мимо прежней грамматики: путь с ведущим `./`, точка с
    запятой между документом и знаком, выделение имени (`**`, `*`, `_`);
    голый знак и документ без знака — не ссылки."""
    docs = tmp_path / "docs"
    _write(docs, "r.md",
           "относительный ./AGENTS.md §8.",
           "точка-запятая AGENTS.md; §8.",
           "выделение **AGENTS.md** §8.",
           "курсив _AGENTS.md_ §15.",
           "без знака ./AGENTS.md и AGENTS.md **AGENTS.md**.",
           "голый (§8.7) знак.")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    flagged = [l for l in capsys.readouterr().out.splitlines()
               if ": E_SECTION_REF:" in l]
    assert [l.split(":")[1] for l in flagged] == ["1", "2", "3", "4"]


def test_md_blockquote_tag_is_a_form_error(tmp_path):
    """Тег в блоке-цитате (`> <!-- @anchor: slug -->`) — E_FORM, не
    молчаливый пропуск; пример формы в код-спане остаётся законным, и
    строка текста со знаком без HTML-комментария — тоже."""
    _write(tmp_path, "a.md",
           "> <!-- " + _MARK + " quoted -->",
           "place",
           "пример формы в кавычках: `" + "<!-- " + _MARK + " x -->" + "`.",
           "упоминание: " + _MARK + " y.")
    anchors, errors = sa.scan_documents([str(tmp_path)], str(tmp_path))
    assert anchors == []
    assert [(e["file"], e["line"], e["code"]) for e in errors] == \
        [("a.md", 1, "E_FORM")]


def test_md_fence_deep_indent_does_not_close(tmp_path):
    """Ограда с отступом в четыре пробела закрывающей не считается
    (CommonMark): блок продолжается, тег внутри него — не якорь; закрывает
    блок ограда с отступом до трёх пробелов."""
    fence = "`" * 3
    _write(tmp_path, "a.md",
           fence,
           "    " + fence,
           "<!-- " + _MARK + " md-deep-open -->",
           fence,
           "<!-- " + _MARK + " md-after-deep -->",
           "place")
    anchors, errors = sa.scan_documents([str(tmp_path)], str(tmp_path))
    assert _slugs(anchors) == ["md-after-deep"] and errors == []


def test_md_fence_backtick_info_opens_nothing(tmp_path):
    """Backtick в info-строке backtick-ограды — ограда не открывается
    (CommonMark): следующая строка-тег собирается; tilde-ограде backtick
    в info не мешает — она открывается, и тег внутри неё не якорь."""
    fence = "`" * 3
    tilde = "~" * 3
    _write(tmp_path, "a.md",
           fence + "text `пример`",
           "<!-- " + _MARK + " md-info-bt -->",
           "place",
           tilde + "text `пример`",
           "<!-- " + _MARK + " md-in-tilde -->",
           tilde,
           "<!-- " + _MARK + " md-after-tilde -->",
           "place2")
    anchors, errors = sa.scan_documents([str(tmp_path)], str(tmp_path))
    assert sorted(_slugs(anchors)) == ["md-after-tilde", "md-info-bt"]
    assert errors == []


def test_md_fence_in_blockquote_is_code(tmp_path):
    """Ограда внутри блок-цитаты — код: тег-форма в ней не тег и не E_FORM;
    тег после блока цитаты собирается."""
    fence = "`" * 3
    _write(tmp_path, "a.md",
           "> текст цитаты",
           "> " + fence,
           "> <!-- " + _MARK + " md-quoted-fence -->",
           "> " + fence,
           "<!-- " + _MARK + " md-after-quote -->",
           "place")
    anchors, errors = sa.scan_documents([str(tmp_path)], str(tmp_path))
    assert _slugs(anchors) == ["md-after-quote"] and errors == []


def test_md_fence_tab_after_spaces_opens_nothing(tmp_path):
    """Табуляция в отступе открывающей ограды — код (табуляция считается
    четырьмя, после одного-трёх пробелов тоже): ограда не открывается,
    тег за такой строкой собирается."""
    fence = "`" * 3
    _write(tmp_path, "a.md",
           "   \t" + fence,
           "<!-- " + _MARK + " md-tab-open -->",
           "place")
    anchors, errors = sa.scan_documents([str(tmp_path)], str(tmp_path))
    assert _slugs(anchors) == ["md-tab-open"] and errors == []


def test_md_quoted_fence_ends_with_the_quote(tmp_path):
    """Ограда принадлежит своей цитате: незакрытая ограда в цитате кончается
    вместе с цитатой — тег после цитаты собирается, тег внутри блока — нет."""
    fence = "`" * 3
    _write(tmp_path, "a.md",
           "> " + fence + "text",
           "> <!-- " + _MARK + " md-in-quoted -->",
           "",
           "<!-- " + _MARK + " md-after-quote -->",
           "place")
    anchors, errors = sa.scan_documents([str(tmp_path)], str(tmp_path))
    assert _slugs(anchors) == ["md-after-quote"] and errors == []


def test_md_quoted_line_inside_top_level_fence_is_content(tmp_path):
    """В ограде верхнего уровня строка-цитата — содержимое, что бы она ни
    начинала: закрывающей не считается, тег-форма в блоке не якорь; тег
    после блока собирается."""
    fence = "`" * 3
    _write(tmp_path, "a.md",
           fence + "text",
           "> " + fence,
           "<!-- " + _MARK + " md-in-block -->",
           fence,
           "<!-- " + _MARK + " md-after-block -->",
           "place")
    anchors, errors = sa.scan_documents([str(tmp_path)], str(tmp_path))
    assert _slugs(anchors) == ["md-after-block"] and errors == []


def test_md_fence_opens_on_a_list_item_line(tmp_path):
    """Ограда открывается и на строке элемента списка ("- ```"): тег внутри
    блока не якорь, закрывающая на отступе содержимого элемента кончает
    блок, тег после блока собирается."""
    fence = "`" * 3
    _write(tmp_path, "a.md",
           "- " + fence + "text",
           "  <!-- " + _MARK + " md-in-list -->",
           "  " + fence,
           "<!-- " + _MARK + " md-after-list -->",
           "place")
    anchors, errors = sa.scan_documents([str(tmp_path)], str(tmp_path))
    assert _slugs(anchors) == ["md-after-list"] and errors == []


def test_md_list_fence_closes_at_content_indent(tmp_path):
    """Ограда элемента списка закрывается оградой с отступом содержимого
    элемента: `  - ```text` закрыт строкой с отступом в четыре; тег внутри
    блока не якорь, тег после блока собирается."""
    fence = "`" * 3
    _write(tmp_path, "a.md",
           "  - " + fence + "text",
           "    <!-- " + _MARK + " md-in-item -->",
           "    " + fence,
           "<!-- " + _MARK + " md-after-item -->",
           "place")
    anchors, errors = sa.scan_documents([str(tmp_path)], str(tmp_path))
    assert _slugs(anchors) == ["md-after-item"] and errors == []


def test_md_fence_quote_depth_is_the_container(tmp_path):
    """Контейнер ограды — глубина цепочки, не её длина: открывшая с лишним
    пробелом (` > ````) не кончается на равной глубине (а); более глубокая
    цепочка — содержимое и закрывающей не считается (б)."""
    fence = "`" * 3
    _write(tmp_path, "a.md",
           " > " + fence + "text",
           "> <!-- " + _MARK + " md-equal -->",
           "> " + fence,
           "<!-- " + _MARK + " md-after-equal -->",
           "place")
    anchors, errors = sa.scan_documents([str(tmp_path)], str(tmp_path))
    assert _slugs(anchors) == ["md-after-equal"] and errors == []
    _write(tmp_path, "b.md",
           "> " + fence + "text",
           ">> " + fence,
           "> <!-- " + _MARK + " md-equal -->",
           "> " + fence,
           "<!-- " + _MARK + " md-after-deep -->",
           "place")
    anchors, errors = sa.scan_documents([str(tmp_path / "b.md")], str(tmp_path))
    assert _slugs(anchors) == ["md-after-deep"] and errors == []


def test_md_indented_quote_line_is_code(tmp_path):
    """Строка `>` с отступом в четыре пробела — код, не цитата: тег-форма
    на такой строке не якорь и не ошибка, тег после неё собирается."""
    _write(tmp_path, "a.md",
           "    > <!-- " + _MARK + " md-on-quote -->",
           "<!-- " + _MARK + " md-after-code-quote -->",
           "place")
    anchors, errors = sa.scan_documents([str(tmp_path)], str(tmp_path))
    assert _slugs(anchors) == ["md-after-code-quote"] and errors == []


def test_md_fence_opens_on_an_ordered_item_line(tmp_path):
    """Ограда открывается и за маркером упорядоченного элемента списка
    ("1. ```"): тег внутри блока не якорь, закрывающая на отступе
    содержимого элемента кончает блок, тег после блока собирается."""
    fence = "`" * 3
    _write(tmp_path, "a.md",
           "1. " + fence + "text",
           "   <!-- " + _MARK + " md-in-ordered -->",
           "   " + fence,
           "<!-- " + _MARK + " md-after-ordered -->",
           "place")
    anchors, errors = sa.scan_documents([str(tmp_path)], str(tmp_path))
    assert _slugs(anchors) == ["md-after-ordered"] and errors == []


def test_md_list_fence_ends_with_its_item(tmp_path):
    """Ограда элемента списка кончается там, где кончается элемент: строка
    с отступом меньше содержимого элемента снимает ограду — тег после неё
    собирается, тег внутри блока — нет."""
    fence = "`" * 3
    _write(tmp_path, "a.md",
           "- " + fence + "text",
           "    код внутри блока",
           "хвост элемента, вне блока",
           "<!-- " + _MARK + " md-after-item-end -->",
           "place")
    anchors, errors = sa.scan_documents([str(tmp_path)], str(tmp_path))
    assert _slugs(anchors) == ["md-after-item-end"] and errors == []


def test_md_nested_quote_two_spaces(tmp_path):
    """Вложенная цитата с двумя пробелами между маркерами (`>  > ````)
    открывается на глубине 2: тег-форма на следующей цитируемой строке —
    содержимое, не ошибка; тег после блока собирается."""
    fence = "`" * 3
    _write(tmp_path, "a.md",
           ">  > " + fence + "text",
           "  >  > <!-- " + _MARK + " md-nested2 -->",
           "  >  > " + fence,
           "<!-- " + _MARK + " md-after-nested2 -->",
           "place")
    anchors, errors = sa.scan_documents([str(tmp_path)], str(tmp_path))
    assert _slugs(anchors) == ["md-after-nested2"] and errors == []


def test_md_list_fence_blank_then_content(tmp_path):
    """Пустая строка внутри ограждённого блока элемента не кончает блок:
    содержимое после неё на отступе элемента остаётся в блоке, настоящая
    закрывающая ограда закрывает, тег после блока собирается."""
    fence = "`" * 3
    _write(tmp_path, "a.md",
           "- " + fence + "text",
           "  <!-- " + _MARK + " md-in-item -->",
           "",
           "  int a;",
           "  " + fence,
           "<!-- " + _MARK + " md-after-item -->",
           "place")
    anchors, errors = sa.scan_documents([str(tmp_path)], str(tmp_path))
    assert _slugs(anchors) == ["md-after-item"] and errors == []


def test_md_tag_form_on_the_dedent_line(tmp_path):
    """Строка, выскальзывающая из элемента списка, судится заново: тег-форма
    на ней — настоящий якорь (на неисправленном сканере она проглатывалась
    оградой)."""
    fence = "`" * 3
    _write(tmp_path, "a.md",
           "- " + fence + "text",
           "  int a;",
           "<!-- " + _MARK + " md-on-dedent -->",
           "place")
    anchors, errors = sa.scan_documents([str(tmp_path)], str(tmp_path))
    assert _slugs(anchors) == ["md-on-dedent"] and errors == []


def test_md_item_fence_inside_quote_is_code(tmp_path):
    """Ограда за маркером элемента внутри цитаты ("> - ```") принадлежит
    элементу: строка содержимого элемента с отступом за маркером цитаты —
    тело блока, тег-форма в ней не тег и не E_FORM; конец цитаты кончает
    блок, тег после него собирается."""
    fence = "`" * 3
    _write(tmp_path, "a.md",
           "> - " + fence + "text",
           ">   <!-- " + _MARK + " md-in-quoted-item -->",
           "text",
           "<!-- " + _MARK + " md-after-quote-item -->",
           "place")
    anchors, errors = sa.scan_documents([str(tmp_path)], str(tmp_path))
    assert _slugs(anchors) == ["md-after-quote-item"] and errors == []


def test_md_quote_behind_item_marker_is_code(tmp_path):
    """Цитата за маркером элемента ("- > ```") — контейнер ограды: тег-форма
    на цитируемой строке — тело блока, не тег и не E_FORM; строка вне
    цитаты кончает блок, тег после него собирается."""
    fence = "`" * 3
    _write(tmp_path, "a.md",
           "- > " + fence + "text",
           "  > код",
           "  > <!-- " + _MARK + " md-in-item-quote -->",
           "text",
           "<!-- " + _MARK + " md-after-item-quote -->",
           "place")
    anchors, errors = sa.scan_documents([str(tmp_path)], str(tmp_path))
    assert _slugs(anchors) == ["md-after-item-quote"] and errors == []


def test_md_content_indent_fence_ends_with_item(tmp_path):
    """Ограда на отступе содержимого элемента, без маркера на своей строке,
    кончается там, где кончается элемент: тег за элементом — настоящий
    якорь; пустая строка и ленивая строка-продолжение абзаца перед
    открывающей элемент не кончают."""
    fence = "`" * 3
    _write(tmp_path, "a.md",
           "- item text",
           "  " + fence + "text",
           "  код внутри блока",
           "после элемента",
           "<!-- " + _MARK + " md-after-indent-fence -->",
           "place")
    anchors, errors = sa.scan_documents([str(tmp_path)], str(tmp_path))
    assert _slugs(anchors) == ["md-after-indent-fence"] and errors == []
    _write(tmp_path, "b.md",
           "- item text",
           "",
           "  " + fence + "text",
           "  код внутри блока",
           "после элемента",
           "<!-- " + _MARK + " md-after-blank -->",
           "place")
    anchors, errors = sa.scan_documents([str(tmp_path / "b.md")], str(tmp_path))
    assert _slugs(anchors) == ["md-after-blank"] and errors == []
    _write(tmp_path, "c.md",
           "- item text",
           "ленивая строка абзаца",
           "  " + fence + "text",
           "  код внутри блока",
           "после элемента",
           "<!-- " + _MARK + " md-after-lazy -->",
           "place")
    anchors, errors = sa.scan_documents([str(tmp_path / "c.md")], str(tmp_path))
    assert _slugs(anchors) == ["md-after-lazy"] and errors == []


def test_md_item_fence_dedent_quote_form_is_flagged(tmp_path):
    """Строка-цитата за концом элемента с оградой судится заново: тег-форма
    на ней — E_FORM (ограда кончилась вместе с элементом и не глотает
    её)."""
    fence = "`" * 3
    _write(tmp_path, "a.md",
           "- item text",
           "  " + fence + "text",
           "  код внутри блока",
           "после элемента",
           "> <!-- " + _MARK + " md-quote-behind-item -->",
           "place")
    anchors, errors = sa.scan_documents([str(tmp_path)], str(tmp_path))
    assert anchors == [] and \
        [(e["line"], e["code"]) for e in errors] == [(5, "E_FORM")]


def test_md_item_fence_quote_form_ends_fence(tmp_path):
    """Строка-цитата, начинающаяся раньше содержимого элемента с оградой
    ("- ```", затем "> ..."), кончает элемент и ограду: тег-форма на ней —
    E_FORM, как на той же строке без ограды."""
    fence = "`" * 3
    _write(tmp_path, "a.md",
           "- " + fence + "text",
           "> <!-- " + _MARK + " md-quote-form -->")
    anchors, errors = sa.scan_documents([str(tmp_path)], str(tmp_path))
    assert anchors == [] and \
        [(e["line"], e["code"]) for e in errors] == [(2, "E_FORM")]


def test_md_item_fence_dedent_opens_own_fence(tmp_path):
    """Строка, кончающая ограду элемента своим отступом, судится заново и
    открывает ограду сама: тег за ней — тело нового блока, не якорь и не
    ошибка — ни без строки после тега, ни с ней, ни в цитате."""
    fence = "`" * 3
    _write(tmp_path, "a.md",
           "- " + fence + "text",
           fence,
           "<!-- " + _MARK + " md-in-new-fence -->")
    anchors, errors = sa.scan_documents([str(tmp_path)], str(tmp_path))
    assert anchors == [] and errors == []
    _write(tmp_path, "b.md",
           "- " + fence + "text",
           fence,
           "<!-- " + _MARK + " md-in-new-fence -->",
           "place")
    anchors, errors = sa.scan_documents([str(tmp_path / "b.md")], str(tmp_path))
    assert anchors == [] and errors == []
    _write(tmp_path, "c.md",
           "- " + fence + "text",
           fence,
           "> <!-- " + _MARK + " md-in-new-fence -->",
           "place")
    anchors, errors = sa.scan_documents([str(tmp_path / "c.md")], str(tmp_path))
    assert anchors == [] and errors == []


def test_md_tag_indented_inside_item(tmp_path):
    """Тег с отступом в четыре колонки внутри элемента списка — якорь:
    относительно содержимого элемента это две колонки, не код (CommonMark
    считает отступ элемента); то же во вложенном элементе и за маркером
    из двух цифр, где четыре колонки — содержимое элемента."""
    _write(tmp_path, "a.md",
           "- item",
           "",
           "    <!-- " + _MARK + " md-in-item -->",
           "    place")
    anchors, errors = sa.scan_documents([str(tmp_path)], str(tmp_path))
    assert _slugs(anchors) == ["md-in-item"] and errors == []
    _write(tmp_path, "b.md",
           "- parent",
           "  - child",
           "",
           "    <!-- " + _MARK + " md-in-nested -->",
           "    place")
    anchors, errors = sa.scan_documents([str(tmp_path / "b.md")], str(tmp_path))
    assert _slugs(anchors) == ["md-in-nested"] and errors == []
    _write(tmp_path, "c.md",
           "10. item",
           "",
           "    <!-- " + _MARK + " md-in-ordered-item -->",
           "    place")
    anchors, errors = sa.scan_documents([str(tmp_path / "c.md")], str(tmp_path))
    assert _slugs(anchors) == ["md-in-ordered-item"] and errors == []


def test_md_item_fence_quote_indent_liveness(tmp_path):
    """Живость ограды за элементом внутри цитаты считается от opener'а:
    строка-цитата с отступом перед маркером ("  > x") начинается раньше
    содержимого элемента — ограда кончена, тег-форма за ней — E_FORM."""
    fence = "`" * 3
    _write(tmp_path, "a.md",
           "> - " + fence + "text",
           "  > x",
           ">   <!-- " + _MARK + " md-quote-indent-live -->")
    anchors, errors = sa.scan_documents([str(tmp_path)], str(tmp_path))
    assert anchors == [] and \
        [(e["line"], e["code"]) for e in errors] == [(3, "E_FORM")]


def test_md_blank_lines_keep_the_item(tmp_path):
    """Пустая строка не кончает элемент списка никогда (CommonMark): после
    двух пустых строк ограда на отступе содержимого открывается внутри
    элемента и кончается вместе с ним, тег за элементом — якорь; тег на
    отступе содержимого после пустых строк тоже собирается."""
    fence = "`" * 3
    _write(tmp_path, "a.md",
           "- item text",
           "",
           "",
           "  " + fence + "text",
           "  код внутри блока",
           "после элемента",
           "<!-- " + _MARK + " md-after-blanks -->",
           "place")
    anchors, errors = sa.scan_documents([str(tmp_path)], str(tmp_path))
    assert _slugs(anchors) == ["md-after-blanks"] and errors == []
    _write(tmp_path, "b.md",
           "- item",
           "",
           "",
           "    <!-- " + _MARK + " md-in-item-after-blanks -->",
           "    place")
    anchors, errors = sa.scan_documents([str(tmp_path / "b.md")], str(tmp_path))
    assert _slugs(anchors) == ["md-in-item-after-blanks"] and errors == []


def test_section_ref_fenced_form_is_flagged(tmp_path, capsys):
    """Запрет видит и ограждённый блок кода: пример запрещённой формы
    внутри блока — та же ошибка E_SECTION_REF (механизма исключения нет,
    см. докстринг правила)."""
    docs = tmp_path / "docs"
    fence = "`" * 3
    _write(docs, "r.md",
           fence + "text",
           "правило (AGENTS.md §8.7).",
           fence)
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    assert "docs/r.md:2: E_SECTION_REF:" in capsys.readouterr().out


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
    вне набора (skills/, docs/other) — не проверяется; skynet/** в наборе
    с этим изменением — проверяется, как и подкаталог docs/engineering."""
    _write(tmp_path, "docs/other/x.md", "[вне набора](missing.md)")
    _write(tmp_path, "skills/x.md", "[вне набора](missing.md)")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 0
    _write(tmp_path, "skynet/x.md", "[в наборе](missing.md)")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    flagged = [l for l in capsys.readouterr().out.splitlines()
               if "E_LINK_DEAD" in l]
    assert len(flagged) == 1
    assert flagged[0].startswith("skynet/x.md:1:")
    _write(tmp_path, "docs/engineering/sub/x.md", "[подкаталог](missing.md)")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    flagged = [l for l in capsys.readouterr().out.splitlines()
               if "E_LINK_DEAD" in l]
    assert len(flagged) == 2
    assert flagged[0].startswith("docs/engineering/sub/x.md:1:")
    assert flagged[1].startswith("skynet/x.md:1:")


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


def test_relative_links_angle_target_with_space(tmp_path, capsys):
    """Угловая форма цели допускает пробелы (CommonMark): такая ссылка
    проверяется — живая резолвится, мёртвая ловится."""
    _write(tmp_path, "docs/engineering/x.md",
           "живая [файл](<../my file.md>).",
           "мёртвая [нет](<no-such file.md>).")
    _write(tmp_path, "docs/my file.md", "с пробелом")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    flagged = [l for l in capsys.readouterr().out.splitlines()
               if "E_LINK_DEAD" in l]
    assert len(flagged) == 1
    assert flagged[0].startswith("docs/engineering/x.md:2:")
    assert "no-such file.md" in flagged[0]


def test_relative_link_to_root(tmp_path, capsys):
    """Ссылка на корень репозитория (../.. из документа второго уровня) —
    цель внутри репозитория, проверяется и резолвится."""
    _write(tmp_path, "docs/engineering/x.md", "[корень](../..)")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 0
    summary = json.loads(_summary_line(capsys.readouterr().out))
    assert summary["relative_links"] == 1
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


def test_relative_links_indented_fence_is_literal(tmp_path, capsys):
    """Строка ограды с отступом от четырёх пробелов или с табуляцией
    ограждения не открывает и не закрывает (CommonMark: это код, признак
    тот же, что у _scan_md), и её ран — литерал: ссылка на следующей
    строке проверяется и мёртвая отчётится; внутри открытого ограждения
    такая строка закрывающей не считается — ссылка до закрытия скрыта,
    после закрытия ловится."""
    _write(tmp_path, "README.md",
           "абзац.",
           "    ```",
           "мёртвая [нет](no-such.md).",
           "\t```python",
           "тоже литерал — [нет](no-such-2.md) после кода-отступа.",
           "```",
           "    ``` не закрывает",
           "[нет](no-such-inside.md).",
           "```",
           "[нет](no-such-after-close.md).")
    _write(tmp_path, "AGENTS.md", "правила")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    flagged = [l for l in capsys.readouterr().out.splitlines()
               if ": E_LINK_DEAD:" in l]
    assert [l.split(":")[1] for l in flagged] == ["3", "5", "10"]


def test_relative_links_span_blank_and_comment_order(tmp_path, capsys):
    """Пустая строка кончает абзац: незакрытый одиночный бэктик —
    литерал, ссылка на следующей строке проверяется. HTML-комментарий
    ищется до вырезания спанов: бэктик внутри комментария строку не
    режет — ссылка после закрытия комментария ловится, внутри — нет."""
    _write(tmp_path, "README.md",
           "незакрытый: `",
           "",
           "[нет](missing-after-blank.md).",
           "коммент: <!-- код ` и [нет](missing-in-cmt.md) -->",
           "после: [нет](missing-after-cmt.md).")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    flagged = [l for l in capsys.readouterr().out.splitlines()
               if ": E_LINK_DEAD:" in l]
    assert [l.split(":")[1] for l in flagged] == ["3", "5"]


def test_relative_links_fence_in_blockquote(tmp_path, capsys):
    """Ограждение в цитате распознаётся: `> ```` открывает и закрывает,
    ссылка между ними не проверяется; содержимое цитаты вне ограждения
    проверяется как текст."""
    _write(tmp_path, "docs/engineering/x.md",
           "> ````",
           "> [внутри](missing-quote.md)",
           "> ````",
           "живая [файл](../../AGENTS.md).")
    _write(tmp_path, "AGENTS.md", "правила")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 0
    summary = json.loads(_summary_line(capsys.readouterr().out))
    assert summary["relative_links"] == 1
    assert summary["errors"] == 0


def test_relative_links_fence_in_blockquote_deep_indent(tmp_path, capsys):
    """Ограда в цитате с отступом от четырёх пробелов (после маркера
    «> ») — код, ограды не открывает: ссылка на следующей строке
    проверяется и мёртвая отчётится."""
    _write(tmp_path, "README.md",
           ">     ```",
           "[нет](missing-deep-quote.md).")
    _write(tmp_path, "AGENTS.md", "правила")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    flagged = [l for l in capsys.readouterr().out.splitlines()
               if ": E_LINK_DEAD:" in l]
    assert [l.split(":")[1] for l in flagged] == ["2"]


def test_relative_links_quote_line_not_top_closer(tmp_path, capsys):
    """Строка цитаты `> ``` ` внутри ограждения верхнего уровня —
    содержимое: ограду не кончает, ссылка до закрытия скрыта, мёртвая
    после закрытия ловится."""
    _write(tmp_path, "README.md",
           "```",
           "> ```",
           "внутри: [нет](missing-inside-top.md).",
           "```",
           "[нет](missing-after-top.md).")
    _write(tmp_path, "AGENTS.md", "правила")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    flagged = [l for l in capsys.readouterr().out.splitlines()
               if ": E_LINK_DEAD:" in l]
    assert [l.split(":")[1] for l in flagged] == ["5"]


def test_relative_links_quote_fence_ends_with_quote(tmp_path, capsys):
    """Ограждение в цитате кончается с концом цитаты: строка без
    маркера судится заново — ссылка на ней проверяется и мёртвая
    отчётится."""
    _write(tmp_path, "README.md",
           "> ```",
           "> внутри",
           "[нет](missing-after-quote-end.md).")
    _write(tmp_path, "AGENTS.md", "правила")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    flagged = [l for l in capsys.readouterr().out.splitlines()
               if ": E_LINK_DEAD:" in l]
    assert [l.split(":")[1] for l in flagged] == ["3"]


def test_relative_links_query_and_short_scheme(tmp_path, capsys):
    """`?query` цели отсекается — путь проверяется без неё; схема короче
    двух символов схемой не считается (CommonMark). Цель вида `a:имя.md`
    — относительная, но хост судит её по-своему: на POSIX это имя файла
    внутри корня — мёртвая отчётится; на Windows тот же текст — путь с
    дисководом (`a:`), join сбрасывает корень и гарда «цель вне
    репозитория» её пропускает — отчёта нет (та же цель, тот же вердикт
    формы, различие только в разметке пути хостом)."""
    _write(tmp_path, "README.md",
           "живая [файл](AGENTS.md?x=1).",
           "мёртвая [нет](missing.md?x=1).",
           "короткая схема [нет](a:missing.md).")
    _write(tmp_path, "AGENTS.md", "правила")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    flagged = [l for l in capsys.readouterr().out.splitlines()
               if ": E_LINK_DEAD:" in l]
    expected = ["2", "3"] if os.name == "posix" else ["2"]
    assert [l.split(":")[1] for l in flagged] == expected


def test_relative_links_fence_info_backtick(tmp_path, capsys):
    """Backtick-ограда с backtick'ом в info-строке ограды не открывает
    (CommonMark) — ссылка на следующей строке проверяется и мёртвая
    отчётится."""
    _write(tmp_path, "README.md",
           "```a`b",
           "[нет](missing-info.md).")
    _write(tmp_path, "AGENTS.md", "правила")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    flagged = [l for l in capsys.readouterr().out.splitlines()
               if ": E_LINK_DEAD:" in l]
    assert [l.split(":")[1] for l in flagged] == ["2"]


def test_doc_path_extension_set(tmp_path, capsys):
    """Расширение из множества сканера, длинные раньше коротких:
    `.c++` и `.h++` матчатся целиком — усечённое `.c`/`.h` отсечено
    lookahead'ом после расширения; пути резолвятся."""
    _write(tmp_path, "docs/engineering/tool.c++", "реализация")
    _write(tmp_path, "docs/engineering/api.h++", "интерфейс")
    _write(tmp_path, "src/i.c",
           "// see docs/engineering/tool.c++ и docs/engineering/api.h++",
           "int x;")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 0
    summary = json.loads(_summary_line(capsys.readouterr().out))
    assert summary["doc_paths"] == 2


def test_gate_error_output_order(tmp_path, capsys):
    """Порядок вывода: E_LINK_DEAD и E_PATH_DEAD печатаются до
    отложенных E_LINE_REF/E_SECTION_REF — документ с мёртвой ссылкой,
    комментарий src/** с мёртвым путём docs/** и ссылкой «файл:строка»
    называют их в этом порядке."""
    _write(tmp_path, "README.md",
           "место `" + _MARK + "anchor-x` и [нет](missing.md) и file.c:12.")
    _write(tmp_path, "reg.c", "/* " + _MARK + " anchor-x */", "int a;")
    _write(tmp_path, "src/dead.c",
           "// see docs/engineering/gone.md",
           "int z;")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    err_lines = [l for l in capsys.readouterr().out.splitlines()
                 if ": E_" in l]
    codes = [l.split(": ")[1].split(":")[0] for l in err_lines]
    assert codes == ["E_LINK_DEAD", "E_PATH_DEAD", "E_LINE_REF"]


def test_case_exact_ignores_case_insensitive_hit(tmp_path, monkeypatch):
    """Имя цели сверяется с фактическим с точностью до байта, каждый
    компонент ниже корня: цель или промежуточный каталог в другом регистре
    (exists() отвечает на нечувствительной к регистру ФС) не считаются
    существующими — listdir каталога-родителя возвращает реальные имена;
    точное имя — да; компонент мимо listing'а — нет; нечитаемый каталог —
    сверить нельзя, существование уже установлено exists() — да."""
    _write(tmp_path, "docs/engineering/Alive.md", "документ")
    root = str(tmp_path)
    listings = {}
    assert sa._case_exact(
        os.path.join(root, "docs", "engineering", "Alive.md"),
        listings, root) is True
    assert sa._case_exact(
        os.path.join(root, "docs", "engineering", "alive.md"),
        listings, root) is False
    # промежуточный каталог в другом регистре: проверка одного лишь
    # последнего имени пропустила бы — listdir каталога цели вернул бы
    # реальные имена нечувствительной ФС
    assert sa._case_exact(
        os.path.join(root, "docs", "Engineering", "Alive.md"),
        listings, root) is False
    assert sa._case_exact(
        os.path.join(root, "no-such", "x.md"),
        listings, root) is False

    def unreadable(path):
        raise OSError(13, "permission denied")

    monkeypatch.setattr(sa.os, "listdir", unreadable)
    assert sa._case_exact(
        os.path.join(root, "docs", "Locked", "x.md"), {}, root) is True


def test_case_exact_call_is_load_bearing(tmp_path, capsys, monkeypatch):
    """Вызов _case_exact в обоих гейтах существенен: сверка имён, отвечающая
    «ложь» на СУЩЕСТВУЮЩЕЙ цели, делает оба гейта красными — E_LINK_DEAD
    для ссылки и E_PATH_DEAD для пути в комментарии; удаление вызова
    оставило бы гейт безусловно зелёным на любом регистре."""
    _write(tmp_path, "docs/engineering/alive.md", "документ")
    _write(tmp_path, "docs/engineering/x.md", "[живая](alive.md)")
    _write(tmp_path, "src/a.c", "/* see docs/engineering/alive.md */")
    monkeypatch.setattr(sa, "_case_exact", lambda *args: False)
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    out = capsys.readouterr().out.splitlines()
    dead = [l for l in out if "E_LINK_DEAD" in l]
    path_dead = [l for l in out if "E_PATH_DEAD" in l]
    assert len(dead) == 1 and "docs/engineering/x.md:1:" in dead[0]
    assert len(path_dead) == 1 and "src/a.c:1:" in path_dead[0]


def test_exclude_link_dead_suppresses(tmp_path, capsys, monkeypatch):
    """Пара (файл, цель) из списка исключений не проверяется и не считается
    (relative_links == 0); без списка — E_LINK_DEAD, цель считается
    (relative_links == 1) (список только сокращается)."""
    _write(tmp_path, "docs/engineering/x.md", "[d](missing.md)")
    pair = ("docs/engineering/x.md", "missing.md")
    monkeypatch.setattr(sa, "EXCLUDE_LINK_DEAD", frozenset({pair}))
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 0
    summary = json.loads(_summary_line(capsys.readouterr().out))
    assert summary["relative_links"] == 0
    monkeypatch.setattr(sa, "EXCLUDE_LINK_DEAD", frozenset())
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 1
    out = capsys.readouterr().out
    summary = json.loads(_summary_line(out))
    assert summary["relative_links"] == 1
    assert "E_LINK_DEAD" in out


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


def test_doc_paths_resolved(tmp_path, capsys):
    """Живой путь docs/** и skynet/** в комментарии src/** резолвится;
    doc_paths — число проверенных путей."""
    _write(tmp_path, "docs/engineering/probe-bus.md", "каталог маркеров")
    _write(tmp_path, "skynet/tools/probes.py", "# инструмент")
    _write(tmp_path, "src/a.c",
           "/* see docs/engineering/probe-bus.md */",
           "// skynet/tools/probes.py — инструмент",
           "int x;")
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 0
    summary = json.loads(_summary_line(capsys.readouterr().out))
    assert summary["doc_paths"] == 2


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


def test_doc_path_guards(tmp_path, capsys):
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
    rc = sa.main(["--root", str(tmp_path), "--no-out", "--quiet",
                  "--check", str(tmp_path)])
    assert rc == 0
    summary = json.loads(_summary_line(capsys.readouterr().out))
    assert summary["doc_paths"] == 0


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


def _wall_budget(seconds):
    """Настенный бюджет замера масштабируется тем же фактором, что и
    CTest TIMEOUT (tests/AGENTS.md, "Test timeouts"):
    MDBX_TEST_TIMEOUT_SCALE из окружения, экспортируемого регистрацией
    mcp_pytest, — матрица ci-mcp (Darwin/Windows, Debug, переопределение)
    не ловит ложный провал медленной машины на несмасштабированном
    бюджете. ×42-ножка схемы (memcheck) бюджетом не берётся: клетки
    ci-mcp под валгриндом не работают, а локальный `make test-memcheck`
    из Python не виден — RUNNING_ON_VALGRIND валгринда это
    скомпилированный клиентский запрос; ×42 ложится только на hard
    TIMEOUT (см. комментарий регистрации mcp_pytest)."""
    try:
        scale = int(os.environ.get("MDBX_TEST_TIMEOUT_SCALE", "1"))
    except ValueError:
        scale = 1
    return seconds * max(scale, 1)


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
    assert time.monotonic() - started < _wall_budget(2.0)
