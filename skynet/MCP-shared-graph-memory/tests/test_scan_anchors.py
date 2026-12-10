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


def test_scan_module_itself_is_clean():
    anchors, errors = sa.scan([MODULE_DIR], [], MODULE_DIR)
    assert anchors == []
    assert errors == []
