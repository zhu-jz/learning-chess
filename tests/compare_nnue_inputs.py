"""Compare NNUE input rows, accumulators and raw scores with the reference."""

from pathlib import Path
import sys
from types import SimpleNamespace

from compare_nodes import run


def compare(engine):
    reference = Path(__file__).resolve().parents[1] / "minifish-reference-2026-11-05"
    sys.path.insert(0, str(reference))
    from constants import WHITE, BLACK, W_KING, B_KING
    from nnue import NNUE, USE_PACKED, NNUEAccumulator, _pack, nnue_accumulator_refresh, nnue_evaluate, nnue_init
    from nnue_weight import FEATURE_TRANSFORMER_WEIGHTS
    from position import PieceToChar, Position
    from test_nnue import lanes

    nnue_init()
    rows = [row for color in FEATURE_TRANSFORMER_WEIGHTS for piece in color for row in piece]
    cases = [
        ("startpos", "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"),
        ("startpos moves a2a3", "rnbqkbnr/pppppppp/8/8/8/P7/1PPPPPPP/RNBQKBNR b KQkq - 0 1"),
        ("startpos moves e2e4", "rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq - 0 1"),
    ]
    # Changing only the turn swaps the two sets of output weights.
    white_after_a3 = "rnbqkbnr/pppppppp/8/8/8/P7/1PPPPPPP/RNBQKBNR w KQkq - 0 1"
    cases.append(("fen " + white_after_a3, white_after_a3))
    # Each king chooses its own file orientation. Exercise both sides of
    # the d/e boundary independently and include asymmetric pieces.
    for kings in [("3k4", "3K4"), ("3k4", "4K3"), ("4k3", "3K4")]:
        black_rank, white_rank = kings
        fen = f"{black_rank}/2p5/8/r7/1N6/7B/P7/{white_rank} w - - 0 1"
        cases.append(("fen " + fen, fen))

    for command, fen in cases:
        position = Position(search_worker=False)
        position.set(fen)
        kings = [position.board.index(W_KING), position.board.index(B_KING)]
        output = run([engine], f"position {command}\neval inputs\neval accumulators\neval raw\n").stdout.splitlines()
        occupied = [s for s in range(64) if position.board[s]]
        assert len(output) == len(occupied) + 3, (command, output)
        for square, line in zip(occupied, output):
            fields = line.split()
            name = "abcdefgh"[square % 8] + str(1 + square // 8)
            assert fields[:6] == ["info", "string", "input", name, PieceToChar[position.board[square]], "white"]
            assert len(fields) == 9 and fields[7] == "black"

            # Let the reference visit just this square in its refresh loop.
            # The result should contain only the bias plus our selected row.
            one_piece = SimpleNamespace(board=position.board, byTypeBB=[1 << square])
            acc = NNUEAccumulator()
            for view, index in [(WHITE, int(fields[6])), (BLACK, int(fields[8]))]:
                nnue_accumulator_refresh(acc, one_piece, view, kings[view])
                assert 0 <= index < len(rows), (fen, name, view, index)
                if USE_PACKED:
                    expected = NNUE.packedBiases + _pack(rows[index])
                else:
                    expected = [bias + weight for bias, weight in
                                zip(NNUE.featureTransformerBiases, rows[index])]
                assert acc.colors[view] == expected, (fen, name, view, index)
        for view, name in [(WHITE, "white"), (BLACK, "black")]:
            fields = output[len(occupied) + view].split()
            assert fields[:4] == ["info", "string", "accumulator", name]
            values = list(map(int, fields[4:]))
            expected = lanes(position.st.accumulator, view)
            assert len(values) == len(expected) == 64
            for column in range(64):
                assert values[column] == expected[column], (command, name, column, values[column], expected[column])
        raw = nnue_evaluate(position.st.accumulator, position.sideToMove)
        assert output[-1] == f"info string eval raw {raw}", (command, output[-1], raw)
        print(f"{command}: both views agree on all rows and accumulators, raw score {raw}")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("Usage: python tests/compare_nnue_inputs.py PATH_TO_ENGINE")
    compare(Path(sys.argv[1]).resolve())
