"""Compare the root moves, scores and retries from the starting position."""

from pathlib import Path
import sys

from compare_nodes import run


def read_attempts(trace):
    attempts = []
    plays = []
    scores = {}
    nodes = 0
    for line in trace.splitlines():
        fields = line.split()
        if line.startswith("play "):
            if fields[3] != "0":
                raise AssertionError(f"Unexpected reply below the opening root: {line}")
            plays.append(fields[4])
        elif line.startswith("root-score "):
            # A scout and its full-window re-search share one played move.
            move = fields[1]
            if not plays or move != plays[-1]:
                raise AssertionError(f"Score without its played move: {line}")
            scores[move] = int(fields[2])
        elif line.startswith("root-window "):
            end = int(fields[-1])
            if list(scores) != plays or end - nodes != len(plays):
                raise AssertionError(f"Root moves do not account for the nodes: {line}")
            alpha, beta, result = map(int, fields[2:5])
            attempts.append((alpha, beta, result, scores))
            plays = []
            scores = {}
            nodes = end
    # Only completed windows belong to the iteration. The reference bench
    # also plays the best move after publishing the UCI node count.
    return attempts


def check_report(output, score, nodes, move, depth=1):
    reports = [line.split() for line in output.splitlines() if line.startswith(f"info depth {depth} ")]
    if len(reports) != 1:
        raise AssertionError(f"Expected one depth-{depth} UCI report: {output}")
    fields = reports[0]
    assert fields[fields.index("seldepth") + 1] == str(depth)
    start = fields.index("score")
    assert fields[start:start + 3] == ["score", "cp", str(score)]
    assert int(fields[fields.index("nodes") + 1]) == nodes
    assert fields[fields.index("pv") + 1:] == [move]
    assert f"bestmove {move}" in output.splitlines()


def depth_two_start(trace):
    averages = {}
    estimate = None
    for line in trace.splitlines():
        if line.startswith("root-average ") and estimate is None:
            _, move, value = line.split()
            averages[move] = int(value)
        if line.startswith("root-estimate 2 ") and estimate is None:
            estimate = tuple(map(int, line.split()[2:]))
        if line.startswith("root-window 2 "):
            window = tuple(map(int, line.split()[2:4]))
            return averages, estimate, window
    raise AssertionError("Missing first depth-two attempt")


def compare(engine):
    position = "position startpos\n"
    ours = run([engine], position + "go depth 1\n")
    trace = Path(__file__).with_name("trace_root_window.py")
    theirs = run([sys.executable, "-B", trace, "--moves", "--root-scores"],
                 position + "bench 1 1 1 current depth\n")
    c_attempts = read_attempts(ours.stderr)
    ref_attempts = read_attempts(theirs.stderr)
    for label, attempts in [("C (internal units)", c_attempts), ("Reference (internal units)", ref_attempts)]:
        print(label)
        for alpha, beta, result, scores in attempts:
            print(f"  [{alpha}, {beta}] returned {result} after {len(scores)} moves")
            print("    " + "  ".join(f"{move} {score:+d}" for move, score in scores.items()))

    expected = [(-19, 19, 28, 4), (-19, 47, 90, 2), (-19, 115, 150, 9), (-19, 183, 182, 20)]
    assert [(a, b, r, len(scores)) for a, b, r, scores in ref_attempts] == expected
    assert len(c_attempts) == len(ref_attempts), "Expected four C attempts. Use the trace build."
    for ours_attempt, ref_attempt in zip(c_attempts, ref_attempts):
        assert ours_attempt[:3] == ref_attempt[:3]
        assert list(ours_attempt[3].items()) == list(ref_attempt[3].items())
    first = ref_attempts[0][3]
    assert list(first.items()) == [("a2a3", -67), ("b2b3", -42), ("c2c3", -49), ("d2d3", 28)]
    for attempt, move in zip(ref_attempts, ["d2d3", "e2e3", "d2d4", "e2e4"]):
        alpha, beta, result, scores = attempt
        assert scores[move] == result == max(scores.values())
        if result >= beta:
            assert list(scores)[-1] == move
    check_report(ours.stdout, 87, 35, "e2e4")
    check_report(theirs.stdout, 87, 35, "e2e4")

    ours = run([engine], position + "go depth 2\n")
    theirs = run([sys.executable, "-B", trace, "--averages", "--moves", "--opening-child"],
                 position + "bench 1 1 2 current depth\n")
    averages, estimate, window = depth_two_start(ours.stderr)
    assert (averages, estimate, window) == depth_two_start(theirs.stderr)
    assert len(averages) == 20 and averages["e2e4"] == 121
    assert estimate == (121, 54) and window == (102, 140)
    print("All 20 root averages match. Depth two starts at 102..140 with optimism 54.")
    check_opening_child(engine, ours, theirs)


def check_opening_child(engine, ours, theirs):
    # A table hit can supply an evaluation even when it has no move.
    # Both the positive-depth search and quiescence probe that same entry.
    entry = "child-table move 0 eval -182 value -182 bound 1"
    ref_lines = [line for line in theirs.stderr.splitlines() if not line.startswith("root-estimate ")]
    start = ref_lines.index("play 36 ply 0 e2e4")
    expected = [
        "play 36 ply 0 e2e4",
        "child-search 1 -140 -102 pv 1 in-check 0",
        entry,
        "child-quiescence 0 -140 -102",
        entry,
        "child-stand-pat -182",
        "child-return -182 nodes 36",
        "root-window 2 102 140 182 35 36",
        "play 37 ply 0 e2e4",
    ]
    assert ref_lines[start:start + len(expected)] == expected
    assert "root-window 1 102 201 182 36 56" in ref_lines
    check_report(theirs.stdout, 87, 56, "e2e4", depth=2)

    static = run([engine], "position startpos moves e2e4\neval static\neval static -54\n")
    assert static.stdout.splitlines() == ["info string eval static -182", "info string eval static -202"]
    print("After e4, Black enters quiescence and stands pat at the saved -182.")
    print("Evaluating the same board with Black's new optimism of -54 gives -202.")
    # Show where the current C engine goes next as later lessons change it.
    c_lines = ours.stderr.splitlines()
    depth_two = c_lines.index("root-estimate 2 121 54")
    e4 = c_lines.index("play 36 ply 0 e2e4")
    assert "cached-move e2e4 nodes 35" in c_lines[depth_two:e4]
    assert "cached-static -182 optimism -54 nodes 36" in c_lines[e4 + 1:]
    assert "cached-move none nodes 36" in c_lines[e4 + 1:]
    print("Both tables have the saved evaluation -182 and no reply after e4 at node 36.")
    print("C:", next(line for line in c_lines if line.startswith("play 37 ")))
    print("Reference:", next(line for line in ref_lines if line.startswith("play 37 ")))


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("Usage: python tests/compare_opening.py PATH_TO_TRACE_ENGINE")
    compare(Path(sys.argv[1]).resolve())
