"""Compare single-worker UCI searches, independently or one iteration at a time."""

import argparse
from dataclasses import dataclass
from itertools import zip_longest
import os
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


@dataclass
class Report:
    score: tuple
    pv: tuple
    nodes: int
    seldepth: int
    bound: str


def search_iterations(command, position, depth, options, timeout, stderr=None):
    # The reference searches on a worker. Send quit only after its bestmove.
    with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=stderr, text=True, encoding="utf-8") as engine:
        timer = Timer(timeout, engine.kill)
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
            reports = {}
            for line in engine.stdout:
                fields = line.split()
                if line.startswith("info string Invalid go command"):
                    raise ValueError(f"Engine rejected depth {depth}: {line.strip()}")
                if fields[:2] == ["info", "depth"] and "pv" in fields:
                    score = fields.index("score") + 1
                    evaluation = (fields[score], int(fields[score + 1]))
                    pv = tuple(fields[fields.index("pv") + 1:])
                    nodes = int(fields[fields.index("nodes") + 1])
                    seldepth = int(fields[fields.index("seldepth") + 1])
                    bound = fields[score + 2]
                    if bound not in ("lowerbound", "upperbound"):
                        bound = "exact"
                    # A retry can update the same depth. Keep its last PV report.
                    reports[int(fields[2])] = Report(evaluation, pv, nodes, seldepth, bound)
                if fields[:1] == ["bestmove"]:
                    if depth not in reports:
                        raise ValueError(f"Missing depth {depth} report for {position}")
                    engine.stdin.write("quit\n")
                    engine.stdin.flush()
                    if engine.wait() != 0:
                        raise RuntimeError("Engine exited unsuccessfully")
                    return fields[1], reports
            raise RuntimeError(f"{command[0]} ended before bestmove for {position} at depth {depth} "
                               f"(timeout {timeout}s)")
        finally:
            if engine.poll() is None:
                engine.kill()
            timer.cancel()


def search(command, position, depth, options, timeout=60):
    best, reports = search_iterations(command, position, depth, options, timeout)
    report = reports[depth]
    return best, report.score, report.pv, report.nodes


def sweep(ours, reference, positions, depth, options, timeout):
    print(f"{'Position':23} {'Matched':>7}   D{depth}     First difference (learning / reference)")
    total_matched = 0
    for name, position in positions:
        best, reports = search_iterations(ours, position, depth, "", timeout)
        ref_best, ref_reports = search_iterations(reference, position, depth, options, timeout)
        first = "all match"
        matched = 0
        for iteration in range(1, depth + 1):
            if iteration not in reports or iteration not in ref_reports:
                raise ValueError(f"Missing depth {iteration} report for {name}")
            report, ref = reports[iteration], ref_reports[iteration]
            differences = []
            for field in ("score", "bound", "seldepth", "nodes"):
                a, b = getattr(report, field), getattr(ref, field)
                if a != b:
                    if field == "score":
                        a = f"{a[0]} {a[1]}"
                        b = f"{b[0]} {b[1]}"
                    differences.append(f"{field} {a} / {b}")
            for ply, (a, b) in enumerate(zip_longest(report.pv, ref.pv, fillvalue="end"), 1):
                if a != b:
                    differences.append(f"PV ply {ply} {a} / {b}")
                    break
            # Only the final iteration has a UCI bestmove response.
            if iteration == depth and best != ref_best:
                differences.append(f"bestmove {best} / {ref_best}")
            if not differences:
                matched += 1
            elif first == "all match":
                first = f"D{iteration}  " + ", ".join(differences)
        last = "DIFF" if differences else "OK"
        print(f"{name:23} {matched:4}/{depth:<2}   {last:6}  {first}", flush=True)
        total_matched += matched
    return total_matched


def default_reference(root):
    name = "minifish-reference.exe" if os.name == "nt" else "minifish-reference"
    rebuilt = root / "build" / name
    if rebuilt.is_file():
        return rebuilt
    if os.name == "nt":
        return root / "minifish-reference-2026-11-05" / "bin" / "minifish.exe"
    return rebuilt


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("engine", type=Path)
    parser.add_argument("--max-depth", type=int, default=13,
                        help="last depth to compare (default %(default)s)")
    parser.add_argument("--sweep", action="store_true",
                        help="search once per position and compare every iteration")
    parser.add_argument("--reference", type=Path,
                        help="reference executable or Python entry point (default: native reference)")
    parser.add_argument("--position", choices=[name for name, _ in POSITIONS],
                        help="run a single named position (default: all)")
    parser.add_argument("--timeout", type=int, default=600, help="seconds allowed per engine search")
    parser.add_argument("--strict", action="store_true", help="fail if any pair differs")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    if args.max_depth < 1 or args.timeout < 1:
        parser.error("--max-depth and --timeout must be positive")
    path = args.reference.resolve() if args.reference else default_reference(root)
    if not path.is_file():
        parser.error(f"reference not found at {path}; supply --reference PATH")
    reference = [sys.executable, "-B", str(path)] if path.suffix == ".py" else [str(path)]
    ours_command = [str(args.engine.resolve())]
    positions = [(name, pos) for name, pos in POSITIONS if not args.position or name == args.position]
    options = "setoption name Threads value 1\nsetoption name Hash value 1\nsetoption name MultiPV value 1\n"
    print(f"Reference: {path}", flush=True)
    if args.sweep:
        matched = sweep(ours_command, reference, positions, args.max_depth, options, args.timeout)
        total = args.max_depth * len(positions)
        print(f"{matched}/{total} matching iterations.")
        return int(args.strict and matched != total)
    matched = 0
    depths = range(1, args.max_depth + 1)
    headings = [f"D{depth}" for depth in depths]
    print(f"{'Position':23} " + " ".join(f"{label:5}" for label in headings))
    for name, position in positions:
        row = []
        for depth in depths:
            ours = search(ours_command, position, depth, "", args.timeout)
            theirs = search(reference, position, depth, options, args.timeout)
            differences = "".join(label for label, a, b in zip("BSPN", ours, theirs) if a != b)
            row.append(differences or "OK")
            matched += ours == theirs
        print(f"{name:23} " + " ".join(f"{cell:5}" for cell in row), flush=True)
    total = len(depths) * len(positions)
    print(f"{matched}/{total} exact. Differences: B bestmove, S score, P principal variation, N nodes.")
    return int(args.strict and matched < total)


if __name__ == "__main__":
    sys.exit(main())
