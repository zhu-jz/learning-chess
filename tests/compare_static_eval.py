"""Compare adjusted scores in reference units, from the side to move's view."""

from pathlib import Path
import sys

from compare_nodes import run


def compare(engine):
    reference = Path(__file__).resolve().parents[1] / "minifish-reference-2026-11-05"
    sys.path.insert(0, str(reference))
    from evaluate import evaluate
    from nnue import nnue_init
    from position import Position, do_move, gives_check
    from uci import uci_to_move

    nnue_init()
    start = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"
    cases = [("startpos", start)]
    for rank in "34":
        for file in "abcdefgh":
            cases.append((f"startpos moves {file}2{file}{rank}", start))
    for move in ["b1a3", "b1c3", "g1f3", "g1h3"]:
        cases.append(("startpos moves " + move, start))
    for fen in [
        "rnbqkbnr/pppppppp/8/8/8/P7/1PPPPPPP/RNBQKBNR b - - 64 1",
        "7k/8/8/8/8/8/P7/4K3 w - - 99 1",
        "7k/8/8/8/8/8/P7/4K3 w - - 2147483647 1",
        "7k/8/8/8/8/8/P7/4K3 b - - 2147483647 1",
        "k7/QQQQQQQQ/QQQQQQQQ/QQQQQQQQ/QQ6/8/8/7K w - - 0 1",
    ]:
        cases.append(("fen " + fen, fen))

    optimisms = [-136, -68, 0, 68, 136]
    commands = "".join(f"eval static {value}\n" for value in optimisms)
    for command, fen in cases:
        position = Position(search_worker=False)
        position.set(fen)
        if command.startswith("startpos moves "):
            move = uci_to_move(position, command.split()[-1])
            do_move(position, move, gives_check(position, position.st, move))

        # A final plain request checks that optimism belongs to one evaluation.
        output = run([engine], f"position {command}\n" + commands + "eval static\n").stdout.splitlines()
        assert len(output) == len(optimisms) + 1
        for optimism, line in zip(optimisms + [0], output):
            position.optimism[position.sideToMove] = optimism
            expected = evaluate(position)
            assert line == f"info string eval static {expected}", (command, optimism, line, expected)
    print(f"All {len(cases)} positions match at five optimism values and with the default.")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("Usage: python tests/compare_static_eval.py PATH_TO_ENGINE")
    compare(Path(sys.argv[1]).resolve())
