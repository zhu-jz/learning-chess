"""Trace reference root windows. Lesson 53 uses --miss-after-checks with --moves."""

from pathlib import Path
import runpy
import sys


if __name__ == "__main__":
    reference = Path(__file__).resolve().parents[1] / "minifish-reference-2026-11-05"
    sys.path.insert(0, str(reference))
    import search
    from uci import uci_move

    original_search = search.search_node
    original_print_pv = search.uci_print_pv
    original_do_move = search.do_move
    original_probe = search.tt_probe
    miss_after_checks = "--miss-after-checks" in sys.argv
    trace_scores = "--root-scores" in sys.argv
    if trace_scores:
        sys.argv.remove("--root-scores")
    trace_averages = "--averages" in sys.argv
    if trace_averages:
        sys.argv.remove("--averages")
    trace_opening_child = "--opening-child" in sys.argv
    if trace_opening_child:
        sys.argv.remove("--opening-child")
    inside_opening_child = False
    trace_replies = "--opening-replies" in sys.argv
    inside_a6_leaf = False
    checked_positions = {}

    def trace_move(position, move, gives_check):
        ply = position.st.ply
        original_do_move(position, move, gives_check)
        name = uci_move(move, position.chess960)
        print("play", position.nodes, "ply", ply, name, file=sys.stderr)
        # In the Qg7 fixture the halfmove clock is low, so quiescence probes
        # the position key directly. Remember the two Black-to-move positions.
        if miss_after_checks and ply == 0 and gives_check and name in ("g6h5", "g6h6"):
            checked_positions[position.st.key] = name

    def trace_probe(key):
        hit, entry = original_probe(key)
        if inside_opening_child and hit:
            print("child-table", "move", search.tte_move(entry), "eval", search.tte_eval(entry),
                  "value", search.tte_value(entry), "bound", search.tte_bound(entry),
                  file=sys.stderr)
        if miss_after_checks and hit and key in checked_positions:
            print("forced-miss", checked_positions[key], "bound", search.tte_bound(entry),
                  "value", search.tte_value(entry), file=sys.stderr)
            return False, entry
        return hit, entry

    def trace_search(position, alpha, beta, depth, cut_node, node_type):
        global inside_opening_child
        at_root = position.st.ply == 0 and node_type == search.PV
        if at_root:
            before = position.nodes
            if trace_averages:
                leading = position.rootMoves.move[0]
                print("root-estimate", position.rootDepth, leading.averageScore,
                      position.optimism[position.sideToMove], file=sys.stderr)
        # On the first child's arrival, the root frame still holds the move
        # that search actually played. The node counter includes that move.
        first_child = position.st.ply == 1 and position.nodes == 1
        root_child = trace_scores and position.st.ply == 1
        if first_child or root_child:
            move = position.stack[position.st_idx - 1].currentMove
        # Node 36 is the first child of the opening's depth-two iteration.
        watch = trace_opening_child and position.st.ply == 1 and position.nodes == 36
        if watch:
            inside_opening_child = True
            print("child-search", depth, alpha, beta, "pv", int(node_type == search.PV),
                  "in-check", int(bool(position.st.checkersBB)), file=sys.stderr)
        black_reply = trace_replies and position.st.ply == 1 and position.nodes == 57
        if black_reply:
            print("black-window", alpha, beta, file=sys.stderr)
        score = original_search(position, alpha, beta, depth, cut_node, node_type)
        if black_reply:
            print("black-return", score, "nodes", position.nodes, file=sys.stderr)
        if watch:
            inside_opening_child = False
            print("child-return", score, "nodes", position.nodes, file=sys.stderr)
        if root_child:
            print("root-score", uci_move(move, position.chess960), -score, file=sys.stderr)
        if first_child:
            print("first-child", uci_move(move, position.chess960), "root-score", -score,
                  "nodes", position.nodes, file=sys.stderr)
        if at_root:
            if trace_averages and position.rootDepth == 1 and alpha < score < beta:
                for rm in position.rootMoves.move[:position.rootMoves.size]:
                    print("root-average", uci_move(rm.pv[0], position.chess960),
                          rm.averageScore, file=sys.stderr)
            print("root-window", depth, alpha, beta, score, before, position.nodes,
                  file=sys.stderr)
            if trace_depth:
                print("worker-seldepth", position.selDepth, "nodes", position.nodes, file=sys.stderr)
        return score

    def trace_print_pv(position, depth, alpha, beta, final=False):
        # The single-PV report reads the depth saved with the leading move.
        leading = position.rootMoves.move[0]
        print("saved-seldepth", leading.selDepth, uci_move(leading.pv[0], position.chess960),
              "depth", depth, file=sys.stderr)
        original_print_pv(position, depth, alpha, beta, final)

    search.search_node = trace_search
    if trace_replies:
        sys.argv.remove("--opening-replies")
        import movepick
        original_score_quiets = movepick.score_quiets

        def trace_opening_replies(position):
            original_score_quiets(position)
            if position.nodes == 57 and position.st.ply == 1:
                for candidate in position.st.moves:
                    print("quiet-score", uci_move(candidate.move, position.chess960),
                          candidate.value, file=sys.stderr)

        movepick.score_quiets = trace_opening_replies
        original_next_move = search.next_move
        original_adjustment = search.to_corrected_static_eval

        def trace_reply_picker(position, skip_quiets):
            move = original_next_move(position, skip_quiets)
            if position.st.ply == 1 and position.nodes in (57, 58):
                name = uci_move(move, position.chess960) if move else "none"
                print("black-candidate", name, "skip-quiets", int(skip_quiets), file=sys.stderr)
                if name == "b7b6":
                    # Read the three continuation entries used by shallow pruning.
                    index = position.board[search.from_sq(move)] * 64 + search.to_sq(move)
                    values = [position.stack[position.st_idx - back].history[index]
                              for back in (1, 2, 4)]
                    print("b6-history", *values, "grain", search.PIECE_TO_HISTORY_GRAIN,
                          "depth", position.st.depth, file=sys.stderr)
            return move

        def trace_adjustment(evaluation, correction):
            adjusted = original_adjustment(evaluation, correction)
            if inside_a6_leaf:
                print("a6-evaluation", evaluation, "correction", correction,
                      "adjusted", adjusted, file=sys.stderr)
            return adjusted

        search.next_move = trace_reply_picker
        search.to_corrected_static_eval = trace_adjustment

    if trace_opening_child or trace_replies:
        original_qsearch = search.qsearch_node

        def trace_qsearch(position, alpha, beta, depth, node_type):
            global inside_a6_leaf
            watch_a6 = trace_replies and position.st.ply == 2 and position.nodes == 58
            if watch_a6:
                inside_a6_leaf = True
                print("a6-window", alpha, beta, file=sys.stderr)
            if inside_opening_child:
                print("child-quiescence", depth, alpha, beta, file=sys.stderr)
            score = original_qsearch(position, alpha, beta, depth, node_type)
            if watch_a6:
                inside_a6_leaf = False
                print("a6-return", score, "nodes", position.nodes, file=sys.stderr)
            if inside_opening_child:
                print("child-stand-pat", position.st.staticEval, file=sys.stderr)
            return score

        search.qsearch_node = trace_qsearch
    trace_depth = "--seldepth" in sys.argv
    if trace_depth:
        sys.argv.remove("--seldepth")
        search.uci_print_pv = trace_print_pv
    # Extra move-by-move output is optional for larger searches.
    if "--moves" in sys.argv:
        sys.argv.remove("--moves")
        search.do_move = trace_move
    if miss_after_checks:
        sys.argv.remove("--miss-after-checks")
        search.do_move = trace_move
    if trace_opening_child or miss_after_checks:
        search.tt_probe = trace_probe
    runpy.run_path(str(reference / "__main__.py"), run_name="__main__")
