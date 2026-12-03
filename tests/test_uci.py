"""Exercise the engine as a GUI would, without third-party packages."""

from pathlib import Path
from queue import Empty, Queue
import subprocess
import sys
from threading import Thread
import unittest


from see_cases import SEE_CASES


ENGINE = Path(sys.argv.pop(1)).resolve()
TIMEOUT = 5

START_FEN = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"
START_POSITION = """\
8 r n b q k b n r
7 p p p p p p p p
6 . . . . . . . .
5 . . . . . . . .
4 . . . . . . . .
3 . . . . . . . .
2 P P P P P P P P
1 R N B Q K B N R
  a b c d e f g h
Side to move: White
Castling: KQkq
En passant: -
Halfmove clock: 0
Fullmove number: 1""".splitlines()

SAMPLE_FEN = "r3k2r/8/8/3pP3/8/8/8/R3K2R w Kq d6 17 42"
SAMPLE_POSITION = """\
8 r . . . k . . r
7 . . . . . . . .
6 . . . . . . . .
5 . . . p P . . .
4 . . . . . . . .
3 . . . . . . . .
2 . . . . . . . .
1 R . . . K . . R
  a b c d e f g h
Side to move: White
Castling: Kq
En passant: d6
Halfmove clock: 17
Fullmove number: 42""".splitlines()


def fen_with_pieces(pieces, side="w", en_passant="-", castling="-"):
    """Build small attack fixtures from a mapping such as {"d4": "N"}."""
    rows = []
    for rank in "87654321":
        row = ""
        empty = 0
        for file in "abcdefgh":
            piece = pieces.get(file + rank)
            if piece is None:
                empty += 1
            else:
                if empty:
                    row += str(empty)
                    empty = 0
                row += piece
        if empty:
            row += str(empty)
        rows.append(row)
    return "/".join(rows) + f" {side} {castling} {en_passant} 0 1"


class UciTests(unittest.TestCase):
    def setUp(self):
        self.engine = subprocess.Popen(
            [str(ENGINE)],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            encoding="ascii",
        )
        self.output = Queue()
        # Reading on a separate thread lets a missing flush fail with a timeout
        # instead of hanging the test forever, including on Windows pipes.
        self.reader = Thread(target=self.read_output, daemon=True)
        self.reader.start()

    def read_output(self):
        for line in self.engine.stdout:
            self.output.put(line.rstrip("\r\n"))
        self.output.put(None)

    def tearDown(self):
        if self.engine.poll() is None:
            self.engine.kill()
        self.engine.wait(timeout=TIMEOUT)
        self.reader.join(timeout=TIMEOUT)
        self.engine.stdin.close()
        self.engine.stdout.close()
        self.engine.stderr.close()

    def send(self, commands):
        self.engine.stdin.write(commands)
        self.engine.stdin.flush()

    def expect(self, expected, timeout=TIMEOUT):
        try:
            actual = self.output.get(timeout=timeout)
        except Empty:
            self.fail(f"Timed out waiting for {expected!r}")
        self.assertEqual(actual, expected)

    def expect_exit(self):
        self.assertEqual(self.engine.wait(timeout=TIMEOUT), 0)
        self.expect(None)
        self.assertEqual(self.engine.stderr.read(), "")

    def expect_position(self, expected):
        self.send("d\nisready\n")
        for line in expected:
            self.expect(line)
        self.expect("readyok")

    def expect_state(self, pieces, side="w", castling="-", en_passant="-", halfmove=0, fullmove=1):
        rows = [rank + " " + " ".join(pieces.get(file + rank, ".") for file in "abcdefgh")
                for rank in "87654321"]
        rows += ["  a b c d e f g h", "Side to move: " + ("White" if side == "w" else "Black"),
                 "Castling: " + castling, "En passant: " + en_passant,
                 f"Halfmove clock: {halfmove}", f"Fullmove number: {fullmove}"]
        self.expect_position(rows)

    def expect_attack(self, square, color, expected):
        self.send(f"attacked {square} {color}\n")
        answer = "yes" if expected else "no"
        self.expect(f"info string attacked {square} {color} {answer}")

    def expect_check(self, color, expected):
        self.send(f"check {color}\n")
        answer = "yes" if expected else "no"
        self.expect(f"info string check {color} {answer}")

    def expect_perft(self, depth, nodes):
        self.send(f"perft {depth}\n")
        self.expect(f"info string perft depth {depth} nodes {nodes}", timeout=60)
        self.send("isready\n")
        self.expect("readyok")

    def expect_eval(self, score):
        self.send("eval\n")
        self.expect(f"info string eval material cp {score}")

    def read_search_info(self, depth, seldepth=None):
        try:
            line = self.output.get(timeout=60)
        except Empty:
            self.fail("Timed out waiting for search")
        self.assertIsNotNone(line)
        self.assertRegex(line, rf"^info depth {depth} seldepth [0-9]+ score (cp|mate) -?[0-9]+ nodes [0-9]+"
                              r"( pv( [a-h][1-8][a-h][1-8][nbrq]?)+)?$")
        words = line.split()
        selective_depth = int(words[4])
        pv = words[11:]
        # UCI counts the root as level one. A line holds one move per ply.
        self.assertLessEqual(selective_depth, 129)
        self.assertLessEqual(len(pv), 128)
        if seldepth is not None:
            self.assertEqual(selective_depth, seldepth)
        return words[6], int(words[7]), int(words[9]), pv

    def expect_search(self, depth, kind, score, bestmove, nodes=None):
        self.send(f"go depth {depth}\n")
        previous_nodes = 0
        for current_depth in range(1, depth + 1):
            actual_kind, actual_score, actual_nodes, pv = self.read_search_info(current_depth)
            if bestmove == "0000":
                self.assertEqual(actual_nodes, 0)
            else:
                self.assertGreater(actual_nodes, previous_nodes)
            previous_nodes = actual_nodes
            self.assertEqual(bool(pv), bestmove != "0000")
        self.assertEqual((actual_kind, actual_score), (kind, score))
        if nodes is not None:
            self.assertEqual(actual_nodes, nodes)
        if pv:
            self.assertEqual(pv[0], bestmove)
        self.expect("bestmove " + bestmove)
        self.send("isready\n")
        self.expect("readyok")
        return actual_nodes

    def read_moves(self):
        self.send("moves\n")
        try:
            line = self.output.get(timeout=TIMEOUT)
        except Empty:
            self.fail("Timed out waiting for moves")
        self.assertIsNotNone(line)
        words = line.split()
        self.assertEqual(words[:4], ["info", "string", "moves", "legal"])
        moves = words[4:]
        self.assertEqual(len(moves), len(set(moves)), "Duplicate moves")
        return moves

    def expect_pawn_moves_both_colors(self, pieces, source, targets, en_passant="-"):
        # Reflect ranks and exchange colors to exercise the same rule for Black.
        def reflect(square):
            return square[0] + str(9 - int(square[1])) + square[2:]

        for side in ["w", "b"]:
            board = pieces
            start = source
            target_square = en_passant
            destinations = targets.split()
            if side == "b":
                board = {reflect(square): piece.swapcase() for square, piece in pieces.items()}
                start = reflect(source)
                destinations = [reflect(square) for square in destinations]
                if en_passant != "-":
                    target_square = reflect(en_passant)
            with self.subTest(side=side, pieces=board, source=start):
                self.send("position fen " + fen_with_pieces(board, side, target_square) + "\n")
                actual = [move for move in self.read_moves() if move[:2] == start]
                self.assertCountEqual(actual, [start + square for square in destinations])

    def test_handshake_while_input_stays_open(self):
        self.send("uci\n")
        self.expect("id name Learning Chess")
        self.expect("id author Learning Chess contributors")
        self.expect("uciok")
        for _ in range(2):
            self.send("isready\n")
            self.expect("readyok")
        self.assertIsNone(self.engine.poll())
        self.send("quit\n")
        self.expect_exit()

    def test_whitespace_and_unknown_commands(self):
        self.send("\n \t\r\nunknown\nisready_extra\n \tisready \t\r\n")
        self.expect("readyok")
        self.send("quit\nisready\n")
        self.expect_exit()

    def test_starting_board(self):
        for _ in range(2):
            self.expect_position(START_POSITION)
        self.send("quit\n")
        self.expect_exit()

    def test_fen_and_startpos_reset(self):
        self.send("position fen " + START_FEN + "\n")
        self.expect_position(START_POSITION)
        self.send(" \tposition\tfen " + SAMPLE_FEN + " \r\n")
        self.expect_position(SAMPLE_POSITION)
        self.send("position startpos\n")
        self.expect_position(START_POSITION)
        self.send("quit\n")
        self.expect_exit()

    def test_position_key(self):
        # Raw position keys from the reference, before its table-clock adjustment.
        castles = "fen r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1"
        pinned = "fen 4r2k/8/8/3pP3/8/8/8/4K3 w -"
        for position, key in [
                ("startpos", "8f8f01d4562f59fb"),
                ("startpos moves g1f3 g8f6 f3g1 f6g8", "8f8f01d4562f59fb"),
                ("startpos moves e2e4", "b46022469e3dd31b"),
                ("fen rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq - 17 42",
                 "b46022469e3dd31b"),
                ("startpos moves e2e4 d7d5 e4d5", "06b960aabfbb9995"),
                (castles + " moves e1g1", "d5e2ad9d9aca275a"),
                (castles + " moves e1g1 e8c8", "021bbe5aa02e36bf"),
                (pinned + " d6 0 1", "aa1c0cc13e6544fb"),
                (pinned + " - 0 1", "c6f337d2231098b9"),
                ("fen 7k/8/8/3pP3/8/8/8/K7 w - d6 0 1 moves e5d6", "b056171256e69970"),
                ("fen 8/k1P5/2K5/8/8/8/8/8 w - - 0 1 moves c7c8r", "82deba6a8ab39758"),
                ("fen 7k/8/8/8/8/8/1p6/R6K b - - 0 1 moves b2a1q", "576d311002e6d55a")]:
            with self.subTest(position=position):
                self.send("position " + position + "\nkey\n")
                self.expect("info string key " + key)
        self.send("key extra\nquit\n")
        self.expect("info string Invalid key command")
        self.expect_exit()

    def test_en_passant_without_available_capture(self):
        self.send("position fen rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/"
                  "RNBQKBNR b KQkq e3 0 1\n")
        expected = START_POSITION.copy()
        expected[4] = "4 . . . . P . . ."
        expected[6] = "2 P P P P . P P P"
        expected[9] = "Side to move: Black"
        expected[11] = "En passant: e3"
        self.expect_position(expected)
        self.send("quit\n")
        self.expect_exit()

    def test_missing_rights_and_large_counters(self):
        self.send("position fen " + SAMPLE_FEN + "\n")
        self.expect_position(SAMPLE_POSITION)
        self.send("position fen r3k2r/8/8/3pP3/8/8/8/R3K2R "
                  "b - - 2147483647 2147483647\n")
        expected = SAMPLE_POSITION[:9] + [
            "Side to move: Black", "Castling: -", "En passant: -",
            "Halfmove clock: 2147483647", "Fullmove number: 2147483647",
        ]
        self.expect_position(expected)
        self.send("quit\n")
        self.expect_exit()

    def test_invalid_positions_leave_previous_position_unchanged(self):
        self.send("position fen " + SAMPLE_FEN + "\n")
        self.expect_position(SAMPLE_POSITION)
        commands = ["position", "position unknown", "position fen",
                    "position startpos extra", "position fen " + SAMPLE_FEN + " extra"]
        fields = SAMPLE_FEN.split()
        for count in range(1, 6):
            commands.append("position fen " + " ".join(fields[:count]))
        invalid_fields = {
            0: ["8/8/8/8/8/8/8", "8/8/8/8/8/8/8/8/8",
                "9/8/8/8/8/8/8/8", "7/8/8/8/8/8/8/8",
                "8P/8/8/8/8/8/8/8", "44/8/8/8/8/8/8/8",
                "x7/8/8/8/8/8/8/8", "8//8/8/8/8/8/8",
                "8/8/8/8/8/8/8/8/", "/8/8/8/8/8/8/8/8"],
            1: ["W", "white", "-"],
            2: ["KK", "qK", "K-", "A"],
            3: ["d3", "d4", "i6", "D6", "d66", "d"],
            4: ["-1", "+1", "1x", "2147483648", "9" * 50],
            5: ["0", "-1", "1x", "2147483648"],
        }
        for index, values in invalid_fields.items():
            for value in values:
                invalid = fields.copy()
                invalid[index] = value
                commands.append("position fen " + " ".join(invalid))
        for command in commands:
            with self.subTest(command=command):
                self.send(command + "\n")
                self.expect("info string Invalid position command")
                self.expect_position(SAMPLE_POSITION)
        self.send("quit\n")
        self.expect_exit()

    def test_invalid_move_lists_leave_previous_position_unchanged(self):
        self.send("position fen " + SAMPLE_FEN + "\n")
        self.expect_position(SAMPLE_POSITION)
        cases = [("position startpos moves e2e5", "e2e5"),
                 ("position startpos moves e2e4 e7e5 g1g3", "g1g3"),
                 ("position startpos moves e2e4 e2e3", "e2e3"),
                 ("position startpos moves e2e4 garbage", "garbage"),
                 ("position startpos moves E2E4", "E2E4"),
                 ("position startpos moves e2e4q", "e2e4q"),
                 ("position startpos moves 0000", "0000"),
                 ("position fen 8/8/8/8/8/8/4P3/8 w - - 0 1 moves e2e3", "e2e3")]
        for token in ["e7e8", "e7e8k", "e7e8p", "e7e8Q"]:
            cases.append(("position fen 7k/4P3/8/8/8/8/8/7K w - - 0 1 moves " + token, token))
        for command, invalid in cases:
            self.send(command + "\n")
            self.expect("info string Cannot play move " + invalid)
            self.expect_position(SAMPLE_POSITION)
        self.send("quit\n")
        self.expect_exit()

    def test_apply_opening_sequence_and_reset(self):
        self.send("position startpos moves e2e4 e7e5 g1f3 b8c6 f1b5\n")
        self.expect_position([
            "8 r . b q k b n r", "7 p p p p . p p p", "6 . . n . . . . .",
            "5 . B . . p . . .", "4 . . . . P . . .", "3 . . . . . N . .",
            "2 P P P P . P P P", "1 R N B Q K . . R", "  a b c d e f g h",
            "Side to move: Black", "Castling: KQkq", "En passant: -",
            "Halfmove clock: 3", "Fullmove number: 3",
        ])
        self.send("position startpos moves d2d4\n")
        expected = START_POSITION.copy()
        expected[4] = "4 . . . P . . . ."
        expected[6] = "2 P P P . P P P P"
        expected[9] = "Side to move: Black"
        expected[11] = "En passant: d3"
        self.expect_position(expected)
        self.send("position startpos moves\n")
        self.expect_position(START_POSITION)
        self.send("quit\n")
        self.expect_exit()

    def test_apply_captures_and_en_passant_lifetime(self):
        self.send("position fen 7k/3p4/8/4P3/8/8/8/7K b - - 9 12 moves d7d5\n")
        self.expect_state({"h1": "K", "h8": "k", "e5": "P", "d5": "p"},
                          en_passant="d6", fullmove=13)
        self.assertIn("e5d6", self.read_moves())
        self.send("position fen 7k/3p4/8/4P3/8/8/8/7K b - - 9 12 moves d7d5 e5d6\n")
        self.expect_state({"h1": "K", "h8": "k", "d6": "P"}, side="b", fullmove=13)
        self.send("position fen 7k/8/8/8/4p3/8/3P4/K7 w - - 9 12 moves d2d4 e4d3\n")
        self.expect_state({"a1": "K", "h8": "k", "d3": "p"}, fullmove=13)
        self.send("position fen 7k/8/8/3pP3/8/8/8/7K w - d6 0 1 moves h1g1 h8g8\n")
        self.expect_state({"g1": "K", "g8": "k", "e5": "P", "d5": "p"}, halfmove=2, fullmove=2)
        self.assertNotIn("e5d6", self.read_moves())
        # A non-pawn capture resets the clock and removes the captured piece.
        self.send("position fen 7k/8/8/8/8/2n5/8/KN6 w - - 9 12 moves b1c3\n")
        self.expect_state({"a1": "K", "h8": "k", "c3": "N"}, side="b", fullmove=12)
        self.send("quit\n")
        self.expect_exit()

    def test_apply_all_castles(self):
        base = {"a1": "R", "e1": "K", "h1": "R", "a8": "r", "e8": "k", "h8": "r"}
        for side, token, rook_from, rook_to, rights, next_side, number in [
            ("w", "e1g1", "h1", "f1", "kq", "b", 42),
            ("w", "e1c1", "a1", "d1", "kq", "b", 42),
            ("b", "e8g8", "h8", "f8", "KQ", "w", 43),
            ("b", "e8c8", "a8", "d8", "KQ", "w", 43),
        ]:
            self.send(f"position fen r3k2r/8/8/8/8/8/8/R3K2R {side} KQkq - 17 42 moves {token}\n")
            expected = base.copy()
            expected[token[2:]] = expected.pop(token[:2])
            expected[rook_to] = expected.pop(rook_from)
            self.expect_state(expected, next_side, rights, halfmove=18, fullmove=number)
        self.send("quit\n")
        self.expect_exit()

    def test_castling_rights_do_not_return_and_captures_remove_them(self):
        fen = "r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1"
        base = {"a1": "R", "e1": "K", "h1": "R", "a8": "r", "e8": "k", "h8": "r"}
        self.send("position fen " + fen + " moves h1h2 h8h7 h2h1 h7h8\n")
        self.expect_state(base, castling="Qq", halfmove=4, fullmove=3)
        self.send("position fen " + fen + " moves e1e2 e8e7 e2e1 e7e8\n")
        self.expect_state(base, halfmove=4, fullmove=3)
        self.send("position fen " + fen + " moves a1a8\n")
        expected = base.copy()
        expected["a8"] = expected.pop("a1")
        self.expect_state(expected, side="b", castling="Kk")
        self.send("position fen " + fen.replace(" w ", " b ") + " moves h8h1\n")
        expected = base.copy()
        expected["h1"] = expected.pop("h8")
        self.expect_state(expected, castling="Qq", fullmove=2)
        # Promotion capture of a home rook also removes its castling right.
        self.send("position fen r3k2r/8/8/8/8/8/6p1/R3K2R b KQkq - 9 12 moves g2h1q\n")
        expected = base.copy()
        expected["h1"] = "q"
        self.expect_state(expected, castling="Qkq", fullmove=13)
        self.send("quit\n")
        self.expect_exit()

    def test_apply_all_promotion_pieces_for_both_colors(self):
        for side in ["w", "b"]:
            for destination in ["e8", "d8"]:
                for suffix in "nbrq":
                    board = {"h1": "K", "h8": "k", "e7": "P", "d8": "r"}
                    source = "e7"
                    target = destination
                    promoted = suffix.upper()
                    if side == "b":
                        board = {sq[0] + str(9 - int(sq[1])): pc.swapcase() for sq, pc in board.items()}
                        source = "e2"
                        target = destination[0] + "1"
                        promoted = suffix
                    self.send("position fen " + fen_with_pieces(board, side)
                              + " moves " + source + target + suffix + "\n")
                    del board[source]
                    board[target] = promoted
                    self.expect_state(board, side="b" if side == "w" else "w",
                                      fullmove=1 if side == "w" else 2)
        self.send("quit\n")
        self.expect_exit()

    def test_move_counter_limits_are_checked_before_changes(self):
        self.send("position fen " + SAMPLE_FEN + "\n")
        for fen, token in [(START_FEN.replace("0 1", "2147483647 1"), "g1f3"),
                           (START_FEN.replace(" w ", " b ").replace("0 1", "0 2147483647"), "e7e5")]:
            self.send("position fen " + fen + " moves " + token + "\n")
            self.expect("info string Cannot play move " + token)
            self.expect_position(SAMPLE_POSITION)
        self.send("position fen " + START_FEN.replace("0 1", "2147483647 2147483647") + " moves e2e4\n")
        expected = START_POSITION.copy()
        expected[4] = "4 . . . . P . . ."
        expected[6] = "2 P P P P . P P P"
        expected[9] = "Side to move: Black"
        expected[11] = "En passant: e3"
        expected[13] = "Fullmove number: 2147483647"
        self.expect_position(expected)
        self.send("quit\n")
        self.expect_exit()

    def test_piece_attack_patterns(self):
        diagonal = "a1 b2 c3 e5 f6 g7 h8 a7 b6 c5 e3 f2 g1"
        straight = "a4 b4 c4 e4 f4 g4 h4 d1 d2 d3 d5 d6 d7 d8"
        cases = [
            ("P", "d4", "c5 e5"),
            ("p", "d4", "c3 e3"),
            ("N", "d4", "b3 b5 c2 c6 e2 e6 f3 f5"),
            ("B", "d4", diagonal),
            ("R", "d4", straight),
            ("Q", "d4", diagonal + " " + straight),
            ("K", "d4", "c3 d3 e3 c4 e4 c5 d5 e5"),
            ("N", "h1", "f2 g3"),
            ("B", "h1", "g2 f3 e4 d5 c6 b7 a8"),
            ("R", "h1", "a1 b1 c1 d1 e1 f1 g1 h2 h3 h4 h5 h6 h7 h8"),
            ("Q", "h1", "a1 b1 c1 d1 e1 f1 g1 h2 h3 h4 h5 h6 h7 h8 "
                         "g2 f3 e4 d5 c6 b7 a8"),
            ("K", "h1", "g1 g2 h2"),
            ("P", "a2", "b3"), ("P", "h2", "g3"),
            ("p", "a7", "b6"), ("p", "h7", "g6"),
            ("P", "a8", ""), ("p", "h1", ""),
        ]
        # Non-pawn attacks have the same geometry for both colors.
        cases += [(piece.lower(), square, targets)
                  for piece, square, targets in cases if piece in "NBRQK"]
        for piece, source, targets in cases:
            with self.subTest(piece=piece, source=source):
                self.send("position fen " + fen_with_pieces({source: piece}) + "\n")
                color = "white" if piece.isupper() else "black"
                other = "black" if color == "white" else "white"
                expected = set(targets.split())
                for rank in "12345678":
                    for file in "abcdefgh":
                        square = file + rank
                        self.expect_attack(square, color, square in expected)
                self.expect_attack(source, other, False)
        self.send("quit\n")
        self.expect_exit()

    def test_sliding_attacks_stop_at_first_piece(self):
        # Each row gives a square before the blocker, the blocker, and beyond.
        rays = [("d5", "d6", "d7"), ("d3", "d2", "d1"),
                ("e4", "f4", "g4"), ("c4", "b4", "a4"),
                ("e5", "f6", "g7"), ("c5", "b6", "a7"),
                ("e3", "f2", "g1"), ("c3", "b2", "a1")]
        for queen, color in [("Q", "white"), ("q", "black")]:
            for blocker in ["N", "n"]:
                for before, occupied, beyond in rays:
                    with self.subTest(queen=queen, blocker=blocker, square=occupied):
                        fen = fen_with_pieces({"d4": queen, occupied: blocker})
                        self.send("position fen " + fen + "\n")
                        self.expect_attack(before, color, True)
                        self.expect_attack(occupied, color, True)
                        self.expect_attack(beyond, color, False)
        self.send("quit\n")
        self.expect_exit()

    def test_knight_jumps_and_pinned_pieces_still_attack(self):
        self.send("position fen 8/8/8/8/8/8/PP6/NP6 w - - 0 1\n")
        self.expect_attack("b3", "white", True)
        self.expect_attack("c2", "white", True)
        self.send("position fen k3r3/8/8/8/8/8/4N3/4K3 w - - 0 1\n")
        self.expect_attack("f4", "white", True)
        self.expect_attack("e1", "black", False)
        self.expect_attack("e2", "black", True)
        # Kings attack adjacent squares even when moving there would be illegal.
        self.send("position fen 8/8/8/8/8/4k3/8/4K3 b - - 0 1\n")
        self.expect_attack("e2", "white", True)
        self.expect_attack("e2", "black", True)
        self.send("quit\n")
        self.expect_exit()

    def test_attack_commands_preserve_position(self):
        self.send("position fen " + SAMPLE_FEN + "\n")
        self.send(" \tattacked\td6\twhite \r\n")
        self.expect("info string attacked d6 white yes")
        self.expect_attack("d6", "black", False)
        for command in ["attacked", "attacked e4", "attacked e4 red",
                        "attacked a0 white", "attacked a9 white",
                        "attacked i4 white", "attacked E4 white",
                        "attacked e44 white", "attacked e white",
                        "attacked e4 white extra"]:
            with self.subTest(command=command):
                self.send(command + "\n")
                self.expect("info string Invalid attacked command")
        self.expect_position(SAMPLE_POSITION)
        self.send("quit\n")
        self.expect_exit()

    def test_check_by_each_piece_and_color(self):
        self.expect_check("white", False)
        self.expect_check("black", False)
        cases = [
            ("white", {"e4": "K", "a8": "k"},
             [("d5", "p"), ("f6", "n"), ("b7", "b"), ("e7", "r"), ("h4", "q")]),
            ("black", {"e5": "k", "a1": "K"},
             [("d4", "P"), ("f3", "N"), ("b2", "B"), ("e2", "R"), ("h5", "Q")]),
        ]
        for color, kings, attackers in cases:
            for square, piece in attackers:
                for side in ["w", "b"]:
                    with self.subTest(color=color, attacker=piece, turn=side):
                        pieces = kings.copy()
                        pieces[square] = piece
                        self.send("position fen " + fen_with_pieces(pieces, side) + "\n")
                        self.expect_check(color, True)
        # Adjacent kings attack one another, even in this illegal position.
        self.send("position fen " + fen_with_pieces({"e4": "K", "e5": "k"}) + "\n")
        self.expect_check("white", True)
        self.expect_check("black", True)
        self.send("quit\n")
        self.expect_exit()

    def test_check_with_blockers_and_pinned_attacker(self):
        for blocker in ["N", "n"]:
            pieces = {"e1": "K", "a8": "k", "e8": "r", "e2": blocker}
            self.send("position fen " + fen_with_pieces(pieces) + "\n")
            self.expect_check("white", False)
        # A friendly rook defending the king's square is not an enemy attack.
        self.send("position fen " + fen_with_pieces({"e1": "K", "e8": "R", "a8": "k"}) + "\n")
        self.expect_check("white", False)
        # The black knight is pinned to its king, but still attacks f4.
        pieces = {"f4": "K", "e1": "R", "e2": "n", "e8": "k"}
        self.send("position fen " + fen_with_pieces(pieces) + "\n")
        self.expect_check("white", True)
        self.expect_check("black", False)
        self.send("quit\n")
        self.expect_exit()

    def test_check_requires_exactly_one_requested_king(self):
        cases = [({}, "white"), ({}, "black"),
                 ({"a1": "K", "h1": "K", "a8": "k"}, "white"),
                 ({"a8": "k", "h8": "k", "a1": "K"}, "black")]
        for pieces, color in cases:
            with self.subTest(pieces=pieces, color=color):
                self.send("position fen " + fen_with_pieces(pieces) + "\n")
                self.send(f"check {color}\n")
                self.expect(f"info string Cannot check {color}: expected exactly one king")
        # Inspection of one king is allowed in an otherwise incomplete fixture.
        for piece, color in [("K", "white"), ("k", "black")]:
            for square in ["a1", "h8"]:
                self.send("position fen " + fen_with_pieces({square: piece}) + "\n")
                self.expect_check(color, False)
        self.send("quit\n")
        self.expect_exit()

    def test_check_commands_preserve_position(self):
        self.send("position fen " + SAMPLE_FEN + "\n")
        self.send(" \tcheck\twhite \r\n")
        self.expect("info string check white no")
        self.expect_check("black", False)
        for command in ["check", "check red", "check White", "check white extra"]:
            self.send(command + "\n")
            self.expect("info string Invalid check command")
        self.expect_position(SAMPLE_POSITION)
        self.send("quit\n")
        self.expect_exit()

    def test_starting_moves_and_position_preservation(self):
        white_moves = ["b1a3", "b1c3", "g1f3", "g1h3"]
        black_moves = []
        for file in "abcdefgh":
            white_moves += [file + "2" + file + "3", file + "2" + file + "4"]
            black_moves += [file + "7" + file + "5", file + "7" + file + "6"]
        black_moves += ["b8a6", "b8c6", "g8f6", "g8h6"]
        for _ in range(2):
            self.assertEqual(self.read_moves(), white_moves)
            self.expect_position(START_POSITION)
        self.send("position fen " + START_FEN.replace(" w ", " b ") + "\n")
        self.assertEqual(self.read_moves(), black_moves)
        self.send("position fen " + SAMPLE_FEN + "\n")
        self.read_moves()
        self.expect_position(SAMPLE_POSITION)
        self.send("quit\n")
        self.expect_exit()

    def test_non_pawn_move_patterns(self):
        diagonal = "b2 c3 e5 f6 g7 h8 a7 b6 c5 e3 f2 g1"
        straight = "a4 b4 c4 e4 f4 g4 h4 d1 d2 d3 d5 d6 d7 d8"
        cases = [("N", "b3 b5 c2 c6 e2 e6 f3 f5"),
                 ("B", diagonal), ("R", straight), ("Q", diagonal + " " + straight)]
        for side in ["w", "b"]:
            for piece, targets in cases:
                with self.subTest(side=side, piece=piece):
                    pieces = {"a1": "K", "h7": "k", "d4": piece}
                    if side == "b":
                        pieces = {square: symbol.swapcase() for square, symbol in pieces.items()}
                    self.send("position fen " + fen_with_pieces(pieces, side) + "\n")
                    moves = self.read_moves()
                    self.assertCountEqual([move for move in moves if move[:2] == "d4"],
                                          ["d4" + square for square in targets.split()])
                    self.assertTrue(all(move[:2] in ["a1", "d4"] for move in moves))
        self.send("position fen " + fen_with_pieces({"a1": "K", "h8": "k"}) + "\n")
        self.assertCountEqual(self.read_moves(), ["a1b1", "a1a2", "a1b2"])
        self.send("quit\n")
        self.expect_exit()

    def test_move_captures_and_blockers(self):
        pieces = {"a1": "K", "h7": "k", "d4": "Q", "f4": "P", "d6": "p"}
        self.send("position fen " + fen_with_pieces(pieces) + "\n")
        moves = self.read_moves()
        for move in ["d4e4", "d4d5", "d4d6"]:
            self.assertIn(move, moves)
        for move in ["d4f4", "d4g4", "d4d7", "d4a1", "d4d4"]:
            self.assertNotIn(move, moves)
        # Even an otherwise invalid study position must never capture a king.
        self.send("position fen " + fen_with_pieces({"a1": "K", "h8": "k", "h1": "R"}) + "\n")
        self.assertNotIn("h1h8", self.read_moves())
        self.send("quit\n")
        self.expect_exit()

    def test_pinned_moves_and_check_evasions(self):
        king_moves = ["e1d1", "e1f1", "e1d2", "e1f2"]
        for piece in ["N", "R"]:
            self.send("position fen " + fen_with_pieces(
                {"e1": "K", "a8": "k", "e8": "r", "e2": piece}) + "\n")
            expected = king_moves.copy()
            if piece == "R":
                expected += ["e2e3", "e2e4", "e2e5", "e2e6", "e2e7", "e2e8"]
            self.assertCountEqual(self.read_moves(), expected)
        # The knight can interpose on either e2 or e4 to answer the rook check.
        self.send("position fen " + fen_with_pieces(
            {"e1": "K", "a8": "k", "e8": "r", "c3": "N"}) + "\n")
        self.assertCountEqual(self.read_moves(), king_moves + ["c3e2", "c3e4"])
        # Blocking just the bishop does not answer this double check.
        self.send("position fen " + fen_with_pieces(
            {"e1": "K", "a8": "k", "e8": "r", "b4": "b", "a2": "N"}) + "\n")
        self.assertCountEqual(self.read_moves(), ["e1d1", "e1f1", "e1f2"])
        # Capturing the checking knight removes its attack from the copied board.
        self.send("position fen " + fen_with_pieces(
            {"e2": "K", "a8": "k", "c3": "n", "b1": "N"}) + "\n")
        self.assertIn("b1c3", self.read_moves())
        self.send("quit\n")
        self.expect_exit()

    def test_king_safety_after_moving_or_capturing(self):
        for defended in [False, True]:
            pieces = {"e1": "K", "a8": "k", "e2": "r"}
            if defended:
                pieces["e8"] = "r"
            self.send("position fen " + fen_with_pieces(pieces) + "\n")
            self.assertEqual("e1e2" in self.read_moves(), not defended)
        # e1 currently blocks the rook's line to f1; moving the king uncovers it.
        self.send("position fen " + fen_with_pieces({"e1": "K", "h8": "k", "a1": "r"}) + "\n")
        self.assertNotIn("e1f1", self.read_moves())
        self.send("position fen " + fen_with_pieces({"e1": "K", "e3": "k"}) + "\n")
        self.assertCountEqual(self.read_moves(), ["e1d1", "e1f1"])
        # The pinned black knight still makes f5 unsafe for White's king.
        self.send("position fen " + fen_with_pieces(
            {"f4": "K", "e1": "R", "e7": "n", "e8": "k"}) + "\n")
        self.assertNotIn("f4f5", self.read_moves())
        self.send("quit\n")
        self.expect_exit()

    def test_moves_errors_and_pawn_only_mobility(self):
        for pieces in [{}, {"a1": "K"}, {"a8": "k"},
                       {"a1": "K", "b1": "K", "a8": "k"},
                       {"a8": "k", "b8": "k", "a1": "K"}]:
            self.send("position fen " + fen_with_pieces(pieces) + "\nmoves\n")
            self.expect("info string Cannot generate moves: expected exactly one king of each color")
        self.send("position startpos\nmoves extra\n")
        self.expect("info string Invalid moves command")
        self.expect_position(START_POSITION)
        self.send("position fen r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1\n")
        moves = self.read_moves()
        self.assertIn("e1g1", moves)
        self.assertIn("e1c1", moves)
        # The king has no moves, but the pawn can still advance.
        self.send("position fen 8/8/8/8/8/6k1/P4q2/7K w - - 0 1\n")
        self.assertEqual(self.read_moves(), ["a2a3", "a2a4"])
        self.send("quit\n")
        self.expect_exit()

    def test_pawn_advances_and_ordinary_captures(self):
        cases = [
            ({"e2": "P"}, "e2", "e3 e4"),
            ({"e2": "P", "e3": "N"}, "e2", ""),
            ({"e2": "P", "e3": "n"}, "e2", ""),
            ({"e2": "P", "e4": "N"}, "e2", "e3"),
            ({"e2": "P", "e4": "n"}, "e2", "e3"),
            ({"e2": "P", "d3": "n", "f3": "n"}, "e2", "d3 e3 f3 e4"),
            ({"e2": "P", "d3": "P", "f3": "P"}, "e2", "e3 e4"),
            ({"e2": "P", "e3": "n", "d3": "n", "f3": "n"}, "e2", "d3 f3"),
            ({"e4": "P"}, "e4", "e5"),
            ({"e5": "P", "d4": "n", "e4": "n", "f4": "n"}, "e5", "e6"),
        ]
        for pieces, source, targets in cases:
            board = {"h1": "K", "h8": "k"}
            board.update(pieces)
            self.expect_pawn_moves_both_colors(board, source, targets)
        self.send("quit\n")
        self.expect_exit()

    def test_pawn_edges_and_end_ranks(self):
        cases = [
            ({"a2": "P", "b3": "n", "h2": "n"}, "a2", "a3 a4 b3"),
            ({"h2": "P", "g3": "b", "a4": "n"}, "h2", "h3 h4 g3"),
            ({"e6": "P"}, "e6", "e7"),
            ({"a1": "P"}, "a1", ""),
            ({"a8": "P"}, "a8", ""),
        ]
        for pieces, source, targets in cases:
            board = {"h1": "K", "h8": "k"}
            board.update(pieces)
            self.expect_pawn_moves_both_colors(board, source, targets)
        # A pawn must not capture the opposing king, even in a study position.
        self.expect_pawn_moves_both_colors({"h1": "K", "d3": "k", "e2": "P"},
                                          "e2", "e3 e4")
        self.send("quit\n")
        self.expect_exit()

    def test_pawn_pins_and_check_evasions(self):
        cases = [
            # Advances keep the rook's line blocked; a diagonal capture opens it.
            ({"e1": "K", "a8": "k", "e8": "r", "e2": "P", "d3": "b"},
             "e2", "e3 e4"),
            # This diagonal pin permits capturing the bishop, but no advance.
            ({"c1": "K", "a8": "k", "e3": "b", "d2": "P"}, "d2", "e3"),
            # Only the final square must block check, not the square crossed.
            ({"e4": "K", "a8": "k", "a4": "r", "d2": "P"}, "d2", "d4"),
            ({"e3": "K", "a8": "k", "a3": "r", "d2": "P"}, "d2", "d3"),
            ({"e1": "K", "a8": "k", "d3": "n", "e2": "P"}, "e2", "d3"),
            ({"e1": "K", "a8": "k", "e8": "r", "a2": "P"}, "a2", ""),
        ]
        for board, source, targets in cases:
            self.expect_pawn_moves_both_colors(board, source, targets)
        self.send("quit\n")
        self.expect_exit()

    def test_promotion_choices_for_advances_and_captures(self):
        cases = [
            ({"h1": "K", "h8": "k", "e7": "P"}, "e7", ["e8"]),
            ({"h1": "K", "h8": "k", "e7": "P", "d8": "n", "f8": "n"},
             "e7", ["d8", "e8", "f8"]),
            ({"h1": "K", "h8": "k", "a7": "P", "b8": "n"}, "a7", ["a8", "b8"]),
            ({"a1": "K", "a8": "k", "h7": "P", "g8": "n"}, "h7", ["g8", "h8"]),
        ]
        for board, source, destinations in cases:
            targets = " ".join(square + piece for square in destinations for piece in "nbrq")
            self.expect_pawn_moves_both_colors(board, source, targets)
        self.send("quit\n")
        self.expect_exit()

    def test_promotion_blockers_and_king_capture_exclusion(self):
        cases = [
            ({"h1": "K", "h8": "k", "e7": "P", "e8": "n"}, "e7", ""),
            ({"h1": "K", "h8": "k", "e7": "P", "e8": "N", "d8": "B"}, "e7", ""),
            ({"h1": "K", "h8": "k", "e7": "P", "e8": "N", "d8": "n", "f8": "B"},
             "e7", "d8n d8b d8r d8q"),
            ({"h1": "K", "d8": "k", "e7": "P"}, "e7", "e8n e8b e8r e8q"),
        ]
        for board, source, targets in cases:
            self.expect_pawn_moves_both_colors(board, source, targets)
        self.send("quit\n")
        self.expect_exit()

    def test_promotions_respect_king_safety(self):
        cases = [
            # Capturing the rook is the only pawn move that answers its check.
            ({"e1": "K", "a8": "k", "e8": "r", "d7": "P"}, "d7", "e8n e8b e8r e8q"),
            # Each promotion blocks the checking rook's line along rank 8.
            ({"a8": "K", "h6": "k", "h8": "r", "e7": "P"}, "e7", "e8n e8b e8r e8q"),
            # Capturing on d8 would expose the king to the rook on e8.
            ({"e1": "K", "a8": "k", "e8": "r", "e7": "P", "d8": "n"}, "e7", ""),
        ]
        for board, source, targets in cases:
            self.expect_pawn_moves_both_colors(board, source, targets)
        self.send("quit\n")
        self.expect_exit()

    def test_promotions_preserve_position_and_print_suffixes(self):
        self.send("position fen 7k/4P3/8/8/8/8/8/7K w - - 9 12\n")
        expected = ["h1g1", "h1g2", "h1h2", "e7e8n", "e7e8b", "e7e8r", "e7e8q"]
        for _ in range(2):
            self.assertEqual(self.read_moves(), expected)
            self.expect_position([
                "8 . . . . . . . k", "7 . . . . P . . .",
                "6 . . . . . . . .", "5 . . . . . . . .",
                "4 . . . . . . . .", "3 . . . . . . . .",
                "2 . . . . . . . .", "1 . . . . . . . K",
                "  a b c d e f g h", "Side to move: White", "Castling: -",
                "En passant: -", "Halfmove clock: 9", "Fullmove number: 12",
            ])
        self.send("quit\n")
        self.expect_exit()

    def test_en_passant_captures_and_position_preservation(self):
        cases = [(SAMPLE_FEN, "e5", ["e5d6", "e5e6"]),
                 ("r3k2r/8/8/8/3Pp3/8/8/R3K2R b Kq d3 0 42", "e4", ["e4d3", "e4e3"])]
        for fen, source, expected in cases:
            self.send("position fen " + fen + "\n")
            self.assertEqual([move for move in self.read_moves() if move[:2] == source],
                             expected)
        self.send("position fen " + SAMPLE_FEN + "\n")
        for _ in range(2):
            self.assertIn("e5d6", self.read_moves())
            self.expect_position(SAMPLE_POSITION)
        # Reloading the same board without the target removes the capture.
        self.send("position fen " + SAMPLE_FEN.replace(" d6 ", " - ") + "\n")
        self.assertNotIn("e5d6", self.read_moves())
        self.send("quit\n")
        self.expect_exit()

    def test_en_passant_from_both_sides_and_board_edges(self):
        board = {"h1": "K", "h8": "k", "c5": "P", "e5": "P", "d5": "p"}
        self.expect_pawn_moves_both_colors(board, "c5", "c6 d6", "d6")
        self.expect_pawn_moves_both_colors(board, "e5", "d6 e6", "d6")
        self.expect_pawn_moves_both_colors(
            {"h1": "K", "h8": "k", "a5": "P", "b5": "p"}, "a5", "a6 b6", "b6")
        self.expect_pawn_moves_both_colors(
            {"a1": "K", "a8": "k", "h5": "P", "g5": "p"}, "h5", "g6 h6", "g6")
        # A neighboring array index across the board edge is not a neighbor file.
        self.expect_pawn_moves_both_colors(
            {"a1": "K", "a8": "k", "h5": "P", "a5": "p"}, "h5", "h6", "a6")
        self.send("quit\n")
        self.expect_exit()

    def test_en_passant_requires_a_matching_board(self):
        cases = [
            ({"e5": "P"}, "e5", "e6", "d6"),
            ({"e5": "P", "d5": "P"}, "e5", "e6", "d6"),
            ({"e5": "P", "d5": "n"}, "e5", "e6", "d6"),
            ({"e5": "P", "d5": "p", "d6": "P"}, "e5", "e6", "d6"),
            # Occupied enemy targets remain ordinary diagonal captures.
            ({"e5": "P", "d5": "p", "d6": "n"}, "e5", "d6 e6", "d6"),
            ({"e5": "P", "d5": "p"}, "e5", "e6", "-"),
            ({"e5": "P", "d5": "p"}, "e5", "e6", "f6"),
            ({"e4": "P", "d4": "p"}, "e4", "e5", "d6"),
        ]
        for pieces, source, targets, en_passant in cases:
            board = {"h1": "K", "h8": "k"}
            board.update(pieces)
            self.expect_pawn_moves_both_colors(board, source, targets, en_passant)
        # Capturing the knight on d6 must not also remove the checking pawn d5.
        self.expect_pawn_moves_both_colors(
            {"e4": "K", "a8": "k", "e5": "P", "d5": "p", "d6": "n"},
            "e5", "", "d6")
        self.send("quit\n")
        self.expect_exit()

    def test_en_passant_cannot_expose_the_king(self):
        cases = [
            # Removing both adjacent pawns opens the rook's horizontal line.
            ({"h5": "K", "a8": "k", "a5": "r", "g5": "P", "f5": "p"},
             "g5", "g6", "f6"),
            # Vacating the capturing pawn's file exposes the king.
            ({"e1": "K", "a8": "k", "e8": "r", "e5": "P", "d5": "p"},
             "e5", "e6", "d6"),
            # Removing the captured pawn opens a diagonal to the king.
            ({"a2": "K", "h8": "k", "f7": "b", "e5": "P", "d5": "p"},
             "e5", "e6", "d6"),
        ]
        for board, source, targets, en_passant in cases:
            self.expect_pawn_moves_both_colors(board, source, targets, en_passant)
        self.send("quit\n")
        self.expect_exit()

    def test_en_passant_can_answer_check(self):
        cases = [
            # Remove the pawn that is checking the king on e4.
            ({"e4": "K", "a8": "k", "e5": "P", "d5": "p"}, "e5", "d6", "d6"),
            # Interpose on d6 to block the bishop's check along e7-d6-c5.
            ({"c5": "K", "a8": "k", "e7": "b", "e5": "P", "d5": "p"},
             "e5", "d6", "d6"),
            # Removing the checking pawn reveals a bishop behind it: still illegal.
            ({"e4": "K", "a8": "k", "c6": "b", "e5": "P", "d5": "p"},
             "e5", "", "d6"),
        ]
        for board, source, targets, en_passant in cases:
            self.expect_pawn_moves_both_colors(board, source, targets, en_passant)
        self.send("quit\n")
        self.expect_exit()

    def expect_castles_both_colors(self, pieces, rights, expected):
        def reflect(square):
            return square[0] + str(9 - int(square[1]))

        for side in ["w", "b"]:
            board = pieces
            castling = rights
            castles = ["e1c1", "e1g1"]
            wanted = expected.split()
            if side == "b":
                board = {reflect(square): piece.swapcase() for square, piece in pieces.items()}
                castling = rights.swapcase()
                castles = ["e8c8", "e8g8"]
                wanted = [reflect(move[:2]) + reflect(move[2:]) for move in wanted]
            with self.subTest(side=side, pieces=board, rights=castling):
                self.send("position fen " + fen_with_pieces(board, side, castling=castling) + "\n")
                actual = [move for move in self.read_moves() if move in castles]
                self.assertCountEqual(actual, wanted)

    def test_castling_requires_the_matching_right(self):
        board = {"a1": "R", "e1": "K", "h1": "R", "e8": "k"}
        for rights, expected in [("-", ""), ("K", "e1g1"), ("Q", "e1c1"),
                                 ("KQ", "e1c1 e1g1"), ("kq", "")]:
            self.expect_castles_both_colors(board, rights, expected)
        self.send("quit\n")
        self.expect_exit()

    def test_castling_requires_home_pieces(self):
        base = {"a1": "R", "e1": "K", "h1": "R", "e8": "k"}
        for square, replacement, expected in [("a1", None, "e1g1"),
                                               ("h1", None, "e1c1"),
                                               ("a1", "B", "e1g1"),
                                               ("h1", "B", "e1c1"),
                                               ("a1", "r", ""),
                                               ("h1", "r", "")]:
            board = base.copy()
            if replacement is None:
                del board[square]
            else:
                board[square] = replacement
            self.expect_castles_both_colors(board, "KQ", expected)
        # Rights do not allow a displaced king to make a two-square move.
        for side, board, rights, forbidden in [
            ("w", {"a1": "R", "d1": "K", "h1": "R", "e8": "k"}, "KQ", ["d1b1", "d1f1"]),
            ("b", {"a8": "r", "d8": "k", "h8": "r", "e1": "K"}, "kq", ["d8b8", "d8f8"]),
        ]:
            self.send("position fen " + fen_with_pieces(board, side, castling=rights) + "\n")
            moves = self.read_moves()
            for move in forbidden:
                self.assertNotIn(move, moves)
        self.send("quit\n")
        self.expect_exit()

    def test_castling_requires_every_path_square_empty(self):
        base = {"a1": "R", "e1": "K", "h1": "R", "e8": "k"}
        for square in ["b1", "c1", "d1", "f1", "g1"]:
            for piece in ["N", "n"]:
                board = base.copy()
                board[square] = piece
                expected = "e1g1" if square in ["b1", "c1", "d1"] else "e1c1"
                self.expect_castles_both_colors(board, "KQ", expected)
        self.send("quit\n")
        self.expect_exit()

    def test_castling_attack_restrictions_apply_to_king_path(self):
        cases = [("e8", ""), ("f8", "e1c1"), ("g8", "e1c1"),
                 ("d8", "e1g1"), ("c8", "e1g1"),
                 ("a8", "e1c1 e1g1"), ("b8", "e1c1 e1g1"), ("h8", "e1c1 e1g1")]
        for square, expected in cases:
            # Keep the opposing king off the testing rook's file.
            king_square = "e7" if square[0] == "d" else "d7"
            board = {"a1": "R", "e1": "K", "h1": "R", king_square: "k", square: "r"}
            self.expect_castles_both_colors(board, "KQ", expected)
        self.send("quit\n")
        self.expect_exit()

    def test_castling_respects_pawns_kings_and_pinned_attackers(self):
        self.expect_castles_both_colors(
            {"a1": "R", "e1": "K", "h1": "R", "a8": "k", "e2": "p"}, "KQ", "")
        self.expect_castles_both_colors(
            {"a1": "R", "e1": "K", "h1": "R", "g2": "k"}, "KQ", "e1c1")
        # The pinned knight still attacks d1; the rook on f1 also blocks kingside.
        self.expect_castles_both_colors(
            {"a1": "R", "e1": "K", "h1": "R", "f1": "R", "f2": "n", "f8": "k"},
            "KQ", "")
        self.send("quit\n")
        self.expect_exit()

    def test_castling_generation_preserves_position(self):
        self.send("position fen r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 17 42\n")
        for _ in range(2):
            moves = self.read_moves()
            self.assertEqual(len(moves), 26)
            self.assertIn("e1c1", moves)
            self.assertIn("e1g1", moves)
            self.expect_position([
                "8 r . . . k . . r", "7 . . . . . . . .",
                "6 . . . . . . . .", "5 . . . . . . . .",
                "4 . . . . . . . .", "3 . . . . . . . .",
                "2 . . . . . . . .", "1 R . . . K . . R",
                "  a b c d e f g h", "Side to move: White", "Castling: KQkq",
                "En passant: -", "Halfmove clock: 17", "Fullmove number: 42",
            ])
        self.send("quit\n")
        self.expect_exit()

    def test_perft_starting_position(self):
        for depth, nodes in [(0, 1), (1, 20), (2, 400), (3, 8902), (4, 197281)]:
            with self.subTest(depth=depth):
                self.expect_perft(depth, nodes)
                self.expect_position(START_POSITION)
        self.send("quit\n")
        self.expect_exit()

    def test_perft_reference_positions(self):
        # Exact fixtures from minifish-reference-2026-11-05/test_engine.py.
        cases = [
            ("castling", "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1", 3, 97862),
            ("en passant", "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1", 4, 43238),
            ("promotion", "r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1", 3, 9467),
        ]
        for name, fen, depth, nodes in cases:
            with self.subTest(position=name):
                self.send("position fen " + fen + "\n")
                self.expect_perft(depth, nodes)
        self.send("quit\n")
        self.expect_exit()

    def test_perft_terminal_positions(self):
        for fen, in_check in [("k7/1Q6/2K5/8/8/8/8/8 b - - 0 1", True),
                              ("k7/8/1QK5/8/8/8/8/8 b - - 0 1", False)]:
            self.send("position fen " + fen + "\n")
            self.expect_check("black", in_check)
            self.expect_perft(0, 1)
            for depth in [1, 2, 6]:
                self.expect_perft(depth, 0)
        self.send("quit\n")
        self.expect_exit()

    def test_perft_preserves_en_passant_and_ignores_counters(self):
        self.send("position fen 7k/8/8/3pP3/8/8/8/7K w - d6 17 42\n")
        for _ in range(2):
            self.expect_perft(2, 19)
            self.expect_state({"h1": "K", "h8": "k", "e5": "P", "d5": "p"},
                              en_passant="d6", halfmove=17, fullmove=42)
        self.send("position fen " + START_FEN.replace("0 1", "2147483647 2147483647") + "\n")
        self.expect_perft(2, 400)
        expected = START_POSITION.copy()
        expected[12] = "Halfmove clock: 2147483647"
        expected[13] = "Fullmove number: 2147483647"
        self.expect_position(expected)
        self.send("quit\n")
        self.expect_exit()

    def test_perft_command_validation(self):
        self.send("position fen " + SAMPLE_FEN + "\n")
        for command in ["perft", "perft -1", "perft +1", "perft 1x", "perft 7",
                        "perft 2147483648", "perft 0 extra"]:
            self.send(command + "\n")
            self.expect("info string Invalid perft command")
            self.expect_position(SAMPLE_POSITION)
        self.send(" \tperft\t0 \r\n")
        self.expect("info string perft depth 0 nodes 1")
        for board in [{}, {"a1": "K"}, {"h8": "k"},
                      {"a1": "K", "b1": "K", "h8": "k"}]:
            self.send("position fen " + fen_with_pieces(board) + "\nperft 0\n")
            self.expect("info string Cannot run perft: expected exactly one king of each color")
        self.send("quit\n")
        self.expect_exit()

    def test_material_balance_and_side_to_move(self):
        self.expect_eval(0)
        cases = [
            ({}, 0),
            ({"a2": "R", "b2": "P", "c6": "n"}, 300),
            ({"a2": "B", "b2": "N", "a6": "r", "b6": "p"}, 0),
            ({"a2": "Q", "a6": "r", "b6": "b", "c6": "p"}, 0),
            ({"a2": "P", "b2": "N", "c2": "B", "d2": "R", "e2": "Q"}, 2100),
            ({"a2": "p", "b2": "n", "c2": "b", "d2": "r", "e2": "q"}, -2100),
        ]
        for pieces, white_score in cases:
            board = {"h1": "K", "h8": "k"}
            board.update(pieces)
            for side, score in [("w", white_score), ("b", -white_score)]:
                with self.subTest(pieces=pieces, side=side):
                    self.send("position fen " + fen_with_pieces(board, side) + "\n")
                    self.expect_eval(score)
        self.send("quit\n")
        self.expect_exit()

    def test_material_after_captures_and_promotions(self):
        for fen, move in [("7k/8/8/8/8/2n5/8/KN6 w - - 0 1", "b1c3"),
                          ("kn6/8/2N5/8/8/8/8/7K b - - 0 1", "b8c6")]:
            self.send("position fen " + fen + "\n")
            self.expect_eval(0)
            self.send("position fen " + fen + " moves " + move + "\n")
            self.expect_eval(-300)
        for side, pawn, source, target in [("w", "P", "e7", "e8"), ("b", "p", "e2", "e1")]:
            fen = fen_with_pieces({"h1": "K", "h8": "k", source: pawn}, side)
            self.send("position fen " + fen + "\n")
            self.expect_eval(100)
            for suffix, value in [("n", 300), ("b", 300), ("r", 500), ("q", 900)]:
                self.send("position fen " + fen + " moves " + source + target + suffix + "\n")
                self.expect_eval(-value)
        self.send("position fen " + SAMPLE_FEN + " moves e5d6\n")
        self.expect_eval(-100)
        self.send("position fen r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1 moves e1g1\n")
        self.expect_eval(0)
        self.send("quit\n")
        self.expect_exit()

    def test_material_ignores_square_placement_and_other_metadata(self):
        for fen in ["6k1/8/1n6/8/8/2P5/R7/6K1 w - - 0 1",
                    "6k1/8/4n3/8/3R4/8/1P6/6K1 w KQkq b6 123 9999"]:
            self.send("position fen " + fen + "\n")
            self.expect_eval(300)
        # Material evaluation does not report mate, even on a checkmated board.
        self.send("position fen k7/1Q6/2K5/8/8/8/8/8 b - - 0 1\n")
        self.expect_eval(-900)
        self.send("quit\n")
        self.expect_exit()

    def test_eval_command_validation_and_position_preservation(self):
        self.send("position fen " + SAMPLE_FEN + "\n")
        self.send(" \teval \t\r\n")
        self.expect("info string eval material cp 0")
        self.expect_eval(0)
        for command in ["eval white", "eval extra words", "eval inputs extra", "eval accumulators extra",
                        "eval raw extra", "eval static +", "eval static 1x", "eval static 1 2",
                        "eval static 137", "eval static -137", "eval static 99999999999999999999"]:
            self.send(command + "\n")
            self.expect("info string Invalid eval command")
        self.expect_position(SAMPLE_POSITION)
        self.send("quit\n")
        self.expect_exit()

    def test_nnue_input_rows_before_and_after_a3(self):
        fen = "4k3/8/8/8/8/8/P7/4K3 w - - 0 1"
        for moves, pawn in [("", "a2 P white 15 black 439"),
                            (" moves a2a3", "a3 P white 23 black 431")]:
            self.send(f"position fen {fen}{moves}\neval inputs\nisready\n")
            self.expect("info string input e1 K white 323 black 763")
            self.expect("info string input " + pawn)
            self.expect("info string input e8 k white 763 black 323")
            self.expect("readyok")
        for board in [{"e1": "K"}, {"e1": "K", "d1": "K", "e8": "k"}]:
            self.send("position fen " + fen_with_pieces(board) + "\n")
            for command in ["eval inputs", "eval accumulators", "eval raw", "eval static"]:
                self.send(command + "\n")
                self.expect("info string Cannot map NNUE inputs: expected exactly one king of each color")
        self.send("quit\n")
        self.expect_exit()

    def test_nnue_accumulators_before_and_after_a3(self):
        for moves, first_white, first_black in [("", -694, -694), (" moves a2a3", -692, -696),
                                                ("", -694, -694)]:
            self.send(f"position startpos{moves}\neval accumulators\n")
            for view, first in [("white", first_white), ("black", first_black)]:
                fields = self.output.get(timeout=TIMEOUT).split()
                self.assertEqual(fields[:4], ["info", "string", "accumulator", view])
                values = list(map(int, fields[4:]))
                self.assertEqual(len(values), 64)
                self.assertEqual(values[0], first)
        self.expect_position(START_POSITION)
        self.send("quit\n")
        self.expect_exit()

    def test_nnue_raw_opening_scores(self):
        for moves, score in [("", 64), (" moves a2a3", 58), (" moves e2e4", -157)]:
            self.send(f"position startpos{moves}\neval raw\n")
            self.expect(f"info string eval raw {score}")
            self.expect_eval(0)
        self.send("quit\n")
        self.expect_exit()

    def test_adjusted_nnue_score(self):
        self.send("position startpos moves a2a3\neval raw\neval static\n")
        self.expect("info string eval raw 58")
        self.expect("info string eval static 67")
        self.send("eval static +68\neval static -68\neval static\n")
        self.expect("info string eval static 92")
        self.expect("info string eval static 41")
        self.expect("info string eval static 67")
        self.send("position fen rnbqkbnr/pppppppp/8/8/8/P7/1PPPPPPP/RNBQKBNR b - - 64 1\neval static\n")
        self.expect("info string eval static 51")
        self.send("position startpos moves e2e4\neval static\n")
        self.expect("info string eval static -182")
        self.send("quit\n")
        self.expect_exit()

    def test_static_exchange(self):
        for name, board, ep, move, score, _ in SEE_CASES:
            with self.subTest(name=name):
                self.send(f"position fen {board} w - {ep} 0 1\n")
                for _ in range(2):
                    self.send(f"see {move}\n")
                    self.expect(f"info string see cp {score}")
        self.send("position startpos\n")
        for command in ["see", "see e2e4", "see e2e5", "see e2e4 extra"]:
            self.send(command + "\n")
            self.expect("info string Expected see followed by one legal capture")
        self.send("quit\n")
        self.expect_exit()

    def test_reference_exchange_threshold(self):
        for name, board, ep, move, _, boundary in SEE_CASES:
            with self.subTest(name=name):
                self.send(f"position fen {board} w - {ep} 0 1\n")
                self.send(f"see_test {move} {boundary}\n")
                self.expect("info string see_test yes")
                self.send(f"see_test {move} {boundary + 1}\n")
                self.expect("info string see_test no")

        self.send("position fen k2q4/8/8/8/3R4/4P3/8/7K b - - 0 1\n")
        for threshold, answer in [(-2147483648, "yes"), (-1262, "yes"),
                                  (-1261, "no"), (2147483647, "no")]:
            self.send(f"see_test d8d4 {threshold}\n")
            self.expect("info string see_test " + answer)
        for args in ["", "d8d4", "d8d5 0", "d8d4 -", "d8d4 1x",
                     "d8d4 0 extra", "d8d4 9999999999999999999999"]:
            self.send("see_test " + args + "\n")
            self.expect("info string Expected see_test followed by a legal capture and an integer threshold")
        self.send("quit\n")
        self.expect_exit()

    def test_probcut_candidates(self):
        self.send("position fen 1r5k/P7/8/8/8/8/8/K7 w - - 0 1\n")
        for args, moves in [("0", " a7b8q a7a8q"), ("0 a7b8q", " a7b8q a7a8q"),
                            ("0 a7b8n", " a7b8n a7b8q a7a8q"), ("0 a7a8q", " a7b8q"),
                            ("0 a1a2", " a7b8q a7a8q"), ("1 a7b8n", "")]:
            self.send(f"probcut {args}\n")
            self.expect("info string probcut" + moves)
        for args in ["", "-", "3x", "2147483648", "0 a1a8", "0 a7b8q extra"]:
            self.send(f"probcut {args}\n")
            self.expect("info string Expected probcut followed by a threshold and an optional legal move")
        self.send("position fen 4k3/8/8/8/8/8/8/Q2qK3 w - - 0 1\nprobcut 0 a1d1\n")
        self.expect("info string probcut")  # In check, search goes directly to evasions.
        self.send("quit\n")
        self.expect_exit()

    def test_depth_five_probcut_on_a_promotion(self):
        # After two alternative king moves, Black can promote on d1.
        # Both reference trials cut off, and White chooses Kxd2.
        self.send("position fen 7k/8/8/8/8/8/3p4/4K3 w - - 0 1\ngo depth 5\n")
        for depth in range(1, 5):
            self.read_search_info(depth)
        self.assertEqual(self.read_search_info(5, seldepth=5),
                         ("cp", 8, 355, ["e1d2", "h8g7", "d2c3", "g7f6"]))
        self.expect("bestmove e1d2")
        self.send("quit\n")
        self.expect_exit()

    def test_start_position_search_and_preservation(self):
        for depth, score, best, nodes in [(1, 87, "e2e4", 35), (2, 87, "e2e4", 56),
                                          (3, 175, "e2e4", 78), (4, 267, "e2e4", 150)]:
            self.send("ucinewgame\n")
            self.expect_search(depth, "cp", score, best, nodes)
            self.expect_position(START_POSITION)
        self.send("quit\n")
        self.expect_exit()

    def test_iterative_deepening_reports_all_iterations(self):
        self.send("go depth 13\n")
        for depth, seldepth, score, nodes, pv in [
                (1, 1, 87, 35, ["e2e4"]),
                (2, 2, 87, 56, ["e2e4"]),
                (3, 2, 175, 78, ["e2e4"]),
                (4, 3, 267, 150, ["e2e4", "b7b6", "d2d4"]),
                (5, 4, 85, 600, ["e2e4", "d7d5", "e4d5"]),
                (6, 6, 83, 841, ["e2e4", "d7d5", "e4d5", "e7e5", "d5e6", "c8e6"]),
                (7, 7, 43, 1439, ["e2e4", "d7d5", "e4d5", "d8d5", "d2d4", "g8f6"]),
                (8, 8, 32, 2410, ["e2e4", "d7d5", "e4e5", "c8f5", "d2d4", "e7e6", "h2h4", "g8e7"]),
                (9, 11, 79, 5771, ["e2e4", "d7d5", "e4d5", "d8d5", "b1c3"]),
                (10, 10, 45, 11413, ["e2e4", "e7e5", "d2d4", "d7d5", "d4e5", "d5e4", "d1d8", "e8d8"]),
                (11, 11, 67, 17050, ["e2e4", "e7e5", "g1f3", "g8f6", "b1c3", "d7d5", "e4d5", "e5e4", "f3e5"]),
                (12, 13, 64, 37752, ["e2e4", "d7d5", "e4d5", "c7c6", "d2d4", "c6d5", "c1g5", "b8c6",
                                     "f1b5", "g8f6", "b1c3", "e7e6"]),
                (13, 14, 70, 46307, ["e2e4", "d7d5", "e4d5", "c7c6", "d2d4", "c6d5", "c2c4", "b8c6",
                                     "b1c3", "e7e6", "c4c5", "e6e5", "d4e5", "f8c5", "c3d5"])]:
            self.assertEqual(self.read_search_info(depth, seldepth), ("cp", score, nodes, pv))
        self.expect("bestmove e2e4")
        self.expect_position(START_POSITION)
        self.send("ucinewgame\ngo depth 2\n")
        self.expect("info depth 1 seldepth 1 score cp 87 nodes 35 pv e2e4", timeout=60)
        self.expect("info depth 2 seldepth 2 score cp 87 nodes 56 pv e2e4", timeout=60)
        self.expect("bestmove e2e4")
        self.send("quit\n")
        self.expect_exit()

    def test_iterative_deepening_uses_the_deepest_result(self):
        self.send("position fen 7k/8/4K3/8/6Q1/8/8/8 w - - 0 1\ngo depth 3\n")
        self.expect("info depth 1 seldepth 1 score cp 1035 nodes 62 pv g4d4 h8h7", timeout=60)
        self.expect("info depth 2 seldepth 2 score cp 1035 nodes 102 pv g4d4 h8h7", timeout=60)
        self.expect("info depth 3 seldepth 3 score cp 1067 nodes 188 pv g4g1", timeout=60)
        self.expect("bestmove g4g1")
        self.send("position fen 7k/5K2/8/3Q4/8/8/8/8 b - - 0 1\ngo depth 3\n")
        self.expect("info depth 1 seldepth 1 score mate -1 nodes 12 pv h8h7", timeout=60)
        self.expect("info depth 2 seldepth 2 score mate -1 nodes 14 pv h8h7 d5h1", timeout=60)
        self.expect("info depth 3 seldepth 3 score mate -1 nodes 16 pv h8h7 d5h1", timeout=60)
        self.expect("bestmove h8h7")
        self.send("quit\n")
        self.expect_exit()

    def test_depth_one_aspiration_with_one_legal_move(self):
        # White is a pawn down at clock zero. At clock 99, Ka2 reaches
        # the fifty-move draw and fits the first window.
        for clock, score, nodes in [(0, -189, 2), (99, 0, 1)]:
            self.send(f"position fen 8/7p/8/8/8/8/2k5/K7 w - - {clock} 1\n")
            self.expect_search(1, "cp", score, "a1a2", nodes)
        self.send("quit\n")
        self.expect_exit()

    def test_aspiration_fail_low_reports_only_the_completed_iteration(self):
        # Depth one sees the queen advantage. At depth three, the extra reply reaches
        # the fifty-move draw: zero falls below the initial window.
        self.send("position fen 7k/8/8/8/8/8/8/K2Q4 w - - 98 1\ngo depth 3\n")
        for depth, score, nodes, pv in [
                (1, 583, 35, ["a1b2"]),
                (2, 583, 59, ["a1b2"]),
                (3, 0, 153, ["a1b2", "h8g8"])]:
            self.assertEqual(self.read_search_info(depth, seldepth=depth), ("cp", score, nodes, pv))
        self.expect("bestmove a1b2")
        self.expect_state({"a1": "K", "d1": "Q", "h8": "k"}, halfmove=98)
        # Reset learned corrections before repeating the first iteration.
        self.send("ucinewgame\ngo depth 1\n")
        self.assertEqual(self.read_search_info(1, seldepth=1), ("cp", 583, 35, ["a1b2"]))
        self.expect("bestmove a1b2")
        self.send("quit\n")
        self.expect_exit()

    def test_root_retry_depth(self):
        # Two plies reach a draw at clock 98. The depth-one retry reuses
        # the draw score found during the depth-two attempt.
        self.send("position fen 7k/8/8/8/8/8/8/K2Q4 b - - 98 1\n")
        self.expect_search(2, "cp", 0, "h8g7", nodes=36)
        # A fail-high shortens the depth-three retry to depth two.
        self.send("ucinewgame\nposition fen 8/k1P5/2K5/8/8/8/8/8 w - - 0 1\n")
        self.expect_search(3, "mate", 2, "c7c8r", nodes=45)
        self.send("quit\n")
        self.expect_exit()

    def test_table_survives_go_and_clears_on_new_game(self):
        # The saved search helps depth one find Qg1. With an empty table
        # the same board gives Qd4 again.
        self.send("position fen 7k/8/4K3/8/6Q1/8/8/8 w - - 0 1\n")
        self.expect_search(3, "cp", 1067, "g4g1", nodes=188)
        self.send("position fen 7k/8/4K3/8/6Q1/8/8/8 w - - 0 1\n")
        self.expect_search(1, "cp", 1067, "g4g1", nodes=34)
        self.send("ucinewgame\n")
        self.expect_search(1, "cp", 1035, "g4d4", nodes=62)
        self.expect_state({"e6": "K", "g4": "Q", "h8": "k"})
        self.send("quit\n")
        self.expect_exit()

    def test_selective_depth_on_a_mate_in_two(self):
        self.send("position fen 7k/8/4K3/8/1Q6/8/8/8 w - - 0 1\ngo depth 4\n")
        # The root reports the requested depth even when later moves are shortened.
        # Both engines find Kf7 and report mate in two at depth four.
        for depth, seldepth, kind, score, nodes, pv in [
                (1, 1, "cp", 1150, 38, ["b4b1"]),
                (2, 2, "cp", 1150, 69, ["b4b1"]),
                (3, 2, "cp", 1074, 182, ["b4b1", "h8g8"]),
                (4, 3, "mate", 2, 270, ["e6f7", "h8h7"])]:
            self.assertEqual(self.read_search_info(depth, seldepth), (kind, score, nodes, pv))
        self.expect("bestmove e6f7")
        # The reported line stops at Kh7. Play the final check on the board.
        self.send("position fen 7k/8/4K3/8/1Q6/8/8/8 w - - 0 1 moves e6f7 h8h7 b4h4\n")
        self.expect_check("black", True)
        self.assertEqual(self.read_moves(), [])
        self.send("position startpos\ngo depth 1\n")
        self.assertEqual(self.read_search_info(1, 1), ("cp", 87, 35, ["e2e4"]))
        self.expect("bestmove e2e4")
        self.send("quit\n")
        self.expect_exit()

    def test_search_memory_survives_visiting_another_position(self):
        self.send("position startpos\ngo depth 4\n")
        first = [self.read_search_info(depth) for depth in range(1, 5)]
        self.expect("bestmove e2e4")
        # Visit another board, then return to the starting pawn structure.
        self.send("position fen 7k/8/4p3/3r4/8/8/8/K2Q4 w - - 0 1\n")
        self.expect_search(3, "cp", 217, "d1f1", nodes=113)
        self.send("position startpos\ngo depth 1\n")
        self.assertEqual(self.read_search_info(1), ("cp", 219, 40, ["e2e4"]))
        self.expect("bestmove e2e4")
        self.send("ucinewgame\ngo depth 4\n")
        self.assertEqual([self.read_search_info(depth) for depth in range(1, 5)], first)
        self.expect("bestmove e2e4")
        self.expect_position(START_POSITION)
        self.send("quit\n")
        self.expect_exit()

    def test_principal_variations_can_be_played(self):
        kiwipete = "fen r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1"
        promotion = "fen 8/k1P5/2K5/8/8/8/8/8 w - - 0 1"
        # Each tuple gives the root-side optimism used to evaluate the reported leaf.
        # A later iteration can reuse an evaluation from an earlier iteration.
        positions = [
            ("startpos", (0, 0, 0)),
            (kiwipete, (0, 60, 61)),
            ("fen 7k/8/8/3pP3/8/8/8/K7 w - d6 0 1", (0, 0, 85)),
            ("fen 7k/4P3/8/8/8/8/8/7K w - - 0 1", (0, 0, 0)),
            ("fen 7k/8/8/8/8/8/4p3/7K b - - 0 1", (0, 0, 0)),
            (promotion, (0, 0, 0, 0)),
            ("fen 8/8/8/8/8/5k2/4p3/r6K w - - 0 1", (0, 0, 0)),
            ("fen 7k/8/5KQ1/8/8/8/8/8 w - - 0 1", (0, 136, 136)),
            ("fen 7k/8/5K2/6Q1/8/8/8/8 b - - 0 1", (0, 0, -125)),
            ("fen k7/1Q6/2K5/8/8/8/8/8 b - - 0 1", (0, 0, 0)),
            ("fen k7/8/1QK5/8/8/8/8/8 b - - 0 1", (0, 0, 0)),
        ]
        # A history correction or a saved bound can change the horizon score.
        # Check both the static evaluation and the searched score in root units.
        searched_scores = {
            (kiwipete, 1): (101, 155),
            (kiwipete, 2): (315, 155),
            (kiwipete, 3): (176, 155),
            ("fen 7k/4P3/8/8/8/8/8/7K w - - 0 1", 3): (1809, 1823),
            ("fen 7k/8/8/8/8/8/4p3/7K b - - 0 1", 3): (1809, 1818),
            ("fen 8/8/8/8/8/5k2/4p3/r6K w - - 0 1", 3): (-2568, -2568),
            ("startpos", 3): (182, 364),
            ("fen 7k/8/8/3pP3/8/8/8/K7 w - d6 0 1", 3): (297, 298),
            ("fen 8/8/8/8/8/5k2/4p3/r6K w - - 0 1", 1): (-2217, -2568),
        }
        for position, optimisms in positions:
            with self.subTest(position=position):
                last_depth = len(optimisms)
                self.send(f"ucinewgame\nposition {position}\ngo depth {last_depth}\n")
                reports = [self.read_search_info(depth) for depth in range(1, last_depth + 1)]
                final_pv = reports[-1][3]
                if position == kiwipete:
                    # After Bxa6 the exchange test skips three losing captures.
                    self.assertEqual(reports[1], ("cp", 74, 196, ["e2a6", "b4c3", "d2c3"]))
                if position == promotion:
                    self.assertEqual(reports, [("cp", 856, 11, ["c7c8q"]),
                                               ("cp", 856, 21, ["c7c8q"]),
                                               ("mate", 2, 45, ["c7c8r"]),
                                               ("mate", 2, 57, ["c7c8r", "a7a6", "c8a8"])])
                if position == "fen 7k/8/5K2/6Q1/8/8/8/8 b - - 0 1":
                    self.assertEqual(reports, [("mate", -1, 23, ["h8h7"]),
                                               ("mate", -1, 25, ["h8h7", "g5g7"]),
                                               ("mate", -1, 27, ["h8h7", "g5g7"])])
                self.expect("bestmove " + (final_pv[0] if final_pv else "0000"))
                root_side = "w" if position == "startpos" else position.split()[2]
                for depth, (kind, score, nodes, pv) in enumerate(reports, 1):
                    # A cached mate score can end the reported line at Kh7.
                    # Play the known mating reply to verify its distance on the board.
                    if position == "fen 7k/8/5K2/6Q1/8/8/8/8 b - - 0 1" and depth == 1:
                        pv = pv + ["g5g7"]
                    if position == promotion and depth == 3:
                        # The depth-four line supplies the rest of the reported mate.
                        pv = pv + reports[3][3][1:]
                    command = "position " + position
                    if pv:
                        command += " moves " + " ".join(pv)
                    self.send(command + "\nisready\n")
                    # Illegal PV moves produce an error before readyok.
                    self.expect("readyok")
                    legal_moves = self.read_moves()
                    if kind == "mate":
                        self.assertEqual(legal_moves, [])
                        side = root_side if len(pv) % 2 == 0 else ("b" if root_side == "w" else "w")
                        self.expect_check("white" if side == "w" else "black", True)
                        distance = (len(pv) + 1) // 2
                        self.assertEqual(score, distance if len(pv) % 2 else -distance)
                    elif not pv and not legal_moves:
                        self.assertEqual(score, 0)  # Stalemate at the root.
                    else:
                        if not legal_moves:
                            # These two iterations reach stalemate in quiescence.
                            self.assertEqual((position, pv), (promotion, ["c7c8q"]))
                            self.assertIn(depth, (1, 2))
                            self.expect_check("black", False)
                        # Recover the leaf score in reference units before checking UCI rounding.
                        sign = -1 if len(pv) % 2 else 1
                        optimism = optimisms[depth - 1]
                        self.send(f"eval static {sign * optimism}\n")
                        fields = self.output.get(timeout=TIMEOUT).split()
                        self.assertEqual(fields[:4], ["info", "string", "eval", "static"])
                        root_score = sign * int(fields[4])
                        if (position, depth) in searched_scores:
                            expected_static, searched = searched_scores[position, depth]
                            self.assertEqual(root_score, expected_static)
                            root_score = searched
                        self.assertEqual(score, int(root_score * 100 / 208))
        self.send("quit\n")
        self.expect_exit()

    def test_principal_variation_includes_quiescence(self):
        self.send("position startpos moves e2e4 e7e5 g1f3 b8c6 f1b5 a7a6\ngo depth 1\n")
        kind, score, nodes, pv = self.read_search_info(1, seldepth=1)
        self.assertEqual((kind, score, pv), ("cp", 91, ["b5c6", "d7c6"]))
        self.expect("bestmove b5c6")
        # A new, shorter search must not print a suffix from the previous PV.
        self.send("position startpos\ngo depth 1\n")
        self.assertEqual(self.read_search_info(1), ("cp", 87, 35, ["e2e4"]))
        self.expect("bestmove e2e4")
        self.send("quit\n")
        self.expect_exit()

    def test_search_regression_positions(self):
        # Depth three now includes quiescence. Scores and node counts need
        # not match the fixed material leaves used in lessons 14 through 16.
        fixtures = [
            ("startpos moves e2e4 e7e5 g1f3 b8c6 f1b5 a7a6",
             "cp", 91, "b5c6"),
            ("fen r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
             "cp", 74, "e2a6"),
            ("fen 7k/8/4p3/3r4/8/8/8/K2Q4 w - - 0 1",
             "cp", 217, "d1f1"),
            ("fen 7k/4P3/8/8/8/8/8/7K w - - 0 1",
             "cp", 876, "e7e8q"),
            ("fen 7k/8/8/8/8/8/4p3/7K b - - 0 1",
             "cp", 874, "e2e1q"),
            ("fen 7k/8/8/3pP3/8/8/8/7K w - d6 17 42",
             "cp", 87, "e5d6"),
            ("fen 7k/8/5KQ1/8/8/8/8/8 w - - 0 1",
             "mate", 1, "g6g7"),
            ("fen 8/8/8/8/8/5kq1/8/7K b - - 0 1",
             "mate", 1, "g3g2"),
            ("fen 7k/8/5K2/6Q1/8/8/8/8 b - - 0 1",
             "mate", -1, "h8h7"),
        ]
        for position, kind, score, bestmove in fixtures:
            with self.subTest(position=position):
                self.send("ucinewgame\nposition " + position + "\n")
                self.expect_search(3, kind, score, bestmove)
        self.send("quit\n")
        self.expect_exit()

    def test_pawn_search_and_move_list_preservation(self):
        fixtures = [
            # Quiescence sees the recapture and White prefers the pawn advance.
            ("7k/8/4p3/3p4/2P5/8/8/K7 w - - 0 1", -33, "c4c5", 16),
            # The pawn can capture in either direction. Test both colors'
            # generation order against the reference depth-two reports.
            ("7k/8/2p5/1p1p4/2P5/8/8/K7 w - - 0 1", -131, "c4d5", 54),
            ("k7/8/8/2p5/1P1P4/2P5/8/7K b - - 0 1", -131, "c5b4", 40),
            # White chooses en passant even though Black can recapture.
            ("7k/2p5/8/3pP3/8/8/8/K7 w - d6 0 1", -25, "e5d6", 24),
        ]
        for fen, score, bestmove, nodes in fixtures:
            with self.subTest(fen=fen):
                self.send("position fen " + fen + "\n")
                generated = self.read_moves()
                for repeat in range(2):
                    self.send("ucinewgame\n")
                    self.expect_search(2, "cp", score, bestmove, nodes=nodes)
                    self.assertEqual(self.read_moves(), generated)
        self.send("quit\n")
        self.expect_exit()

    def test_quiescence_sees_opening_recaptures(self):
        # Bxc6 no longer appears to win a whole knight at depth one.
        self.send("position startpos moves e2e4 e7e5 g1f3 b8c6 f1b5 a7a6\n")
        self.expect_search(1, "cp", 91, "b5c6", nodes=47)
        self.expect_search(2, "cp", 91, "b5c6", nodes=79)
        self.send("position fen r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1\n")
        self.expect_search(3, "cp", 74, "e2a6", nodes=289)
        self.send("quit\n")
        self.expect_exit()

    def test_negamax_captures_for_both_colors(self):
        for fen, capture in [("7k/8/8/8/8/2r5/8/KN6 w - - 0 1", "b1c3"),
                             ("kn6/8/2R5/8/8/8/8/7K b - - 0 1", "b8c6")]:
            self.send("position fen " + fen + "\n")
            for depth, score in [(1, 11), (2, 11), (3, 25)]:
                self.expect_search(depth, "cp", score, capture)
        self.send("quit\n")
        self.expect_exit()

    def test_quiescence_sees_recapture_at_depth_one(self):
        self.send("position fen 7k/8/4p3/3r4/8/8/8/K2Q4 w - - 0 1\n")
        # Quiescence sees exd5 beyond the horizon and rejects Qxd5 already
        # at depth one, instead of stopping after the apparent rook gain.
        self.expect_search(1, "cp", 210, "d1f1", nodes=63)
        self.expect_search(2, "cp", 210, "d1f1")
        self.send("quit\n")
        self.expect_exit()

    def test_quiescence_promotes_beyond_the_horizon(self):
        # Only the king escape is searched at normal depth. The opponent's
        # non-capturing promotion must then be found by quiescence.
        for fen, bestmove in [("8/8/8/8/8/5k2/4p3/r6K w - - 0 1", "h1h2"),
                              ("R6k/4P3/5K2/8/8/8/8/8 b - - 0 1", "h8h7")]:
            self.send("position fen " + fen + "\n")
            self.expect_search(1, "cp", -1234, bestmove)
        self.send("quit\n")
        self.expect_exit()

    def test_negamax_promotions_and_en_passant(self):
        for fen, bestmove in [("7k/4P3/8/8/8/8/8/7K w - - 0 1", "e7e8q"),
                              ("7k/8/8/8/8/8/4p3/7K b - - 0 1", "e2e1q")]:
            self.send("position fen " + fen + "\n")
            self.expect_search(1, "cp", 789, bestmove)
        self.send("position fen 7k/8/8/3pP3/8/8/8/7K w - d6 17 42\n")
        self.expect_search(1, "cp", 106, "e5d6")
        self.expect_state({"h1": "K", "h8": "k", "e5": "P", "d5": "p"},
                          en_passant="d6", halfmove=17, fullmove=42)
        self.send("quit\n")
        self.expect_exit()

    def test_negamax_mate_at_horizon_and_mate_distance(self):
        for fen, bestmove in [("7k/8/5KQ1/8/8/8/8/8 w - - 0 1", "g6g7"),
                              ("8/8/8/8/8/5kq1/8/7K b - - 0 1", "g3g2")]:
            self.send("position fen " + fen + "\n")
            self.expect_search(1, "mate", 1, bestmove)
            self.expect_search(3, "mate", 1, bestmove)
        # Black has only Kh7. White then mates with Qh1, giving Black a negative score.
        self.send("position fen 7k/5K2/8/3Q4/8/8/8/8 b - - 0 1\n")
        self.expect_search(3, "mate", -1, "h8h7")
        self.send("quit\n")
        self.expect_exit()

    def test_mate_distance_prunes_after_finding_mate_in_one(self):
        self.send("position fen 7k/8/5KQ1/8/8/8/8/8 w - - 0 1\ngo depth 4\n")
        # At depth one the queen advantage and then the mate each exceed beta.
        # The three attempts play 1, 16, and 26 moves.
        for depth, seldepth, nodes in [(1, 1, 43), (2, 2, 66), (3, 2, 89), (4, 2, 112)]:
            self.assertEqual(self.read_search_info(depth, seldepth), ("mate", 1, nodes, ["g6g7"]))
        self.expect("bestmove g6g7")
        # A second search can reuse saved bounds while looking for the mate.
        self.send("go depth 1\n")
        self.assertEqual(self.read_search_info(1, 1), ("mate", 1, 38, ["g6g7"]))
        self.expect("bestmove g6g7")
        self.expect_state({"f6": "K", "g6": "Q", "h8": "k"})
        self.send("quit\n")
        self.expect_exit()

    def test_mate_distance_preserves_longer_mating_lines(self):
        for board, side, score, nodes, pv in [
                ("8/2Q5/8/8/8/5K2/8/6k1", "w", 2, 174, ["c7g3", "g1f1", "g3f2"]),
                ("8/2Q5/8/8/8/5K2/8/7k", "b", -2, 51, ["h1g1", "c7g3", "g1h1", "g3g2"])]:
            with self.subTest(side=side):
                self.send(f"ucinewgame\nposition fen {board} {side} - - 0 1\ngo depth 4\n")
                reports = [self.read_search_info(depth) for depth in range(1, 5)]
                self.assertEqual(reports[-1], ("mate", score, nodes, pv))
                self.expect("bestmove " + pv[0])
                # Both depth-four searches played the complete mating line.
                self.send(f"position fen {board} {side} - - 0 1 moves " + " ".join(pv) + "\nisready\n")
                self.expect("readyok")
                self.assertEqual(self.read_moves(), [])
                self.expect_check("black", True)
        self.send("quit\n")
        self.expect_exit()

    def test_negamax_terminal_roots(self):
        for fen, kind in [("k7/1Q6/2K5/8/8/8/8/8 b - - 0 1", "mate"),
                          ("k7/8/1QK5/8/8/8/8/8 b - - 0 1", "cp")]:
            self.send("position fen " + fen + "\ngo depth 4\n")
            for depth in range(1, 5):
                self.assertEqual(self.read_search_info(depth, seldepth=0), (kind, 0, 0, []))
            self.expect("bestmove 0000")
        self.send("quit\n")
        self.expect_exit()

    def test_fifty_move_threshold_and_root_choice(self):
        for board, side, before_draw, at_depth_one, at_depth_three in [
                ("7k/8/8/8/8/8/8/K2Q4", "w", "a1b2", "d1b1", "d1c1"),
                ("k2q4/8/8/8/8/8/8/7K", "b", "a8b7", "d8d1", "d8d2")]:
            for clock in [98, 99, 100, 101, 2147483647]:
                self.send(f"ucinewgame\nposition fen {board} {side} - - {clock} 1\n")
                # At 98, one quiet move leaves a position to evaluate. At 99,
                # every quiet move reaches the draw threshold in the child.
                bestmove = before_draw if clock == 98 else at_depth_one
                self.expect_search(1, "cp", 583 if clock == 98 else 0, bestmove)
                self.send("ucinewgame\n")
                self.expect_search(3, "cp", 0, before_draw if clock == 98 else at_depth_three)
        self.send("quit\n")
        self.expect_exit()

    def test_fifty_move_draw_pv_stops_at_threshold(self):
        self.send("position fen 7k/8/8/8/8/8/8/K2Q4 w - - 99 1\ngo depth 3\n")
        for depth, seldepth, move in [(1, 1, "d1b1"), (2, 2, "d1b1"), (3, 2, "d1c1")]:
            self.assertEqual(self.read_search_info(depth, seldepth), ("cp", 0, 23 * depth, [move]))
        self.expect("bestmove d1c1")
        # The PV can end with legal replies and unequal material: it is a
        # counter draw, not stalemate or a stand-pat material evaluation.
        self.send("position fen 7k/8/8/8/8/8/8/K2Q4 w - - 99 1 moves d1c1\n")
        self.assertTrue(self.read_moves())
        self.expect_eval(-900)
        self.expect_state({"a1": "K", "c1": "Q", "h8": "k"}, side="b", halfmove=100)
        self.send("quit\n")
        self.expect_exit()

    def test_fifty_move_resets_and_large_counter_preservation(self):
        for clock in [99, 100, 2147483647]:
            for pieces, side, bestmove in [({"a1": "K", "h8": "k", "e2": "P"}, "w", "e2e4"),
                                           ({"h1": "K", "a8": "k", "e7": "p"}, "b", "e7e5")]:
                fen = fen_with_pieces(pieces, side).replace("0 1", f"{clock} 2147483647")
                self.send("position fen " + fen + "\n")
                self.expect_search(2, "cp", 41, bestmove)
                self.expect_state(pieces, side=side, halfmove=clock, fullmove=2147483647)
        for fen, score, bestmove in [
                ("7k/8/8/8/8/2n5/8/KN6 w - - 99 1", 11, "b1c3"),
                ("kn6/8/2N5/8/8/8/8/7K b - - 99 1", 11, "b8c6"),
                ("7k/4P3/8/8/8/8/8/7K w - - 99 1", 789, "e7e8q"),
                ("7k/8/8/8/8/8/4p3/7K b - - 99 1", 789, "e2e1q")]:
            self.send("position fen " + fen + "\n")
            self.expect_search(2, "cp", score, bestmove)
        self.send("quit\n")
        self.expect_exit()

    def test_fifty_move_check_and_checkmate_priority(self):
        for clock in [99, 100, 101, 2147483647]:
            for board, side, bestmove in [("7k/8/5KQ1/8/8/8/8/8", "w", "g6g7"),
                                          ("8/8/8/8/8/5kq1/8/7K", "b", "g3g2")]:
                self.send(f"position fen {board} {side} - - {clock} 1\n")
                self.expect_search(2, "mate", 1, bestmove)
            self.send(f"position fen 7k/2p5/5K2/8/8/8/8/7R b - - {clock} 1\n")
            self.expect_search(2, "cp", 0, "h8g8", nodes=2)
            for board, kind in [("k7/1Q6/2K5/8/8/8/8/8", "mate"),
                                ("k7/8/1QK5/8/8/8/8/8", "cp")]:
                self.send(f"position fen {board} b - - {clock} 1\n")
                self.expect_search(2, kind, 0, "0000", nodes=0)
        self.send("quit\n")
        self.expect_exit()

    def test_repetition_requires_repeated_game_history(self):
        base = "position fen 4r2k/8/8/8/8/8/8/KN6 w - - 0 1"
        cycle = "b1a3 h8g8 a3b1 g8h8"
        for moves, nodes in [("", 43), (" moves " + cycle, 31)]:
            self.send(base + moves + "\n")
            self.expect_search(1, "cp", -61, "b1c3", nodes=nodes)
        self.send(base + " moves " + cycle + " " + cycle + "\n")
        for nodes in [25, 17]:
            self.expect_search(3, "cp", 0, "b1a3", nodes=nodes)
            self.expect_state({"a1": "K", "b1": "N", "e8": "r", "h8": "k"},
                              halfmove=8, fullmove=5)
        # The same board and clocks in FEN do not supply the preceding moves.
        self.send("ucinewgame\nposition fen 4r2k/8/8/8/8/8/8/KN6 w - - 8 5\n")
        self.expect_search(1, "cp", -59, "b1c3", nodes=43)
        self.send("position startpos\n")
        self.expect_search(2, "cp", 87, "e2e4", nodes=56)
        self.send("quit\n")
        self.expect_exit()

    def test_upcoming_repetition_at_depth_four(self):
        self.send("position fen 7k/8/8/8/8/8/8/KN2R3 w - - 0 1 moves b1a3 h8g8 a3b1 g8h8\n")
        self.send("go depth 4\n")
        for depth in range(1, 4):
            self.read_search_info(depth)
        self.assertEqual(self.read_search_info(4), ("cp", 572, 213, ["a1b2", "h8h7", "b1c3"]))
        self.expect("bestmove a1b2")
        self.send("quit\n")
        self.expect_exit()

    def test_completed_repetition_at_depth_three(self):
        self.send("position fen 7k/8/8/8/8/8/8/KN5n w - - 0 1"
                  " moves b1a3 h8g8 a3b1 g8h8 b1a3 h8g8 a3b1\n")
        self.send("go depth 3\n")
        self.read_search_info(1)
        self.read_search_info(2)
        self.assertEqual(self.read_search_info(3), ("cp", 0, 50, ["g8h8"]))
        self.expect("bestmove g8h8")
        self.send("quit\n")
        self.expect_exit()

    def test_invalid_position_preserves_repetition_history(self):
        base = "position fen 4r2k/8/8/8/8/8/8/KN6 w - - 0 1"
        cycle = "b1a3 h8g8 a3b1 g8h8"
        self.send(base + " moves " + cycle + " " + cycle + "\n")
        self.send(base + " moves b1a3 h8g8 a3b1 bad\n")
        self.expect("info string Cannot play move bad")
        self.expect_search(1, "cp", 0, "b1a3", nodes=5)
        self.expect_state({"a1": "K", "b1": "N", "e8": "r", "h8": "k"},
                          halfmove=8, fullmove=5)
        self.send("quit\n")
        self.expect_exit()

    def test_long_game_history_and_zeroing_move(self):
        cycle = "g1f3 g8f6 f3g1 f6g8"
        self.send("position startpos moves " + " ".join([cycle] * 30) + "\n")
        expected = START_POSITION.copy()
        expected[12] = "Halfmove clock: 120"
        expected[13] = "Fullmove number: 61"
        self.expect_position(expected)
        # Appending a pawn move clears the old reversible history, and the
        # result agrees with loading that new position directly from FEN.
        self.send("position startpos moves " + " ".join([cycle] * 30) + " e2e4\ngo depth 2\n")
        reports = [self.read_search_info(depth) for depth in [1, 2]]
        self.expect("bestmove " + reports[-1][3][0])
        self.send("ucinewgame\nposition fen rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq e3 0 61\ngo depth 2\n")
        self.assertEqual([self.read_search_info(depth) for depth in [1, 2]], reports)
        self.expect("bestmove " + reports[-1][3][0])
        self.send("quit\n")
        self.expect_exit()

    def test_go_validation_and_counter_preservation(self):
        self.send("position fen " + SAMPLE_FEN + "\n")
        for command in ["go", "go infinite", "go movetime 100", "go depth", "go depth 0",
                        "go depth 14", "go depth -1", "go depth 1x", "go depth 1 extra",
                        "go depth 2147483648"]:
            self.send(command + "\n")
            self.expect("info string Invalid go command: expected go depth 1..13")
            self.expect_position(SAMPLE_POSITION)
        for pieces in [{}, {"a1": "K"}, {"a8": "k"},
                       {"a1": "K", "h1": "K", "a8": "k"}]:
            self.send("position fen " + fen_with_pieces(pieces) + "\ngo depth 1\n")
            self.expect("info string Cannot search: expected exactly one king of each color")
        self.send("position fen " + START_FEN.replace("0 1", "2147483647 2147483647") + "\n")
        self.expect_search(1, "cp", 87, "e2e4", nodes=35)
        expected = START_POSITION.copy()
        expected[12] = "Halfmove clock: 2147483647"
        expected[13] = "Fullmove number: 2147483647"
        self.expect_position(expected)
        self.send("quit\n")
        self.expect_exit()

    def test_line_length_boundary(self):
        self.send(" " * 4088 + "isready\n")  # Exactly 4095 bytes.
        self.expect("readyok")
        self.send("isready" + " " * 4089 + "\n")  # One byte too many.
        self.send(" " * 4095 + "quit\nisready\n")
        self.expect("readyok")
        self.send("quit\n")
        self.expect_exit()

    def test_empty_input(self):
        self.engine.stdin.close()
        self.expect_exit()

    def test_final_command_without_newline(self):
        self.send("isready")
        self.engine.stdin.close()
        self.expect("readyok")
        self.expect_exit()

    def test_oversized_final_line(self):
        self.send(" " * 4095 + "quit")
        self.engine.stdin.close()
        self.expect_exit()


if __name__ == "__main__":
    unittest.main()
