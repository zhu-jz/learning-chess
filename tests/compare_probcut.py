"""Compare the ordered legal ProbCut candidates with the reference picker."""

from pathlib import Path
import sys

from compare_see import engine_replies
from see_cases import SEE_CASES


def compare(engine):
    reference = Path(__file__).resolve().parents[1] / "minifish-reference-2026-11-05"
    sys.path.insert(0, str(reference))
    from constants import PROMOTION, type_of_m
    from movegen import generate_legal, is_legal
    from movepick import mp_init_probcut, next_move
    from nnue import nnue_init
    from position import Position, is_capture
    from uci import uci_move

    nnue_init()
    position = Position()
    cases = [(f"{board} w - {ep} 0 1", boundary)
             for _, board, ep, _, _, boundary in SEE_CASES]
    cases.extend([
        ("k7/8/8/8/8/8/p7/1R5K b - - 0 1", 0),
        ("k3r3/8/8/8/8/8/2q1R3/4K3 w - - 0 1", 1276),
        ("r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1", 208),
    ])
    checked = 0
    for fen, boundary in cases:
        position.set(fen)
        saved_moves = [0]
        for item in generate_legal(position):
            if is_capture(position, item.move) or type_of_m(item.move) == PROMOTION:
                saved_moves.append(item.move)
        commands = []
        expected = []
        for threshold in sorted({-1, 0, 1, boundary - 1, boundary, boundary + 1}):
            for saved in saved_moves:
                command = f"probcut {threshold}"
                if saved:
                    command += " " + uci_move(saved, False)
                commands.append(command)
                names = []
                if not position.st.checkersBB:
                    mp_init_probcut(position, saved, threshold)
                    while move := next_move(position, False):
                        if is_legal(position, move):
                            names.append(uci_move(move, False))
                expected.append(" ".join(["info string probcut", *names]))
        replies = engine_replies(engine, fen, commands)
        if len(replies) != len(commands):
            raise AssertionError(f"{fen}: expected {len(commands)} replies, got {len(replies)}")
        for command, ours, theirs in zip(commands, replies, expected):
            if ours != theirs:
                raise AssertionError(f"{fen}, {command}\nC: {ours}\nReference: {theirs}")
        checked += len(commands)
    print(f"All {checked} candidate lists match the reference across {len(cases)} positions.")


if __name__ == "__main__":
    compare(Path(sys.argv[1]).resolve())
