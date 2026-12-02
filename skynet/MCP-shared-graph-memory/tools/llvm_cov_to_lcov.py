#!/usr/bin/env python3
"""llvm_cov_to_lcov.py — конвертация llvm-cov export (JSON) в lcov tracefile.

Вход: вывод `llvm-cov export -format=text` (JSON: data[].files[].segments,
сегменты [line, col, count, hasCount, isRegionEntry, isGapRegion]).
Выход: lcov tracefile (SF/DA/LF/LH/end_of_record) — совместимый с
tools/lcov_to_coverage.py, tests/ci/lcov_to_cobertura.py и gcov-пайплайном
shared-graph-memory.

Построчные счётчики повторяют алгоритм llvm-cov export -format=lcov
(LineCoverageStats/LineCoverageIterator, llvm/lib/ProfileData/Coverage/
CoverageMapping.cpp): строка мапится, если на ней стартует не-gap регион
со счётчиком (hasCount+isRegionEntry) или её накрывает предыдущий сегмент
со счётчиком; счётчик строки — max(накрывающий сегмент, стартующие на
строке регионы). В tracefile попадает каждая инструментированная строка,
включая DA:<line>,0 — lcov перечисляет все инструментированные строки,
а не только исполненные.

Несколько бинарников сливаются самим llvm-cov: `llvm-cov export bin1
-object bin2 ...` даёт union-маппинг с единственной записью на файл и
глобальными счётчиками функций — конвертеру остаётся один JSON.

Usage:
  python3 tools/llvm_cov_to_lcov.py --json llvm.json --root <repo> \
      [--include src/]
"""

import argparse
import json
import re
import sys


def _has_count(seg):
    return bool(seg[3]) if len(seg) > 3 else True


def _is_entry(seg):
    return bool(seg[4]) if len(seg) > 4 else True


def _is_gap(seg):
    return bool(seg[5]) if len(seg) > 5 else False


def line_counts_from_segments(segments):
    """Построчные счётчики из llvm-cov segments — как в export -format=lcov.

    Возвращает {line: count} для каждой мапленной строки (счётчик 0
    означает «инструментирована, не исполнена»).
    """
    segs = sorted(segments, key=lambda s: (s[0], s[1]))
    if not segs:
        return {}
    counts = {}
    idx = 0
    # Строки до первого сегмента немаплены: начинаем с первой сегментной.
    line = segs[0][0]
    last_line = segs[-1][0]
    wrapped = None  # сегмент предыдущей строки, накрывающий текущую
    while line <= last_line:
        line_segs = []
        while idx < len(segs) and segs[idx][0] == line:
            line_segs.append(segs[idx])
            idx += 1
        # isStartOfRegion в llvm: не-gap сегмент со счётчиком, входящий в регион.
        region_starts = [s for s in line_segs
                         if _has_count(s) and _is_entry(s) and not _is_gap(s)]
        # StartOfSkippedRegion: строка открывается skipped-регионом — не маплена.
        start_of_skipped = bool(line_segs) and not _has_count(line_segs[0]) \
            and _is_entry(line_segs[0])
        wrapped_has_count = wrapped is not None and _has_count(wrapped)
        if not start_of_skipped and (wrapped_has_count or region_starts):
            # WrappedSegment->Count учитывается всегда, затем max со стартами.
            count = wrapped[2] if wrapped is not None else 0
            for s in region_starts:
                count = max(count, s[2])
            counts[line] = count
        if line_segs:
            wrapped = line_segs[-1]
        line += 1
    return counts


def _norm_path(path):
    """Прямые слэши + дисковая форма 'X:/...' к MSYS-виду '/x/...'."""
    path = path.replace("\\\\", "/").replace("\\", "/")
    m = re.match(r"^([A-Za-z]):/(.*)$", path)
    if m:
        path = "/%s/%s" % (m.group(1).lower(), m.group(2))
    return path


def strip_root(filename, root):
    """Срезать префикс repo-root, вернуть git-относительный путь ('/').

    Формы пути сравниваются после нормализации: root приходит из bash
    в MSYS-виде (/d/a/...), а пути в маппинге — в любом из двух видов
    (D:/a/... у нативного компилятора, /d/a/... у вызванного из MSYS).
    """
    norm_root = _norm_path(root).rstrip("/") if root else ""
    path = _norm_path(filename)
    if norm_root and path.startswith(norm_root + "/"):
        path = path[len(norm_root):].lstrip("/")
    return path


def collect_from_doc(doc, root, includes):
    """{git_rel_path: {line: count}} по всем data-записям json."""
    files = {}
    for data in doc.get("data", []):
        for f in data.get("files", []):
            path = strip_root(f.get("filename", ""), root)
            if includes and not any(path.startswith(p) for p in includes):
                continue
            files[path] = line_counts_from_segments(f.get("segments", []))
    return files


def render(files):
    """{path: {line: count}} → строки lcov tracefile (SF/DA/LF/LH)."""
    out = []
    for path in sorted(files):
        lines = files[path]
        if not lines:
            continue
        out.append("SF:%s" % path)
        for ln in sorted(lines):
            out.append("DA:%d,%d" % (ln, lines[ln]))
        out.append("LF:%d" % len(lines))
        out.append("LH:%d" % sum(1 for c in lines.values() if c > 0))
        out.append("end_of_record")
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--json", default="-",
                    help="llvm-cov export JSON ('-' — stdin)")
    ap.add_argument("--root", default="",
                    help="срезать префикс пути (repo root)")
    ap.add_argument("--include", action="append", default=[],
                    help="оставить только пути с этим префиксом (повторяемо)")
    args = ap.parse_args()

    # Windows runners default to a legacy ANSI codepage; llvm-cov JSON is
    # UTF-8 (source paths etc.), so decode explicitly or cp1252 chokes.
    if args.json == "-":
        doc = json.load(sys.stdin)
    else:
        with open(args.json, encoding="utf-8") as fh:
            doc = json.load(fh)
    print("\n".join(render(collect_from_doc(doc, args.root, args.include))))


if __name__ == "__main__":
    main()
