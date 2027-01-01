"""Tests of the size discipline of the core-dump collector
(collect-core-dumps.sh of tests/ci): the per-file bound (MAX_FILE_MB) is
checked before the cumulative bound (MAX_TOTAL_MB), and the total cap keeps
the newest-first prefix. The regression pinned here (found on the Copilot
review of https://github.com/Mithril-mine/libmdbx-devel/pull/1325): the
total check broke the walk at the loop head, before the per-file skip - a
newest core weighing over the total cap (an ASan core can weigh gigabytes)
stopped the collection, and the smaller older dumps the cap could hold were
left unstaged. The files are sparse (truncate), so the bytes never touch
the disk; only the staged ones pass through gzip. Run:
python3 -m pytest tests/ci/test_collect_core_dumps.py -q"""

import os
import subprocess

_here = os.path.dirname(os.path.abspath(__file__))
_script = os.path.join(_here, "collect-core-dumps.sh")

_MB = 1024 * 1024


def _core(path, size_mb, mtime):
    """A sparse core file with the given apparent size and mtime."""
    with open(path, "wb") as fh:
        fh.truncate(size_mb * _MB)
    os.utime(path, (mtime, mtime))


def _collect(dump_dir, stage):
    """The collector's stdout over one dump dir, its exit code asserted."""
    env = {k: v for k, v in os.environ.items() if k != "GITHUB_WORKSPACE"}
    done = subprocess.run([_script, str(stage), str(dump_dir)],
                          capture_output=True, text=True, env=env)
    assert done.returncode == 0, done.stderr
    return done.stdout


def test_oversized_newest_core_does_not_stop_the_walk(tmp_path):
    dump = tmp_path / "cores"
    dump.mkdir()
    stage = tmp_path / "stage"
    _core(dump / "core.3002", 1500, 1_000_000_000)  # newest, over both caps
    _core(dump / "core.3001", 1, 999_999_999)
    _core(dump / "core.3000", 1, 999_999_998)

    out = _collect(dump, stage)

    assert "skipped (over 256MB): %s (1572864000 bytes)" % (dump / "core.3002") \
        in out
    # The walk reached the smaller older dumps the cap could hold
    assert sorted(os.listdir(stage)) == ["00-core.3001.gz", "01-core.3000.gz"]
    assert out.count("staged: ") == 2


def test_total_cap_keeps_the_newest_first_prefix(tmp_path):
    dump = tmp_path / "cores"
    dump.mkdir()
    stage = tmp_path / "stage"
    # Four 250MiB cores fit the 1GiB total (1000MiB); the small oldest one
    # does not (1050MiB) - the walk stops there, the oldest left behind,
    # however much room a yet older file would leave.
    for pid, mtime in ((3006, 1_000_000_005), (3005, 1_000_000_004),
                       (3004, 1_000_000_003), (3003, 1_000_000_002)):
        _core(dump / ("core.%d" % pid), 250, mtime)
    _core(dump / "core.3002", 50, 1_000_000_001)
    _core(dump / "core.3001", 1, 1_000_000_000)

    out = _collect(dump, stage)

    assert sorted(os.listdir(stage)) == ["00-core.3006.gz", "01-core.3005.gz",
                                         "02-core.3004.gz", "03-core.3003.gz"]
    assert out.count("staged: ") == 4
