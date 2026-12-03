"""Show how many nodes each starting move used, including aspiration retries."""

import argparse
from dataclasses import dataclass
from itertools import zip_longest
from pathlib import Path
from tempfile import TemporaryFile

from compare_fixed_depth import search_iterations


@dataclass
class MoveVisit:
    number: int
    move: str
    nodes: int
    score: int


def root_visits(engine, depth, options):
    # Keep stderr in a file so a full trace cannot block the UCI stdout pipe.
    with TemporaryFile(mode="w+", encoding="utf-8") as trace:
        _, reports = search_iterations([str(engine.resolve())], "startpos", depth,
                                       options, 600, stderr=trace)
        trace.seek(0)
        visits = {d: [] for d in range(1, depth + 1)}
        total = 0
        for line in trace:
            if not line.startswith("root-move "):
                continue
            _, iteration, number, move, before, after, score = line.split()
            if int(before) != total or int(after) <= total:
                raise ValueError(f"{engine}: unexpected node interval in {line.strip()}")
            visits[int(iteration)].append(MoveVisit(int(number), move, int(after) - total, int(score)))
            total = int(after)

    # The root visits must account for the cumulative UCI count at every depth.
    total = 0
    for d, rows in visits.items():
        total += sum(row.nodes for row in rows)
        if not rows or total != reports[d].nodes:
            raise ValueError(f"{engine}: root trace does not account for depth {d}. Check the trace build.")
    return visits


def describe(row):
    if row is None:
        return ""
    return f"{row.number:2}  {row.move}  {row.nodes:7,}  {row.score:5}"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("engine", type=Path)
    parser.add_argument("reference", type=Path)
    parser.add_argument("--depth", type=int, default=17)
    args = parser.parse_args()
    if args.depth < 1:
        parser.error("--depth must be positive")
    ours = root_visits(args.engine, args.depth, "")
    options = "setoption name Threads value 1\nsetoption name Hash value 1\nsetoption name MultiPV value 1\n"
    theirs = root_visits(args.reference, args.depth, options)

    first = None
    for d in range(1, args.depth + 1):
        if d == args.depth:
            print(f"Depth {d}       Learning engine             Native reference")
            print("            #  move    nodes  score      #  move    nodes  score")
        for i, (left, right) in enumerate(zip_longest(ours[d], theirs[d]), 1):
            if left != right and first is None:
                first = (d, i, left, right)
            if d == args.depth:
                print(f"          {describe(left):24}    {describe(right)}")
    if first is None:
        print(f"All root visits match through depth {args.depth}.")
    else:
        d, i, left, right = first
        print(f"First different root visit: depth {d}, visit {i}.")
        print(f"Learning:  {describe(left)}\nReference: {describe(right)}")


if __name__ == "__main__":
    main()
