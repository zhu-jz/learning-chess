"""Show how many nodes each starting move used, including aspiration retries."""

import argparse
from dataclasses import dataclass
from itertools import zip_longest
from pathlib import Path
from tempfile import TemporaryFile
from typing import Optional

from compare_fixed_depth import search_iterations


@dataclass
class MoveVisit:
    number: int
    move: str
    nodes: int
    score: int
    pv_nodes: Optional[int] = None


def root_visits(engine, depth, options):
    # Keep stderr in a file so a full trace cannot block the UCI stdout pipe.
    with TemporaryFile(mode="w+", encoding="utf-8") as trace:
        _, reports = search_iterations([str(engine.resolve())], "startpos", depth,
                                       options, 600, stderr=trace)
        trace.seek(0)
        visits = {d: [] for d in range(1, depth + 1)}
        total = 0
        replies = {}
        pending = []
        last_reply_end = 0
        pv_start = None
        for line in trace:
            if line.startswith("reply-pv "):
                pv_start = int(line.split()[1])
                continue
            if not line.startswith(("root-move ", "reply-move ")):
                continue
            kind, iteration, number, move, before, after, score = line.split()
            d, start, end = int(iteration), int(before), int(after)
            if end <= start or start < total:
                raise ValueError(f"{engine}: unexpected node interval in {line.strip()}")
            row = MoveVisit(int(number), move, end - start, int(score))
            if kind == "reply-move":
                if start < last_reply_end:
                    raise ValueError(f"{engine}: overlapping replies in {line.strip()}")
                if pv_start is not None:
                    if not start < pv_start <= end:
                        raise ValueError(f"{engine}: PV re-search outside its reply interval")
                    row.pv_nodes = end - pv_start
                    pv_start = None
                pending.append(row)
                last_reply_end = end
                continue
            if start != total or end < last_reply_end or pv_start is not None:
                raise ValueError(f"{engine}: unexpected root interval in {line.strip()}")
            visits[d].append(row)
            # Each reply finishes before the root move that contains it.
            replies[d, len(visits[d])] = pending
            pending = []
            total = end
        if pending or pv_start is not None:
            raise ValueError(f"{engine}: reply trace ended before its root move")

    # The root visits must account for the cumulative UCI count at every depth.
    total = 0
    for d, rows in visits.items():
        total += sum(row.nodes for row in rows)
        if not rows or total != reports[d].nodes:
            raise ValueError(f"{engine}: root trace does not account for depth {d}. Check the trace build.")
    return visits, replies


def describe(row):
    if row is None:
        return ""
    return f"{row.number:2}  {row.move}  {row.nodes:7,}  {row.score:5}"


def compare_replies(left, right, ours, theirs):
    print(f"Replies to {left.move} (internal scores from Black's side)")
    print("        Learning engine             Native reference")
    print("   #  move    nodes  score      #  move    nodes  score")
    first = None
    for number, (a, b) in enumerate(zip_longest(ours, theirs), 1):
        print(f"  {describe(a):24}    {describe(b)}")
        if first is None and a != b:
            first = number
    # Playing the root move itself costs one node. Some searches can also
    # return before their reply loop, or spend nodes on pruning probes.
    print("Nodes outside completed replies (learning / reference):",
          left.nodes - sum(row.nodes for row in ours), "/",
          right.nodes - sum(row.nodes for row in theirs))
    if first is not None:
        print(f"First differing completed reply: visit {first}.")
        for name, rows in (("Learning", ours), ("Reference", theirs)):
            if first <= len(rows):
                row = rows[first - 1]
                if row.pv_nodes is not None:
                    print(f"{name} {row.move}: {row.nodes - row.pv_nodes:,} nodes before the PV "
                          f"re-search, {row.pv_nodes:,} during it.")
    elif ours:
        print("All completed replies match.")
    else:
        print("Neither trace recorded a completed reply. Check the trace builds.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("engine", type=Path)
    parser.add_argument("reference", type=Path)
    parser.add_argument("--depth", type=int, default=17)
    parser.add_argument("--replies", action="store_true",
                        help="show Black's replies inside the first differing root visit")
    args = parser.parse_args()
    if args.depth < 1:
        parser.error("--depth must be positive")
    ours, our_replies = root_visits(args.engine, args.depth, "")
    options = "setoption name Threads value 1\nsetoption name Hash value 1\nsetoption name MultiPV value 1\n"
    theirs, their_replies = root_visits(args.reference, args.depth, options)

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
        if args.replies:
            if left and right and left.move == right.move:
                compare_replies(left, right, our_replies[d, i], their_replies[d, i])
            else:
                print("The engines reached different root moves at this visit.")


if __name__ == "__main__":
    main()
