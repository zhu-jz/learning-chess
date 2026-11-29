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


def check_attempts(ours, theirs):
    assert len(ours) == len(theirs)
    for c_attempt, ref_attempt in zip(ours, theirs):
        assert c_attempt[:3] == ref_attempt[:3]
        # Dictionary equality alone would allow moves in a different order.
        assert list(c_attempt[3].items()) == list(ref_attempt[3].items())


def check_report(output, score, nodes, pv, depth=1, seldepth=None):
    if seldepth is None:
        seldepth = depth
    reports = [line.split() for line in output.splitlines() if line.startswith(f"info depth {depth} ")]
    if len(reports) != 1:
        raise AssertionError(f"Expected one depth-{depth} UCI report: {output}")
    fields = reports[0]
    assert fields[fields.index("seldepth") + 1] == str(seldepth)
    start = fields.index("score")
    assert fields[start:start + 3] == ["score", "cp", str(score)]
    assert int(fields[fields.index("nodes") + 1]) == nodes
    moves = pv.split()
    assert fields[fields.index("pv") + 1:] == moves
    best = next(line.split() for line in output.splitlines() if line.startswith("bestmove "))
    assert best[:2] == ["bestmove", moves[0]]
    if len(best) > 2:
        assert best[2:] == ["ponder", moves[1]]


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
    check_attempts(c_attempts, ref_attempts)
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
    theirs = run([sys.executable, "-B", trace, "--averages", "--moves", "--opening-child", "--root-scores"],
                 position + "bench 1 1 2 current depth\n")
    averages, estimate, window = depth_two_start(ours.stderr)
    assert (averages, estimate, window) == depth_two_start(theirs.stderr)
    assert len(averages) == 20 and averages["e2e4"] == 121
    assert estimate == (121, 54) and window == (102, 140)
    print("All 20 root averages match. Depth two starts at 102..140 with optimism 54.")
    check_opening_child(engine, ours, theirs)
    ref_attempts = read_attempts(theirs.stderr)
    assert len(ref_attempts) == 6
    check_attempts(read_attempts(ours.stderr), ref_attempts)
    assert "root-window 1 102 201 182 nodes 56" in ours.stderr.splitlines()
    check_report(ours.stdout, 87, 56, "e2e4", depth=2)
    print("Both searches finish depth two at 56 nodes with the same move order and scores.")

    ours = run([engine], position + "go depth 3\n")
    theirs = run([sys.executable, "-B", trace, "--moves", "--opening-replies"],
                 position + "bench 1 1 3 current depth\n")
    candidates = [line.split()[1:] for line in theirs.stderr.splitlines()
                  if line.startswith("quiet-score ")]
    replies = [f"{file}7{file}{rank}" for rank in "65" for file in "abcdefgh"]
    replies += ["b8a6", "b8c6", "g8f6", "g8h6"]
    assert candidates == [[move, "-384"] for move in replies]
    for output in (ours.stderr, theirs.stderr):
        plays = [line for line in output.splitlines() if line.startswith("play ")]
        assert plays[56:58] == ["play 57 ply 0 e2e4", "play 58 ply 1 a7a6"]
    print("Black's 20 quiet replies tie in the reference. Both engines play a7a6 at node 58.")
    check_a6_return(ours, theirs)
    check_report(ours.stdout, 175, 78, "e2e4", depth=3, seldepth=2)
    check_report(theirs.stdout, 175, 78, "e2e4", depth=3, seldepth=2)

    ours = run([engine], position + "go depth 4\n")
    theirs = run([sys.executable, "-B", trace, "--moves"],
                 position + "bench 1 1 4 current depth\n")
    for report in (ours.stdout, theirs.stdout):
        check_report(report, 267, 150, "e2e4 b7b6 d2d4", depth=4, seldepth=3)
    c_moves = [line for line in ours.stderr.splitlines() if line.startswith("play ")]
    ref_moves = [line for line in theirs.stderr.splitlines() if line.startswith("play ")]
    assert len(c_moves) == 150 and c_moves == ref_moves
    print("At depth four all 150 played moves match, including their ply and visit order.")


def check_a6_return(ours, theirs):
    # A candidate returned by the picker costs a node only if search plays it.
    ref_lines = theirs.stderr.splitlines()
    start = ref_lines.index("play 57 ply 0 e2e4")
    end = ref_lines.index("play 59 ply 0 e2e4")
    events = [line for line in ref_lines[start:end + 1] if not line.startswith("quiet-score ")]
    assert events == [
        "play 57 ply 0 e2e4",
        "black-window -195 -155",
        "black-candidate a7a6 skip-quiets 0",
        "play 58 ply 1 a7a6",
        "a6-window 155 195",
        "a6-evaluation 353 correction 11 adjusted 364",
        "a6-return 364 nodes 58",
        "black-candidate b7b6 skip-quiets 0",
        "b6-history 0 -1 -1 grain 128 depth 1",
        "black-candidate none skip-quiets 1",
        "black-return -364 nodes 58",
        "root-window 3 155 195 364 56 58",
        "play 59 ply 0 e2e4",
    ], events
    c_lines = ours.stderr.splitlines()
    start = c_lines.index("play 58 ply 1 a7a6")
    end = next(i for i in range(start + 1, len(c_lines)) if c_lines[i].startswith("play "))
    assert "reply-stand-pat 364 window 155 195 nodes 58" in c_lines[start:end]
    assert "quiet-limit ply 1 depth 1 candidate 2 skipped 18 nodes 58" in c_lines[start:end]
    assert "history-prune b7b6 entries 0 -1 -1 depth 1 nodes 58" in c_lines[start:end]
    assert "root-window 3 155 195 364 nodes 58" in c_lines[start:end]
    c_plays = [line for line in c_lines if line.startswith("play ")]
    ref_plays = [line for line in ref_lines if line.startswith("play ")]
    assert len(c_plays) == 78
    assert c_plays == ref_plays[:78]
    assert c_plays[58:60] == ["play 59 ply 0 e2e4", "play 60 ply 0 d2d4"]
    retry = c_lines[c_lines.index(c_plays[58]):c_lines.index(c_plays[59])]
    assert "cached-static -182 optimism -66 nodes 59" in retry
    assert "root-score e2e4 364" in retry
    assert ref_plays[60] == "play 61 ply 0 e2e3"
    print("White's window is 155..195. Both engines stand pat at 353 + 11 = 364.")
    print("Both searches prune b6 at history -256 and retry e4 at node 59.")
    print("On the retry Black's cached evaluation is -182. Its upper bound gives White +364.")
    print("Both engines try e3 at node 61 and play the same moves through node 78.")


def check_opening_child(engine, ours, theirs):
    # A table hit can supply an evaluation even when it has no move.
    # Both the positive-depth search and quiescence probe that same entry.
    entry = "child-table move 0 eval -182 value -182 bound 1"
    ref_lines = [line for line in theirs.stderr.splitlines()
                 if not line.startswith(("root-estimate ", "root-score "))]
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
    c_lines = ours.stderr.splitlines()
    depth_two = c_lines.index("root-estimate 2 121 54")
    e4 = c_lines.index("play 36 ply 0 e2e4")
    assert "cached-move e2e4 nodes 35" in c_lines[depth_two:e4]
    retry = c_lines.index("play 37 ply 0 e2e4")
    child = c_lines[e4 + 1:retry]
    assert "pv-reduction ply 1 depth 1 to 0 nodes 36" in child
    assert "cached-static -182 optimism -54 nodes 36" in child
    assert "cached-move none nodes 36" in child
    assert "root-window 2 102 140 182 nodes 36" in child
    print("Both searches return +182 at node 36 and retry e2e4 at node 37.")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("Usage: python tests/compare_opening.py PATH_TO_TRACE_ENGINE")
    compare(Path(sys.argv[1]).resolve())
