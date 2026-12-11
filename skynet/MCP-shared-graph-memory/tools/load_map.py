#!/usr/bin/env python3
"""load_map.py — загрузка codegraph.json в структурный слой Store.

Читает артефакт сканера (tools/artifacts/codegraph.json) и наполняет:
  - symbols:      ключ fq-имени -> JSON символа (функция/тип/макрос);
  - call_edges:   caller -> JSON {kind, resolved, ambiguous, callee} (DUPSORT);
  - call_edges_rev: callee -> caller (обратные рёбра для impact-анализа);
  - groups:       group:{kind}:{name} -> member_key (фаcеты подсистем);
  - regions:      region:{module}:{n} -> JSON (#if-дерево, 1131 регионов);
  - uncovered:    uncovered:{module}:{n} -> JSON (острова смысла вне union-AST).

`--replace` очищает перегенерируемые таблицы перед загрузкой (самоизлечение
дрейфа координат); без него — аддитивное дополнение.
`--skip-regions` пропускает regions/uncovered (только символы+рёбра).

Паттерн исполнения — как tools/build_libmdbx.py: детерминированный прогон,
в конце сверяет счётчики и печатает сводку.
"""

import argparse
import json
import os
import sys
import time

TOOLS_DIR = os.path.dirname(os.path.abspath(__file__))
MODULE_DIR = os.path.dirname(TOOLS_DIR)
sys.path.insert(0, MODULE_DIR)

from mcp import Store  # noqa: E402


def iter_sorted(d):
    return sorted(d.items())


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--map", default=os.path.join(TOOLS_DIR, "artifacts",
                                                  "codegraph.json"))
    ap.add_argument("--db", default=":memory:")
    ap.add_argument("--replace", action="store_true",
                    help="очистить структурные таблицы перед загрузкой")
    ap.add_argument("--layer", default="",
                    help="слой ветки (см. docs/BRANCHES.md): базовый (пусто/"
                         "'0.15') без префикса; feature — с префиксом")
    ap.add_argument("--skip-regions", action="store_true",
                    help="не грузить regions/uncovered")
    ap.add_argument("--project", default=None,
                    help="дополнительно загрузить project-map.json (путь)")
    ap.add_argument("--system-deps", default=None,
                    help="дополнительно загрузить system-deps-<config>.json "
                         "(артефакт scan_system_deps.py)")
    ap.add_argument("--dry-run", action="store_true",
                    help="сверка только: не писать в БД")
    args = ap.parse_args()

    with open(args.map, encoding="utf-8") as f:
        artifact = json.load(f)

    symbols = artifact["symbols"]
    edges = artifact["edges"]
    counts = artifact["counts"]
    regions = artifact.get("regions") or []
    uncovered = artifact.get("uncovered") or []
    print("artifact: %d symbols, %d edges, %d blocks, %d regions, %d uncovered" % (
        len(symbols), len(edges), counts["blocks"], len(regions), len(uncovered)),
        file=sys.stderr)

    if args.dry_run:
        return 0

    db = args.db
    _tmpdir = None
    if db == ":memory:":
        # временная БД: автозачистка каталога (не оставлять мусор в /tmp)
        import tempfile
        _tmpdir = tempfile.TemporaryDirectory()
        db = os.path.join(_tmpdir.name, "map.mdbx")
    try:
        store = Store(db)
        return _run_load(store, args, db, symbols, edges, regions, uncovered)
    finally:
        if _tmpdir is not None:
            _tmpdir.cleanup()


def _run_load(store, args, db, symbols, edges, regions, uncovered) -> int:
    groups = {}
    for key, body in iter_sorted(symbols):
        gkey = "group:subsystem:%s" % body.get("module", "?")
        groups.setdefault(gkey, set()).add(key)

    t0 = time.time()
    loaded = store.cg_load_batch(symbols, edges, groups,
                                  replace=args.replace,
                                  layer=args.layer)
    # ВАЖНО: regions/uncovered и project-map пока НЕ слоистые — при загрузке
    # feature-слоя они очистили бы глобальные (base) таблицы. Режектим их до
    # записи. layer_is_base — через ТОТ ЖЕ effective-слой, что и
    # cg_load_batch (иначе при опущенном --layer, но активной feature-ветке
    # символы лягут в feature, а regions — в base).
    eff = store._effective_layer(args.layer)
    layer_is_base = store.layer_prefix(eff) == ""
    if layer_is_base and not args.skip_regions and (regions or uncovered):
        r = store.cg_load_regions(regions, uncovered, replace=args.replace)
        loaded.update(r)
    elif not layer_is_base and (regions or uncovered):
        print("warning: regions/uncovered пропущены для feature-слоя "
              "(пока не слоистые)", file=sys.stderr)
    dt = time.time() - t0

    n_sym = len(store.cg_symbols(layer=args.layer))
    n_reg = len(store.cg_regions(limit=10**9))
    n_unc = len(store.cg_uncovered(limit=10**9))
    # проверка обратных рёбер: случайное разрешённое ребро
    n_rev = 0
    if edges:
        sample = next(e for e in edges if e.get("resolved"))
        n_rev = len(store.cg_callers_of(sample["callee"], layer=args.layer))
    print("loaded: symbols=%d edges=%d groups=%d regions=%d uncovered=%d in %.1fs" % (
        loaded["symbols"], loaded["edges"], loaded["groups"],
        loaded.get("regions", 0), loaded.get("uncovered", 0), dt))
    print("verify: symbols=%d regions=%d uncovered=%d reverse_sample=%d" % (
        n_sym, n_reg, n_unc, n_rev))
    if args.project:
        if not layer_is_base:
            print("warning: project-map пропущен для feature-слоя "
                  "(пока не слоистый)", file=sys.stderr)
        else:
            with open(args.project, encoding="utf-8") as f:
                pj = json.load(f)
            r = store.project_load(pj.get("files") or {}, pj.get("edges") or [],
                                   replace=args.replace)
            print("project-map: files=%d edges=%d" % (r["files"], r["edges"]))
    if args.system_deps:
        if not layer_is_base:
            print("warning: system-deps пропущены для feature-слоя "
                  "(пока не слоистые)", file=sys.stderr)
        else:
            with open(args.system_deps, encoding="utf-8") as f:
                sd = json.load(f)
            r = store.sys_deps_load(sd.get("headers") or {},
                                    sd.get("uses") or {},
                                    replace=args.replace)
            print("system-deps: headers=%d files=%d refs=%d" % (
                r["headers"], r["files"], r["refs"]))
    store.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
