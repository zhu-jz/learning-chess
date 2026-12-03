"""Compare independent single-worker UCI searches at each requested depth."""

import argparse
from pathlib import Path
import subprocess
import sys
from threading import Timer


POSITIONS = [
    ("Starting position", "startpos"),
    ("King's knight opening", "startpos moves e2e4 e7e5 g1f3"),
    ("King's Gambit", "startpos moves e2e4 e7e5 f2f4"),
    ("Advance Caro-Kann", "startpos moves e2e4 c7c6 d2d4 d7d5 e4e5 c8f5"),
    ("Sicilian Najdorf", "startpos moves e2e4 c7c5 g1f3 d7d6 d2d4 c5d4 f3d4 g8f6 b1c3 a7a6"),
    ("Knight repetition", "startpos moves g1f3 g8f6 f3g1 f6g8"),
    ("Castling rights", "fen r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1"),
    ("Queen recapture", "fen 7k/8/4p3/3r4/8/8/8/K2Q4 w - - 0 1"),
    ("En passant", "fen 7k/8/8/3pP3/8/8/8/K7 w - d6 0 1"),
    ("Promotion", "fen 8/k1P5/2K5/8/8/8/8/8 w - - 0 1"),
    ("Check evasion", "fen 4r2k/8/8/1B6/8/8/8/4K3 w - - 0 1"),
    ("Queen mate in two", "fen 7k/8/4K3/8/1Q6/8/8/8 w - - 0 1"),
    ("Pawn ending", "fen 8/7p/8/8/8/8/2k5/K7 w - - 0 1"),
    ("Blocked bishop (White)", "fen 8/8/8/3pK3/2kP4/6p1/6P1/7B w - - 0 1"),
    ("Blocked bishop (Black)", "fen 8/8/8/3pK3/2kP4/6p1/6P1/7B b - - 0 1"),
    ("Fifty-move boundary", "fen 8/7p/8/8/8/8/2k5/K7 w - - 99 1"),
]


def wait_for(engine, expected):
    for line in engine.stdout:
        if line.strip() == expected:
            return
    raise RuntimeError(f"Engine exited before {expected}")


def search(command, position, depth, options):
    # The reference searches on a worker. Send quit only after its bestmove.
    with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          text=True, encoding="utf-8") as engine:
        timer = Timer(60, engine.kill)
        timer.start()
        try:
            engine.stdin.write("uci\n")
            engine.stdin.flush()
            wait_for(engine, "uciok")
            engine.stdin.write(options + "ucinewgame\nisready\n")
            engine.stdin.flush()
            wait_for(engine, "readyok")
            engine.stdin.write(f"position {position}\ngo depth {depth}\n")
            engine.stdin.flush()
            report = None
            for line in engine.stdout:
                fields = line.split()
                if line.startswith("info string Invalid go command"):
                    raise ValueError(f"Engine rejected depth {depth}: {line.strip()}")
                if fields[:3] == ["info", "depth", str(depth)] and "pv" in fields:
                    score = fields.index("score") + 1
                    evaluation = (fields[score], int(fields[score + 1]))
                    pv = tuple(fields[fields.index("pv") + 1:])
                    nodes = int(fields[fields.index("nodes") + 1])
                    report = (evaluation, pv, nodes)
                if fields[:1] == ["bestmove"]:
                    if report is None:
                        raise ValueError(f"Missing depth {depth} report for {position}")
                    engine.stdin.write("quit\n")
                    engine.stdin.flush()
                    if engine.wait() != 0:
                        raise RuntimeError("Engine exited unsuccessfully")
                    return (fields[1], *report)
            raise RuntimeError(f"No bestmove for {position} at depth {depth}")
        finally:
            if engine.poll() is None:
                engine.kill()
            timer.cancel()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("engine", type=Path)
    parser.add_argument("--max-depth", type=int, choices=range(1, 14), default=13,
                        help="last depth to compare (default %(default)s)")
    parser.add_argument("--strict", action="store_true", help="fail if any pair differs")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    reference = [sys.executable, "-B", str(root / "minifish-reference-2026-11-05" / "__main__.py")]
    options = "setoption name Threads value 1\nsetoption name Hash value 1\n"
    matched = 0
    depths = range(1, args.max_depth + 1)
    headings = [f"D{depth}" for depth in depths]
    print(f"{'Position':23} " + " ".join(f"{label:5}" for label in headings))
    for name, position in POSITIONS:
        row = []
        for depth in depths:
            ours = search([str(args.engine.resolve())], position, depth, "")
            theirs = search(reference, position, depth, options)
            differences = "".join(label for label, a, b in zip("BSPN", ours, theirs) if a != b)
            row.append(differences or "OK")
            matched += ours == theirs
        print(f"{name:23} " + " ".join(f"{cell:5}" for cell in row), flush=True)
    total = len(depths) * len(POSITIONS)
    print(f"{matched}/{total} exact. Differences: B bestmove, S score, P principal variation, N nodes.")
    return int(args.strict and matched < total)


if __name__ == "__main__":
    sys.exit(main())
