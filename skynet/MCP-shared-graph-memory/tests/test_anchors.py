"""Тесты реестра явных якорей кода (Explicit Code Anchors)."""

import pytest

from mcp.errors import MemoryError as ME
from tests.conftest import seed_crypto


def _put_def(store, key, file, l0, l1, is_definition=True):
    store.cg_put_symbol(key, {"name": key.split(":", 1)[1], "file": file,
                              "l0": l0, "l1": l1, "is_definition": is_definition})


def test_anchor_batch_get_list(store):
    r = store.anchor_batch([
        {"slug": "wal-sync-barrier", "file": "src/osal.c", "line": 120},
        {"slug": "gc-chunk-split", "file": "src/gc-get.c", "line": 30,
         "symbol": "fn:gc_chunk_split", "context": "split_chunk(p, size);"},
    ], layer="0.15.base")
    assert r == {"anchors": 2, "removed": 0, "skipped": []}
    a = store.anchor_get("wal-sync-barrier", layer="0.15.base")
    assert a["file"] == "src/osal.c"
    assert a["line"] == 120
    assert a["symbol"] == "" and a["context"] == ""
    b = store.anchor_get("gc-chunk-split", layer="0.15.base")
    assert b["symbol"] == "fn:gc_chunk_split"
    assert b["context"] == "split_chunk(p, size);"
    # по возрастанию слага
    assert [x["slug"] for x in store.anchor_list(layer="0.15.base")] == \
        ["gc-chunk-split", "wal-sync-barrier"]
    # фильтры: prefix / file / symbol
    assert [x["slug"] for x in store.anchor_list(prefix="wal",
                                                 layer="0.15.base")] == \
        ["wal-sync-barrier"]
    assert [x["slug"] for x in store.anchor_list(file="src/osal.c",
                                                 layer="0.15.base")] == \
        ["wal-sync-barrier"]
    assert [x["slug"] for x in store.anchor_list(symbol="fn:gc_chunk_split",
                                                 layer="0.15.base")] == \
        ["gc-chunk-split"]
    assert [x["slug"] for x in store.anchor_list(file="src/osal.c",
                                                 symbol="fn:gc_chunk_split",
                                                 layer="0.15.base")] == []
    assert store.anchor_get("no-such-slug", layer="0.15.base") == {}
    # limit обрезает выдачу
    assert len(store.anchor_list(limit=1, layer="0.15.base")) == 1


def test_anchor_batch_replace(store):
    two = {"slug": "keep-two", "file": "src/a.c", "line": 2}
    store.anchor_batch([
        {"slug": "keep-one", "file": "src/a.c", "line": 1},
        two,
    ], layer="0.15.base")
    # повторный пакет без replace: отсутствующий слаг остаётся
    r = store.anchor_batch([{"slug": "keep-one", "file": "src/a.c",
                             "line": 10}], layer="0.15.base")
    assert r == {"anchors": 1, "removed": 0, "skipped": []}
    assert store.anchor_get("keep-two", layer="0.15.base")["line"] == 2
    # replace=True: пакет полон — отсутствующий слаг удаляется, тело переписано
    r = store.anchor_batch([{"slug": "keep-one", "file": "src/a.c",
                             "line": 11}], layer="0.15.base", replace=True)
    assert r["removed"] == 1
    assert store.anchor_get("keep-two", layer="0.15.base") == {}
    assert store.anchor_get("keep-one", layer="0.15.base")["line"] == 11


def test_anchor_batch_enclosing_symbol(store):
    _put_def(store, "fn:outer", "src/a.c", 10, 50)
    _put_def(store, "fn:inner", "src/a.c", 20, 30)
    _put_def(store, "fn:decl", "src/b.c", 5, 5, is_definition=False)
    store.anchor_batch([
        {"slug": "on-25", "file": "src/a.c", "line": 25},
        {"slug": "on-15", "file": "src/a.c", "line": 15},
        {"slug": "on-60", "file": "src/a.c", "line": 60},
        {"slug": "explicit", "file": "src/a.c", "line": 25,
         "symbol": "fn:manual"},
    ], layer="0.15.base")
    # вложенность: из нескольких — наибольший l0
    assert store.anchor_get("on-25", layer="0.15.base")["symbol"] == "fn:inner"
    assert store.anchor_get("on-15", layer="0.15.base")["symbol"] == "fn:outer"
    assert store.anchor_get("on-60", layer="0.15.base")["symbol"] == ""
    # явный symbol в записи не перекрывается
    assert store.anchor_get("explicit", layer="0.15.base")["symbol"] == \
        "fn:manual"
    assert [x["slug"] for x in store.anchor_list(symbol="fn:inner",
                                                 layer="0.15.base")] == \
        ["on-25"]
    # при равных l0 — определение с наименьшим l1
    _put_def(store, "fn:tie-wide", "src/c.c", 5, 50)
    _put_def(store, "fn:tie-narrow", "src/c.c", 5, 10)
    store.anchor_batch([{"slug": "on-tie", "file": "src/c.c", "line": 7}],
                       layer="0.15.base")
    assert store.anchor_get("on-tie", layer="0.15.base")["symbol"] == \
        "fn:tie-narrow"


def test_anchor_batch_skips_invalid(store):
    r = store.anchor_batch([
        {"slug": "", "file": "src/a.c", "line": 1},
        {"slug": "Bad_Slug", "file": "src/a.c", "line": 2},
        {"slug": "no-file", "line": 3},
        {"slug": "bad-line", "file": "src/a.c", "line": True},
        {"slug": "good-one", "file": "src/a.c", "line": 4},
    ], layer="0.15.base")
    assert r["anchors"] == 1
    assert [x["reason"] for x in r["skipped"]] == \
        ["empty-slug", "bad-slug:Bad_Slug", "bad-file", "bad-line"]
    assert store.anchor_get("good-one", layer="0.15.base")["line"] == 4
    assert store.anchor_get("Bad_Slug", layer="0.15.base") == {}


def test_anchor_layer_isolation(store):
    """Якоря feature-слоя изолированы от базового."""
    store.anchor_batch([{"slug": "base-slug", "file": "src/a.c", "line": 1}],
                       layer="0.15.base")
    store.anchor_batch([{"slug": "feat-slug", "file": "src/a.c", "line": 2}],
                       layer="0.15.feat.2")
    assert {x["slug"] for x in store.anchor_list(layer="0.15.base")} == \
        {"base-slug"}
    assert {x["slug"] for x in store.anchor_list(layer="0.15.feat.2")} == \
        {"feat-slug"}
    assert store.anchor_get("feat-slug", layer="0.15.base") == {}
    assert store.anchor_get("base-slug", layer="0.15.feat.2") == {}
    # replace=True в feature-слое не трогает базовый
    r = store.anchor_batch([{"slug": "feat-slug", "file": "src/a.c",
                             "line": 9}], layer="0.15.feat.2", replace=True)
    assert r["removed"] == 0
    assert store.anchor_get("base-slug", layer="0.15.base")["line"] == 1


def test_link_record_to_anchor(store):
    seed_crypto(store)
    store.anchor_batch([{"slug": "wal-sync-barrier", "file": "src/osal.c",
                         "line": 7}])
    assert store.link("bug:crypto:alignment-arm64", "related-to",
                      "anchor:wal-sync-barrier") == {"result": "linked"}
    assert store.link("bug:crypto:alignment-arm64", "related-to",
                      "anchor:wal-sync-barrier") == {"result": "exists"}
    edges = store.graph("bug:crypto:alignment-arm64")["edges"]
    assert any(e["object"] == "anchor:wal-sync-barrier" for e in edges)
    # неизвестный слаг — контрактная ошибка
    with pytest.raises(ME):
        store.link("bug:crypto:alignment-arm64", "related-to",
                   "anchor:no-such-slug")
    # слаг, живущий только в feature-слое, — тоже объект связи: записи общие
    store.anchor_batch([{"slug": "feat-only", "file": "src/a.c", "line": 3}],
                       layer="0.15.feat.2")
    assert store.link("bug:crypto:alignment-arm64", "related-to",
                      "anchor:feat-only") == {"result": "linked"}


def test_unlink_structural_object(store):
    seed_crypto(store)
    store.anchor_batch([{"slug": "wal-sync-barrier", "file": "src/osal.c",
                         "line": 7}])
    store.link("bug:crypto:alignment-arm64", "related-to",
               "anchor:wal-sync-barrier")
    assert store.unlink("bug:crypto:alignment-arm64", "related-to",
                        "anchor:wal-sync-barrier") == {"result": "unlinked"}
    assert store.unlink("bug:crypto:alignment-arm64", "related-to",
                        "anchor:wal-sync-barrier") == {"result": "notfound"}
    edges = store.graph("bug:crypto:alignment-arm64")["edges"]
    assert not any(e["object"] == "anchor:wal-sync-barrier" for e in edges)
    # то же для связи запись → символ карты
    _put_def(store, "fn:x", "src/x.c", 1, 2)
    store.link("bug:crypto:alignment-arm64", "related-to", "fn:x")
    assert store.unlink("bug:crypto:alignment-arm64", "related-to",
                        "fn:x") == {"result": "unlinked"}
    assert store.unlink("bug:crypto:alignment-arm64", "related-to",
                        "fn:x") == {"result": "notfound"}


def test_refresh_stale_keeps_live_anchor_links(store):
    seed_crypto(store)
    store.anchor_batch([
        {"slug": "keep-me", "file": "src/a.c", "line": 1},
        {"slug": "drop-me", "file": "src/a.c", "line": 2},
    ])
    store.link("bug:crypto:alignment-arm64", "related-to", "anchor:keep-me")
    store.link("bug:crypto:alignment-arm64", "related-to", "anchor:drop-me")
    # слаг drop-me исчез при повторной загрузке с replace
    store.anchor_batch([{"slug": "keep-me", "file": "src/a.c", "line": 1}],
                       replace=True)
    store.cg_refresh_stale()
    objs = {e["object"]
            for e in store.graph("bug:crypto:alignment-arm64")["edges"]}
    assert "anchor:keep-me" in objs
    assert "anchor:drop-me" not in objs
