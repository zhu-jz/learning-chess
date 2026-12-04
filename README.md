# Learning Chess

A chess engine built one small, readable C lesson at a time. We use ordinary
functions, arrays, structures, and explicit control flow, with explanations for
the decisions that are not obvious from the code.

Our eventual target is to reproduce the engine in
`minifish-reference-2026-11-05`: ordinary chess, one search worker, and exact
fixed-depth search results under matching settings and initial state. This
includes each iteration's node count, score, bounds, selective depth, principal
variation, and final best move and ponder move. Elapsed time and search speed
are excluded. Intermediate lessons do not yet reproduce the full engine.

## Lesson 1: talking to a chess GUI

UCI (Universal Chess Interface) is a text protocol. A GUI writes one command
per line to the engine's standard input; the engine answers on standard output.
The first lesson introduced the initial conversation:

| Command | Response |
| --- | --- |
| `uci` | Engine identification, followed by `uciok` |
| `isready` | `readyok` |
| `quit` | Exit successfully |

Empty lines and unknown commands are ignored. End of input also exits cleanly.
In lesson 1 there was no move selection or search; `isready` simply confirmed
that the command loop was ready. Lesson 14 adds a bounded search command.

`main.c` contains the whole program. `read_command` reads a complete line before
the loop examines its first word. Spaces, tabs, and Windows carriage returns
are accepted as separators. The buffer holds at most 4095 bytes before the
newline. Longer lines are consumed and ignored in full: a trailing `quit`, for
example, must never become a separate command. A final line without a newline
is also handled.

After a response, `fflush(stdout)` sends buffered output immediately. This
matters when a GUI connects through pipes and waits for a reply before sending
anything else.

## Lesson 2: representing the board

`struct Position` now holds an array of 64 squares. Each element stores a named
piece value from `enum Piece`, or `EMPTY`. An enum gives names to integer values;
`EMPTY` is zero, and the following names receive successive values.

Files (columns a through h) and ranks (rows 1 through 8) are counted from zero
inside the program. We locate a square with `rank * 8 + file`:

| Square | File | Rank | Array index |
| --- | --- | --- | --- |
| a1 | 0 | 0 | 0 |
| h1 | 7 | 0 | 7 |
| a2 | 0 | 1 | 8 |
| e1 | 4 | 0 | 4 |
| h8 | 7 | 7 | 63 |

`set_start_position` clears the board, then places both back ranks and the
pawns. It receives the address of the position (`&position`), so assignments
through `position->board` change that position rather than a separate copy.
In lesson 2 the position stored only piece placement. Lesson 3 adds the
side to move and other state needed to describe a chess game.

The new `d` command displays the board. This is a manual inspection command,
not a standard UCI command. Enter it while the engine is running:

```text
8 r n b q k b n r
7 p p p p p p p p
6 . . . . . . . .
5 . . . . . . . .
4 . . . . . . . .
3 . . . . . . . .
2 P P P P P P P P
1 R N B Q K B N R
  a b c d e f g h
```

Uppercase letters represent White's pieces, lowercase letters represent
Black's, and a dot marks an empty square. `N` means knight; `K` means king.
`print_board` visits the ranks in reverse order to show Black at the top and
White at the bottom. Its `const` parameter prevents it from changing the board
through that pointer.

The engine initializes the starting position at startup. The display above
shows the board portion; lesson 3 adds the position's other fields below it.

## Lesson 3: reading a position from FEN

FEN (Forsyth-Edwards Notation) describes a position with six fields. For example:

```text
r3k2r/8/8/3pP3/8/8/8/R3K2R w Kq d6 17 42
```

| Field | Example | Meaning |
| --- | --- | --- |
| Pieces | `r3k2r/.../R3K2R` | Ranks 8 to 1, separated by `/`; digits count empty squares |
| Side to move | `w` | `w` for White, `b` for Black |
| Castling rights | `Kq` | White kingside and Black queenside rights |
| En passant target | `d6` | Target square after a pawn's two-square advance |
| Halfmove clock | `17` | Plies since the last pawn move or capture |
| Fullmove number | `42` | Starts at 1 and increases after Black's move |

Castling uses the letters `KQkq`, in that order, omitting unavailable rights.
A single `-` means no rights or no en passant target. A castling right does not
mean castling is legal immediately. FEN records an en passant target even when
no opposing pawn can capture there. These conventions come from the
[FEN specification, section 16.1](https://www.saremba.de/chessgml/standards/pgn/pgn-complete.htm#c16.1).

Try these commands in the running engine:

```text
position fen r3k2r/8/8/3pP3/8/8/8/R3K2R w Kq d6 17 42
d
position startpos
d
quit
```

The first `d` shows the supplied board followed by:

```text
Side to move: White
Castling: Kq
En passant: d6
Halfmove clock: 17
Fullmove number: 42
```

`position startpos` restores every field to its initial value. Successful
`position` commands do not print a response; use `d` to inspect the result.

`read_position_command` continues splitting the command line with `strtok`.
Calling `strtok` with `NULL` continues from its previous location; the six
field pointers refer to words inside the existing line buffer. `read_fen`
then reads those fields explicitly, in order. Castling rights are four integer
flags, and an en passant square of `-1` means no target.

The parser checks eight ranks of eight squares, piece letters, side, castling
syntax, and en passant coordinates. The target must be on rank 6 with White
to move or rank 3 with Black to move. Counters must contain decimal digits,
fit in an `int`, and have a fullmove number of at least 1. `read_number` checks
for overflow before multiplying by ten, so even very long input is safe.
These are format checks, not a full chess legality check: king counts, check,
and whether pieces support the claimed rights will be addressed with the rules.

All parsing happens in a temporary `struct Position`. Only a successful command
reaches `*position = next`, which copies the entire structure, including its
arrays. A malformed command prints `info string Invalid position command`
and preserves the previous position. Lesson 3 rejected trailing text and move
lists too; lesson 11 adds support for `position ... moves ...`.

## Lesson 4: detecting attacked squares

`is_square_attacked` answers whether a given color attacks a square. It scans
the 64 squares, finds pieces of that color, and asks `piece_attacks_square`
whether each piece reaches the target. Both functions inspect the position
without changing it, and the answer is independent of whose turn it is.

The new `attacked` inspection command takes a square and `white` or `black`.
Like `d`, this is an extra command for studying the engine, not standard UCI.
For example:

```text
position startpos
attacked e3 white
attacked e4 white
attacked e6 black
```

The replies are:

```text
info string attacked e3 white yes
info string attacked e4 white no
info string attacked e6 black yes
```

The pawns on d2 and f2 attack e3. Their ability to move forward is a separate
rule. The parser requires a square from a1 to h8, a color, and no extra words;
invalid input reports `info string Invalid attacked command`.

For each piece, the code subtracts the starting file and rank from the target
file and rank. The signs show direction; `abs` from `<stdlib.h>` gives the
distances. This keeps the two board dimensions explicit: h1 and a2 are adjacent
array entries, but their files are seven columns apart.

| Piece | Attack pattern |
| --- | --- |
| White pawn | One file sideways and one rank upwards |
| Black pawn | One file sideways and one rank downwards |
| Knight | One file and two ranks, or two files and one rank |
| King | One square in any direction |
| Bishop | Equal file and rank distances |
| Rook | Same file or same rank |
| Queen | Bishop or rook pattern |

A piece never attacks its own square. For bishops, rooks, and queens, matching
the pattern is only the first step. The code then walks towards the target,
one square at a time. Any intervening piece blocks the attack. The walk stops
before the target, so the first occupied square is still attacked or defended.
Because alignment is checked first and both endpoints are valid, the walk
stays on the board. Knights skip this walk and can jump over pieces.

Attack detection is not legal move generation. Pawns attack empty diagonal
squares, kings attack adjacent squares, and pinned pieces still count as
attackers. The latter rule is explicit in
[FIDE's Laws of Chess, article 3.1.3](https://handbook.fide.com/chapter/e012023).
We also count a friendly occupied target as defended. These conventions will
let us test a king's safety after making a candidate move. This lesson does
not yet generate moves or report check automatically.

## Lesson 5: detecting check

Check detection builds directly on attack detection: find the king's square,
then ask whether the opposing color attacks it. `find_king` scans the board
for the requested king. `is_in_check` selects the opponent and calls
`is_square_attacked`, so it needs no new piece movement rules.

The new `check white` and `check black` inspection commands ask about the named
color, regardless of whose turn it is. Like `attacked`, these are extra study
commands, not standard UCI. For example:

```text
position fen k3r3/8/8/8/8/8/8/4K3 w - - 0 1
check white
check black
```

The black rook on e8 attacks the white king on e1, giving these replies:

```text
info string check white yes
info string check black no
```

`is_in_check` returns `1` for check and `0` for no check. Our FEN reader also
accepts incomplete study positions, so there is a third result: `-1` means
the requested color has no king or more than one king. `find_king` scans beyond
the first match to catch duplicates, and `is_in_check` handles this error before
using the square as a board index. The command then reports, for example:

```text
info string Cannot check white: expected exactly one king
```

In C, any nonzero value is true, including `-1`. The command therefore tests
the error result explicitly before printing yes or no. This distinction keeps
an invalid king count from being mistaken for check or a safe king.

Only the requested color's king count is checked. This is an inspection of
that king, not a full position validator: adjacent kings can both report check,
and a pinned enemy piece still counts as an attacker. Neither the position nor
its side to move changes. Checkmate and stalemate will require legal move
generation in later lessons.

## Lesson 6: ordinary non-pawn moves

`struct Move` holds two square indices, `from` and `to`. Lesson 6 introduced
`generate_non_pawn_moves` to fill an array of these structures for the side to
move. It covered knights, bishops, rooks, queens, and ordinary one-square king
moves. Lesson 7 extends the same function and renames it `generate_moves`.

The `moves` inspection command takes no arguments. At the starting position:

```text
position startpos
moves
```

At the lesson 6 commit, the response was:

```text
info string moves non-pawn b1a3 b1c3 g1f3 g1h3
```

Each move is printed as its starting square followed by its destination.
Only the four knight moves appeared because pawn moves were outside that lesson.
The `non-pawn` label made that limitation visible. This is an extra study
command; it does not apply moves. Lesson 14 adds the separate UCI `go` command.

The lesson 6 generator considers each starting square, then each destination square.
It skips pieces of the wrong color and pawns, rejects friendly destinations
and king captures, then reuses `piece_attacks_square` to check movement and
blockers. For these pieces, the ordinary movement pattern is the attack
pattern. Pawns will need separate rules for forward moves and captures.

Each remaining candidate goes through `move_keeps_king_safe`. That function
copies the position, clears the starting square, and places the moving piece
on the destination, replacing any captured piece. It keeps the move only when
`is_in_check` returns exactly zero for the moving side. Testing the resulting
board handles pins, capturing a checking piece, blocking a check, and attacks
uncovered when the king vacates its square.

This copy is only for the king-safety test. It does not update the side to move,
clocks, en passant target, or castling rights, because attack detection does not
use them. Complete move application will be a separate lesson. The original
position, including all of its metadata, stays unchanged.

The caller provides an array of `MAX_MOVES` entries and receives a count.
The bound in lesson 6 was deliberately generous: 64 starting squares times 64
destinations. Each pair produced at most one move; lesson 8 expands this bound
for promotions. The function returns `-1` if either color
does not have exactly one king, and the command reports that error explicitly.
It does not otherwise validate whether the position could arise in a game.

The list currently follows increasing source and destination indices. Matching
the reference engine's move order will be a later step toward search parity.
At this stage an empty list meant only that no supported non-pawn moves were
found; it could not establish checkmate or stalemate while pawn moves were missing.

## Lesson 7: pawn advances and ordinary captures

`generate_moves` now includes pawns. Its `pawn_can_move` helper handles their
movement separately from attacks. White advances towards higher ranks and
Black towards lower ranks; the code expresses this with a `direction` of `1`
or `-1`.

A pawn can advance one square on its file if the destination is empty. From
rank 2 for White or rank 7 for Black, it can advance two squares when both the
intermediate square and the destination are empty. A double advance checks
the starting rank, so a pawn farther up the board cannot use it.

For an ordinary capture, the destination must contain an enemy piece and be
one square diagonally forwards. `piece_attacks_square` already describes that
diagonal pattern, so the helper reuses it. The generator's shared checks still
exclude friendly targets and king captures. Pawns cannot capture forwards or
move diagonally into an empty square.

In lesson 7 the `moves` response began with `info string moves ordinary`. At the
starting position it lists 20 moves: four knight moves and sixteen pawn
advances. For example, to inspect just a pawn and the two kings:

```text
position fen 7k/8/8/8/8/8/4P3/7K w - - 0 1
moves
```

At the lesson 7 commit, the response was:

```text
info string moves ordinary h1g1 h1g2 h1h2 e2e3 e2e4
```

Every candidate still passes through `move_keeps_king_safe`. A pinned pawn
may advance if it continues to shield its king, but may not expose that king
by capturing sideways. A pawn can also answer check by blocking an attack or
capturing the checking piece. For a double advance, king safety is tested on
the final board, not on a hypothetical board with the pawn stopped halfway.

Lesson 7 omitted promotions, en passant, and castling. Pawn moves to the last
rank were omitted entirely until `Move` could record a promotion piece.
Lesson 8 adds those moves. Pawns already on an end rank in a study position
still produce no moves.

Move generation continues to leave the position unchanged. Lesson 11 adds
move application, including updating clocks and other position fields.

## Lesson 8: promotions

`Move` now has a `promotion` field. For an ordinary move it is `EMPTY`; for a
promotion it holds the new colored piece, such as `WHITE_QUEEN` or
`BLACK_KNIGHT`. Storing the actual piece makes updating the copied board a
single assignment.

`pawn_can_move` now permits a pawn to reach its last rank. Once the generator
finds such a candidate, it emits four choices: knight, bishop, rook, and queen.
The two explicit promotion arrays list the allowed pieces for each color.
There is no choice to remain a pawn or become a king. The same loop handles
both forward promotions and capture promotions.

Every choice passes through `move_keeps_king_safe`. After moving the pawn and
removing any captured piece, that function replaces the pawn with the chosen
piece on the temporary board. The original position remains unchanged.

Move printing adds a lowercase `n`, `b`, `r`, or `q` suffix for either color.
For example, `e7e8q` promotes White's pawn to a queen, while `e2e1n` promotes
Black's pawn to a knight. `tolower` from `<ctype.h>` converts our colored piece
symbol to the lowercase suffix. Ordinary moves still have four characters.

Try:

```text
position fen 7k/4P3/8/8/8/8/8/7K w - - 9 12
moves
```

At the lesson 8 commit, the response was:

```text
info string moves partial h1g1 h1g2 h1h2 e7e8n e7e8b e7e8r e7e8q
```

Lesson 8 introduced the `partial` label because en passant and castling were
still missing. Lessons 9 and 10 add those moves; lesson 11 adds complete move
application.

`MAX_MOVES` is now `64 * 64 * 4`: at most four choices per pair of squares.
This simple bound continues to accommodate unusual study positions. It uses
more space than a practical chess engine needs, but its safety is easy to see.
Choices currently appear in knight, bishop, rook, queen order; matching the
reference's move ordering remains a later step toward search parity.

## Lesson 9: en passant

An en passant capture moves a pawn diagonally into an empty square and removes
the opposing pawn beside its starting square. Unlike an ordinary capture, the
captured piece is not on the destination. `Move` therefore gains an
`en_passant_capture_square` field. It is `-1` for other moves, or the square of
the pawn to remove for en passant.

`find_en_passant_capture` checks that the destination matches the position's
FEN target and is empty. White must move from rank 5 to rank 6; Black must move
from rank 4 to rank 3. The pawn must attack the target diagonally, and an opposing
pawn must occupy the square just behind it. The function returns that captured
square, or `-1` when the conditions do not hold.

The generator accepts either an ordinary pawn move or a valid en passant
candidate. It records the extra capture square before calling
`move_keeps_king_safe`. The copied board now changes in three places: the
capturing pawn leaves its starting square, arrives at the target, and the
captured pawn disappears. Only then does the code test for check.

That order matters. Removing two pawns from a rank can uncover a rook's attack
on the king. Removing the captured pawn can uncover a bishop's diagonal.
Conversely, en passant can answer check by removing the checking pawn or by
placing the capturing pawn between a sliding piece and the king. The existing
attack detector handles all of these cases on the resulting board.

Try:

```text
position fen 7k/8/8/3pP3/8/8/8/7K w - d6 0 1
moves
```

At the lesson 9 commit, the response was:

```text
info string moves partial h1g1 h1g2 h1h2 e5d6 e5e6
```

The en passant move is printed simply as `e5d6`, with no extra suffix. The
inspection command still leaves the position unchanged, including its FEN
target. The reader trusts that target as supplied history; it does not prove
that the preceding move was a double pawn advance. The new board checks reject
an absent or incorrect captured pawn. An occupied destination may still be an
ordinary capture, but it never removes a second piece as en passant.

En passant is available only immediately after the opposing double advance.
Lesson 11 maintains that lifetime by setting and clearing the target after
moves. Loading a FEN without the target also removes the opportunity.
Lesson 9 kept the `partial` label until castling was added.

## Lesson 10: standard castling

Castling moves the king two squares towards a rook, then places that rook on
the square the king crossed. We support standard chess: White's king starts
on e1 and Black's on e8, with rooks on the a- or h-file. Chess960 is outside
this project's current scope.

`Move` gains `rook_from` and `rook_to`, both `-1` for other moves. For example,
White's kingside castle records king movement e1-g1 and rook movement h1-f1.
The printed move is simply `e1g1`. The other castles print as `e1c1`, `e8g8`,
and `e8c8`.

`prepare_castling_move` checks the corresponding FEN right, the king's home
square, and a matching rook on its home square. Every square between them
must be empty. It then checks the king's starting square and tests the crossing
square on a copy with the king moved and the rook still at home. If these
checks pass, it records the rook movement. The generator's usual
`move_keeps_king_safe` call checks the final board, now with both pieces moved.

The three king squares must be safe. The rook's square may be attacked.
On the queenside, b1/b8 must be empty but need not be safe, since the king
crosses d1/d8 and finishes on c1/c8. These distinctions follow
[FIDE's castling rules, article 3.8.2](https://handbook.fide.com/chapter/e012023).

Try:

```text
position fen r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1
moves
```

The list contains 26 moves, including `e1c1` and `e1g1`. Changing the active
color to `b` gives Black's 26 moves, including `e8c8` and `e8g8`.

All standard move types are now represented, so responses begin with
`info string moves legal`. This describes moves from a valid standard-chess
position. The FEN reader still permits study boards that could not arise in
a game, and move generation is not a complete position validator.

Generation remains read-only: castling rights, clocks, and the actual board
do not change when `moves` is called. As with en passant history, the engine
trusts the supplied FEN rights. Updating those rights when a king or rook moves,
or a rook is captured, is covered by lesson 11. This lesson adds neither
game-result reporting nor search.

## Lesson 11: applying moves and reading move lists

The engine now accepts move sequences after either starting-position form:

```text
position startpos moves e2e4 e7e5 g1f3 b8c6 f1b5
d
position fen 7k/3p4/8/4P3/8/8/8/7K b - - 9 12 moves d7d5 e5d6
d
```

The first sequence reaches the position after 3. Bb5, with Black to move,
a halfmove clock of 3, and fullmove number 3. The second sequence includes
White capturing en passant; the white pawn finishes on d6 and the black pawn
disappears from d5. Black is then to move at fullmove number 13.

`play_uci_move` generates the legal moves and compares their coordinate strings
with the next input word. The selected `Move` already contains any promotion,
en passant, and castling details. This keeps the command parser from having to
duplicate the chess rules. `move_to_string` is shared by this matching step and
the `moves` inspection command. Promotion suffixes must be lowercase and are
required when promoting; castling uses the king's start and destination.

`move_pieces` contains the board changes shared by king-safety testing and full
move application. `apply_move` saves the moving and captured pieces before
changing the board, then updates the rest of the position:

- A king move removes both of that color's castling rights.
- A rook leaving its home square, or being captured there, removes the
  corresponding right. Returning a piece never restores a right.
- Every move clears the old en passant target. A double pawn advance sets
  the crossed square as the new target, even without a potential capturer.
- Pawn moves and captures reset the halfmove clock; other moves increment it.
- Black's move increments the fullmove number. Every move changes the turn.

The king-safety test continues to use only `move_pieces` on a copy: it asks about
the moving side's king before changing turns. Full application uses the same
board operations and adds the metadata updates, so special moves have only one
piece-placement implementation.

The whole `position` command is atomic. The parser loads its starting position
and plays all supplied moves on a temporary structure. Only when every move
succeeds does it replace the current position. For example, an illegal third
move leaves the engine's previous position unchanged, rather than installing
the position after the first two moves. Errors report
`info string Cannot play move <token>`. An empty `moves` list is accepted.

The existing FEN reader accepts counters up to `INT_MAX`. `apply_move` checks
before incrementing either counter and refuses a move that would overflow,
without changing anything. A pawn move or capture can still reset a maximum
halfmove clock. Counter overflow produces the same command error as an invalid
or illegal move. Ordinary game counters do not approach this boundary.

Successful commands remain silent; use `d`, `check`, or `moves` to inspect the
result. Lesson 11 updates current position state. Later lessons build search
and draw handling on top of it.

## Lesson 12: counting legal move sequences with perft

`perft` counts legal move sequences of exactly a given length. It combines
move generation and move application, making it a useful check before adding
search. It does not evaluate positions or choose a move.

Try:

```text
position startpos
perft 3
```

The response is:

```text
info string perft depth 3 nodes 8902
```

Depth is measured in plies: one move by either player. At depth 0 there is
exactly one sequence, the empty sequence, so the answer is 1. At depth 1 the
answer is the number of legal moves. At greater depths the function applies
each move to a copy and recursively counts the remaining moves. Adding the
child counts gives the result. A position with no legal moves contributes zero
at any positive depth, even if it was reached before the requested depth.

This counts the final positions of move sequences, not distinct boards. Two
different sequences reaching the same board are counted separately. Perft
does not stop for repetition, move-count draws, or insufficient material.
These counts are also different from the nodes visited by a searching engine.

The recursive function calls `generate_moves` and `apply_move` directly. Each
child has its own copied `Position`, so there is no undo operation and the
original position stays unchanged. The command resets the two move counters
on its root copy: they do not affect legal moves, and this avoids overflow
when a supplied FEN already has maximum counters. Board state, side to move,
castling rights, and the en passant target are preserved on that copy.

The large `MAX_MOVES` array cannot safely be a local array at every recursive
level. This lesson introduces `malloc` to obtain its storage from the heap.
The returned pointer is checked against `NULL` before use, and every exit
after allocation calls `free`. Only the lists on the active recursion path
remain allocated. Parent and child lists are separate, so generating replies
cannot overwrite the moves the parent is still visiting.

The result uses `unsigned long long`, with a check before each addition.
An allocation or counting failure reports `info string Cannot complete perft`
without printing a partial result. The command accepts depths 0 through 6,
requires exactly one king of each color, and rejects extra arguments. The
depth limit bounds recursion; large traversals can still take time. Perft runs
synchronously, so begin with small depths when inspecting a new position.

The tests use the same four fixtures as the reference snapshot's
[test_engine.py](minifish-reference-2026-11-05/test_engine.py):

| Position | Depth | Nodes |
| --- | ---: | ---: |
| Starting position | 4 | 197,281 |
| Castling (Kiwipete) | 3 | 97,862 |
| En passant endgame | 4 | 43,238 |
| Promotion position | 3 | 9,467 |

All four counts match. This verifies those move trees; exact search parity
still requires the reference evaluation, ordering, and search algorithms in
later lessons.

## Lesson 13: material evaluation

`evaluate` gives the position a simple material score. This is a teaching
evaluator for the first search lessons, not the reference engine's NNUE
evaluation. Its deliberately simple piece values are:

| Piece | Value in centipawns |
| --- | ---: |
| Pawn | 100 |
| Knight | 300 |
| Bishop | 300 |
| Rook | 500 |
| Queen | 900 |
| King | 0 |

One centipawn is one hundredth of our pawn value. These numbers are fixed
weights for this lesson, not a claim that a piece has the same practical worth
in every position. The king has no material price: it cannot be traded, and
search handles checkmate separately in lesson 14. Empty squares also contribute zero.

The function scans the board, adds White's material, and subtracts Black's.
It then negates the result if Black is to move. A positive score therefore
means a material advantage for the side to move; a negative score means a
material disadvantage. This convention will let negamax search reverse the
sign when considering the opponent's reply.

The new `eval` inspection command takes no arguments. For example:

```text
position fen 7k/8/8/8/8/8/4P3/7K w - - 0 1
eval
position fen 7k/8/8/8/8/8/4P3/7K b - - 0 1
eval
```

The replies are:

```text
info string eval material cp 100
info string eval material cp -100
```

Both describe the same material advantage for White. The sign changes because
the side to move changes. The initial position scores zero, as do positions
with balanced material under these weights.

The evaluator reads the board and side to move without modifying the position.
It ignores piece placement, mobility, king safety, clocks, castling rights,
and the en passant target. It also does not validate king counts or determine
checkmate, stalemate, or draws. Even a checkmated position receives only its
material score from `eval`; terminal game results belong to search.

The `material` label makes the command's scope explicit. No NNUE network is
loaded and these scores are not expected to match Minifish yet.

## Lesson 14: fixed-depth negamax search

The engine can now choose a move using `go depth N`, for depths 1 through 4.
For example:

```text
position startpos
go depth 2
```

The response in lesson 14 was (lesson 15 reduces the node count):

```text
info depth 2 score cp 0 nodes 421
bestmove b1a3
```

In this lesson, `negamax` examines every legal move, applies it to a copied
position, and calls itself with one less ply remaining. The child reports a
score from the opponent's perspective, so the parent negates it. The move with the greatest
negated score is the parent's best move. This single rule handles both colors.

At depth zero the function uses the material evaluator, but first checks
whether there are any legal moves. No moves while in check means checkmate;
no moves without check means stalemate. Checking these cases before evaluating
material is essential for recognizing a mate on the final searched move.

Checkmate scores use `-MATE_SCORE + ply`, where `ply` is the distance from the
search root. `MATE_SCORE` is 100,000, larger than any possible material score
under the teaching weights. After signs alternate back to the root, a shorter
winning mate scores higher than a longer one. When all choices lose to mate,
the engine prefers delaying it. Stalemate scores zero.

The command reports material results as `score cp`, from the root side's
perspective. Forced mates are reported as `score mate` in whole moves: positive
for a winning mate, negative for a losing mate. A root that is already
checkmated reports `mate 0`. Both a checkmated root and a stalemated root return
`bestmove 0000`, because no legal move exists.

In lesson 14, `SearchResult` holds the score, chosen move, and a flag saying
whether a move was selected. Lesson 19 replaces that move and flag with a
move sequence and its length. Terminal positions and the original depth-zero
leaves have no selected move.
The function returns success separately so allocation or counter failures are
not mistaken for chess scores. Lists are allocated and freed as in perft.

Each invocation counts as one search node, including the root and depth-zero
leaves. Starting-position depth two therefore visits `1 + 20 + 400 = 421`
nodes. These are search-node counts, not perft's final-leaf counts. Strictly
greater scores replace the best move; ties keep the first generated move.
Thus `b1a3` wins the starting-position tie by enumeration order, not because
the material evaluator understands opening development.

This first search is deliberately limited. It has no alpha-beta pruning,
quiescence search, move ordering, iterative deepening, or NNUE. It handles
checkmate and stalemate, but does not yet adjudicate repetition, move-count
draws, or insufficient material. In lesson 14, counters are normalized on the
root copy, as in perft, while the current position stays unchanged. Lesson 21
keeps the halfmove clock for draw detection. These teaching scores and node
counts are not yet expected to match Minifish's search.

The command runs synchronously and accepts only `go depth 1` through
`go depth 4`. Other limits and extra arguments are rejected. During a search,
input commands wait until it finishes; `stop`, clock-based play, and responsive
input handling belong to later lessons. The depth cap keeps the
teaching search bounded. Reported depth is the requested limit, even when a
terminal root finishes immediately.

## Lesson 15: skipping branches with alpha-beta pruning

Alpha-beta pruning keeps the same fixed-depth answer while avoiding work that
cannot improve the root's choice. The search still uses negamax, copied
positions, material evaluation, and the same move order. The change adds two
integer parameters and a stopping condition to the existing loop.

`alpha` is the score threshold we need to improve. `beta` is the threshold
where the caller already has enough information to reject this branch.
For example, suppose the root has found a move worth 100. While examining
another move, we find an opponent reply worth -50 to the opponent, or 50 to
the root. The opponent can choose that reply, so this root move is worth at
most 50. There is no need to examine the opponent's remaining replies: the
root already has its 100-point alternative.

Changing sides negates scores and reverses their order. A parent's window
`alpha, beta` therefore becomes `-beta, -alpha` in the recursive call.
After each reply, we negate its score, update the best result, and raise
`alpha` if the score improves it. Once `alpha >= beta`, we stop the loop.
Equality is enough: a tied alternative cannot replace our first choice.
The move list is freed after the loop, including when it ends early.

The function returns the best score it encountered, even if that score lies
outside the original window. This convention is called *fail-soft*. An
internal call's score need not be exact: a result at or below its original
alpha is an upper bound, and a result at or above beta is a lower bound.
A result strictly inside the window is exact. The caller needs these bounds
only to decide whether to continue searching a branch.

At the root, the window starts at `-INFINITE_SCORE, INFINITE_SCORE`, beyond
every material and mate score. The root result is exact. A later root move
whose bound merely ties the best score cannot replace it, because the move
update still uses a strict `>` comparison. The chosen move therefore matches
exhaustive negamax with the same move order, including its first-move tie rule.
Lesson 16 changes that order and can therefore select a different tied move.

Starting-position `go depth 2` now prints:

```text
info depth 2 score cp 0 nodes 60
bestmove b1a3
```

The first root move visits its child and all 20 replies. Each of the other
19 root moves needs only its child and one reply to establish a tie:
`1 + 21 + 19 * 2 = 60` nodes. Our node definition is unchanged; skipped
recursive calls simply do not contribute to the count.

These counts describe lesson 15, before adding move ordering:

| Starting-position depth | Exhaustive negamax | Alpha-beta |
| --- | ---: | ---: |
| 1 | 21 | 21 |
| 2 | 421 | 60 |
| 3 | 9,323 | 546 |
| 4 | 206,604 | 2,215 |

The lesson 15 tests retain scores and chosen moves recorded from lesson 14's
exhaustive engine, and check that pruning never visits more nodes on those deeper fixtures.
Some trees offer no opportunity to prune, so their counts stay the same.
They cover opening play, castling rights, recaptures, promotions, en passant,
and winning and losing mates. Starting-position node counts are also exact
regressions for this move order and pruning rule.

The search still accepts depths 1 through 4 and runs synchronously. The earlier
limitations on evaluation and draw handling remain. Lesson 16 adds move ordering
to improve pruning further. These node counts describe
our teaching search; they do not yet reproduce Minifish.

## Lesson 16: searching captures and promotions first

Alpha-beta can stop a branch sooner when it finds a strong reply early.
`move_priority` gives each move a simple priority: the material gained
immediately by capturing a piece or promoting a pawn. `order_moves` then
places larger priorities first. Both functions use the existing teaching
piece values.

| Move | Priority |
| --- | ---: |
| Quiet move, including castling | 0 |
| Capture a pawn, including en passant | 100 |
| Capture a rook | 500 |
| Capture a queen | 900 |
| Promote to knight or bishop without capturing | 300 - 100 = 200 |
| Promote to rook without capturing | 500 - 100 = 400 |
| Promote to queen without capturing | 900 - 100 = 800 |
| Capture a rook and promote to queen | 500 + 800 = 1,300 |

En passant needs special attention: the destination is empty, so we read the
captured pawn from `en_passant_capture_square`. For a promotion, subtracting
the pawn's value counts only the extra material gained. A capture promotion
gets both contributions. Piece values are the same for both colors.

This priority is a guess about search order. It does not consider whether a
captured piece is defended, the value of the capturing piece, or king safety
beyond the legal-move check already done by the generator. Search still
determines the score. For example, the defended-rook exercise from lesson 14
tries the rook capture first but rejects it after seeing the recapture at
depth two. No moves are removed by ordering.

`order_moves` uses insertion sort. Before iteration `i`, the moves before `i`
are already ordered. Save move `i`, shift each preceding move with a lower
priority one place to the right, then put the saved move into the gap.
Equal priorities are never shifted past each other. This makes the sort
*stable*: it preserves generation order within each priority. It uses a
temporary move and ordinary loops, with no extra array or comparison callback.
For `n` moves it can take roughly `n * n` comparisons; this is a readability
choice, and sorting work is not included in search-node counts.

In lesson 16, search orders its local list after the terminal and depth-zero
checks. Lesson 17 lets depth-zero positions continue with quiescence search.
Leaves that search no children need no sorting. Move generation,
the `moves` command, and perft retain their original enumeration order.

The strict `>` update in negamax now keeps the first **searched** move when
search scores tie. Different priorities can therefore change the chosen
move without changing the score. In the White promotion fixture
`7k/4P3/8/8/8/8/8/7K w - - 0 1`, depth three previously chose `h1g1`:
delaying promotion still reached the same material score. Now `e7e8q` is
searched first and keeps that tie. Equal priorities still use the old
generation order, so repeated searches remain deterministic.

Measured node counts in lesson 16, with the same evaluation and depth limits, are:

| Position and depth | Lesson 15 | With ordering |
| --- | ---: | ---: |
| Starting position, depth 4 | 2,215 | 1,594 |
| After `e4 e5 Nf3 Nc6 Bb5 a6`, depth 3 | 2,609 | 1,013 |
| Kiwipete from lesson 12, depth 3 | 9,067 | 2,542 |

Ordering does not guarantee fewer nodes on every position, and fewer nodes
alone do not guarantee faster execution because sorting also costs work.
The tests check these specific reductions, preserve the earlier exhaustive
scores, and cover capture ties, en passant priority, promotion choices, and
unchanged move lists after search. Changed tied choices were also checked
with the previous engine by playing the new move and searching its replies.

Depth limits, synchronous UCI input, material evaluation, and the earlier draw
limitations are unchanged. This simple priority is not Minifish's complete
move-ordering policy; exact reference parity remains a later target.

## Lesson 17: continuing tactical exchanges with quiescence

A fixed-depth material leaf can stop halfway through a capture exchange.
In our defended-rook example, White can capture a rook with the queen, but
Black's pawn immediately recaptures the queen:

```text
position fen 7k/8/4p3/3r4/8/8/8/K2Q4 w - - 0 1
go depth 1
```

Lesson 16 chose `d1d5` and reported 800 centipawns because it stopped after
the apparent rook gain. The current response is:

```text
info depth 1 score cp 300 nodes 37
bestmove d1b1
```

Quiescence sees `e6d5` beyond the normal horizon and rejects the queen trade.
The ordinary `eval` command still reports material only; the extra tactical
work belongs to search.

We keep one recursive function. While `depth` is positive, `negamax` searches
all legal moves and reduces the remaining depth. At zero, it enters
quiescence mode and leaves the remaining depth at zero in recursive calls.
`ply` continues to increase, recording the real distance from the root.
This shares position copying, alpha-beta bounds, move ordering, and cleanup
without introducing a second copy of the search loop.

Every node first generates the complete legal list and checks for checkmate
or stalemate. An empty capture list would not be enough: there might still
be legal quiet moves. Terminal detection also runs before any material cutoff.

When the side to move is not in check, quiescence starts with the material
score as its baseline. This is called *stand pat*. If that score reaches
beta, the node can return immediately; otherwise it raises alpha if needed.
The search then considers legal captures and all four promotion choices.
En passant counts as a capture even though its destination is empty, and a
promotion counts even without a capture. Quiet non-promoting moves, including
quiet checks, are skipped in this mode.

Stand pat is a search assumption: we assume the player can avoid making the
position worse while declining an unfavorable exchange. It does not actually
pass a turn. This assumption can fail in zugzwang, where every legal move
worsens the position. Quiescence is an approximation, not full minimax over
all moves beyond the depth limit.

When in check, the player must respond, so there is no stand-pat baseline or
stand-pat cutoff. Search starts with `-INFINITE_SCORE` and considers **every**
legal evasion, including king moves and quiet blocks. Captures or promotions
that give check can therefore lead to a longer sequence of replies.

`MAX_SEARCH_PLY` limits the total distance from the root to 64 plies.
Lesson 22 also stops repetition cycles, but long sequences that do not repeat
still need this hard recursion bound.
At the limit, checkmate and stalemate still get their proper scores. Other
positions return material, including positions in check. That emergency
fallback can stop an unresolved exchange; it is a deliberate limitation of
this teaching search, not a declaration of a draw or a legal pass in check.
The bound limits recursion depth, not elapsed time or total node count.

Mate scores still use the actual `ply`. UCI mate detection now allows the
whole 64-ply range, because a mate can be found beyond the requested normal
depth. In lesson 17, `info depth` reports the requested depth. Nodes count
each visited position once, including the horizon and every quiescence continuation;
changing search mode does not count the same position again.

This lesson changes the searched tree, so scores, best moves, and node counts
can differ from lessons 14 through 16. For example, starting-position counts
for separate searches at depths 1 through 4 are 21, 62, 529, and 1,894.
Extending some branches can change later cutoffs, so total nodes need not
increase at every depth.
These are regression counts for our current engine, not Minifish parity.

The UCI tests cover the changed recapture behavior, promotions beyond the
horizon for both colors, deterministic counts, and the existing special moves
and terminal positions. A small C test program also starts search directly
at depth zero and at the recursion boundary. It checks stand-pat cutoffs,
quiet check evasions, en passant, underpromotion to avoid stalemate, mate
distance beyond normal depth, and terminal detection at the cap.

## Lesson 18: reaching the requested depth one step at a time

`go depth N` now searches depths 1, 2, and so on through N. This is called
*iterative deepening*. After each completed iteration, the engine reports its
score and the total nodes visited so far. It sends one `bestmove` after the
last iteration.

For example, in lesson 18, `position startpos` followed by `go depth 3` produced
the following output. Lesson 19 appends a move sequence to each search report.

```text
info depth 1 score cp 0 nodes 21
info depth 2 score cp 0 nodes 83
info depth 3 score cp 0 nodes 612
bestmove b1a3
```

The new loop is in `read_go_command`. Each call to `negamax` starts from the
same root position with a full alpha-beta window and a larger normal depth.
Quiescence still extends tactical lines beyond that depth. Move ordering and
search evaluation are unchanged, so each iteration gives the same answer
as a separate search at that depth in lesson 17.

The node counter starts at zero once per `go` command and is shared by all
iterations. It includes repeated work, including a root visit for each
iteration. Thus the starting-position totals are:

| Completed depth | Nodes in this iteration | Cumulative nodes reported |
| --- | ---: | ---: |
| 1 | 21 | 21 |
| 2 | 62 | 83 |
| 3 | 529 | 612 |
| 4 | 1,894 | 2,506 |

A new `go` command resets the counter. Searching does not play the chosen
move or change the current position. The `perft` command keeps its existing
meaning and output.

Each iteration writes into a temporary `SearchResult`. Only a successful
search replaces the saved result. This matters when a later search fails,
for example because a move-list allocation fails: the engine reports the
error and returns the best move from the last completed iteration. If the
first iteration fails, it reports the error without inventing a result.
An incomplete iteration never produces an `info depth` report.

The saved result is replaced even if the score becomes worse. Deeper search
can uncover a recapture or a forced loss; its result is more informed than
the shallower one. In our defended-rook fixture, depths one and two choose
`d1b1` with score 300, while depth three chooses `d1e1` with score 400. The
final response must use the depth-three move. Another fixture changes from
a material score at depth one to a losing mate score at depth two.

`print_search_info` holds the existing score-formatting code and flushes
standard output after each report. A GUI can therefore display a completed
iteration while the next one runs. Input handling is still synchronous:
`stop` and clock-based play remain later work. The supported depth range is
still 1 through 4.

For now, all requested iterations run, even when a mate is found or the root
has no legal moves. A terminal root visits one node per iteration and ends
with `bestmove 0000`. This keeps the loop simple and its output predictable.
Lesson 18 does not yet use a previous iteration's best move to improve ordering;
lesson 20 adds that step at the root. Iterative deepening provides progress
reports and a completed result to retain when interruption is added later.

Tests check the complete report sequence, cumulative counts, resets between
commands, changing scores and moves, and a single final `bestmove`. The
individual iteration results were also compared with the lesson 17 engine.
Exact Minifish parity remains a later target.

## Lesson 19: reporting the principal variation

A score tells us how the engine rates a position. The *principal variation*,
usually shortened to *PV*, shows the sequence of moves the search chose to
support that score. Each completed iteration now appends a `pv` field:

```text
position startpos
go depth 3
info depth 1 score cp 0 nodes 21 pv b1a3
info depth 2 score cp 0 nodes 83 pv b1a3 a7a5
info depth 3 score cp 0 nodes 612 pv b1a3 a7a5 a1b1
bestmove b1a3
```

Each sequence starts at the root position for that `go` command. The first
move belongs to the side to move; the remaining moves alternate sides.
Coordinates use the same format as `position ... moves`, including a final
promotion letter when needed. Castling uses the king's starting and ending
squares, and en passant uses the capturing pawn's squares.

`SearchResult` now contains `score`, `pv_length`, and `pv`, an ordinary array
of moves. A nonempty array already supplies the chosen move in `pv[0]`, so
we replace the old single-move field and flag rather than maintain duplicate
state. A zero length means there is no continuation selected at that node.

At entry, `negamax` sets the result's length to zero. Whenever a move improves
the best score, the function places that move in slot zero and copies the
child's sequence into the following slots. The new length is the child's
length plus one. For example, if we choose `b1a3` and the child returns
`a7a5 a1b1`, our result becomes `b1a3 a7a5 a1b1`. A tied score keeps the
previous sequence, just as it previously kept the first chosen move.

The array holds `MAX_SEARCH_PLY` moves. At a node at distance `ply`, at most
`MAX_SEARCH_PLY - ply` moves remain before the recursion limit. The child is
one ply closer to that limit, so prepending our move always fits. Terminal
nodes and nodes at the limit return an empty sequence. Stand pat also leaves
an empty sequence unless a searched move improves its score. Only entries
below `pv_length` are read; stale array contents beyond that length are ignored.

PV collection does not change which moves are searched, how they are ordered,
or when alpha-beta cuts off. Scores, node counts, and final best moves are
unchanged from lesson 18. Copying these short arrays adds some work, but makes
the connection between a parent result and a child result explicit.

The displayed line can be longer than the requested normal depth because
it includes quiescence continuations. For example, depth one in
`8/8/8/8/8/5k2/4p3/r6K w - - 0 1` reports `pv h1h2 e2e1q`: the king escape
is the normal search move, and the promotion is found by quiescence. A line
can also be shorter when it reaches a terminal position. The losing-mate
fixture at depth three reports `pv h8h7 g5g7`, ending at checkmate after two
plies. Quiescence stand pat and the recursion fallback remain approximations;
printing a line does not remove those limits on the score.

`print_search_info` prints the saved sequence before flushing the completed
iteration's report. A terminal root omits the `pv` field and ends with
`bestmove 0000`. Otherwise, the final `bestmove` is the first move of the last
completed iteration's PV. Each new iteration builds its own sequence, and a
failed iteration cannot replace the previously completed result.

Tests replay reported sequences through the legal move parser, check their
ending material scores or mate distances, and ensure the final move agrees
with the PV. They cover promotions, underpromotion, en passant, lines extended
by quiescence, terminal roots, and replacing a long line with a shorter one.
The C checks also verify lengths near the recursion limit. Comparisons with
lesson 18 confirm unchanged scores, node counts, and best moves.

PV reporting is another step toward the reference protocol. Lesson 20 uses
its first move to order the next iteration at the root. The remaining PV
moves and ponder reporting are still later work.
Exact Minifish parity remains a later target.

## Lesson 20: trying the previous best root move first

Iterative deepening now reuses one piece of information from its completed
search: the best move at the root. Trying it first in the next iteration can
establish a useful alpha bound sooner and let other branches cut off earlier.
It is still searched normally at the new depth; its old score is not reused.

Before each iteration, `read_go_command` sets a `preferred` move pointer to
`NULL`. After the first iteration, if the completed result has a PV, the
pointer refers to its first move. The next search writes into a separate
result, so the previous result remains available until the iteration completes.
Terminal roots have no PV and therefore no preference.

`negamax` first applies our ordinary capture-and-promotion ordering. Then
`search_move_first` looks for the preferred move in the generated legal list.
It matches the starting square, destination, and promotion piece. Promotion
matters because `a7a8n` and `a7a8q` are different moves. The generated move
supplies all details needed to apply it, including the captured pawn's square
for en passant and the rook's movement for castling. A missing match leaves
the list unchanged.

To put the matching move first, save it, shift all preceding moves one place
to the right, and fill slot zero with the saved move. This preserves the
relative order of every other move. Swapping the match with slot zero would
move the displaced move behind intervening moves and alter their tie order.
The helper searches a list at most once and shifts at most that many moves.

Only the root receives a preference. Recursive calls pass `NULL`, so all
replies keep the existing ordering. A new `go` command starts without a
preference, even if the engine just searched the same position. There is no
global move cache and no reuse of later moves from the old PV in this lesson.

The defended-rook fixture from lesson 17 illustrates the effect:

```text
position fen 7k/8/4p3/3r4/8/8/8/K2Q4 w - - 0 1
go depth 3
info depth 1 score cp 300 nodes 37 pv d1b1
info depth 2 score cp 300 nodes 208 pv d1b1 d5d2
info depth 3 score cp 400 nodes 1005 pv d1e1 d5d3 e1e6
bestmove d1e1
```

After depth one, the quiet move `d1b1` is searched before the tempting rook
capture `d1d5`. Cumulative counts at depths two and three fall from 212 and
1,023 to 208 and 1,005. Depth three still replaces the preferred move with
`d1e1` when it finds a better score. Starting-position counts stay unchanged
because its previous best move was already first.

This changes ordering, not the set of moves or the search depth, so scores
remain the same. Node counts and PVs can change, and the preferred move wins
if it ties the best score. The C tests demonstrate this with a supplied
`e2e4` preference in the starting position: it wins the zero-score root tie
instead of `b1a3`. Normal starting-position searches still choose `b1a3`.
As with capture ordering, improvement in node count is position-dependent.

Tests cover stable ordering, absent preferences, promotion identity,
castling and en passant details, and resetting the preference between
commands. The existing PV replay checks still pass, and comparisons against
lesson 19 preserve every iteration's score. Exact Minifish move ordering and
node-count parity remain later work.

## Lesson 21: recognizing the fifty-move draw in search

The FEN halfmove clock counts plies since the last pawn move or capture.
One move by each side is two plies, so fifty moves by each side corresponds
to 100 on this counter. Search now uses this field instead of resetting it
to zero on its root copy. The existing `apply_move` function already resets
it for pawn moves and captures, and increments it for other moves.

We follow the reference's search policy: below the root, a counter of 100
or more is scored as a draw unless the position is checkmate. The reference
implements the threshold and checkmate exception in `is_draw`, in both
`minifish-reference-2026-11-05/movegen.py` and
`minifish-reference-2026-11-05/minifish/position.c`. Its main search skips
this immediate-draw test at the root, where it still needs to choose a move.

In our `negamax`, the existing no-legal-moves test runs first. It returns
the mate score for checkmate or zero for stalemate. The new check then returns
zero if `ply > 0` and `halfmove_clock >= 100`. This also applies at the
quiescence horizon and before the hard recursion fallback. Being in check
does not prevent this draw when the player still has a legal evasion.

Consider White's queen advantage in this position:

```text
position fen 7k/8/8/8/8/8/8/K2Q4 w - - 99 1
go depth 2
info depth 1 score cp 0 nodes 24 pv a1b1
info depth 2 score cp 0 nodes 48 pv a1b1
bestmove a1b1
```

Every legal root move here is a non-capturing king or queen move. It raises
the clock to 100, so the child returns a draw before evaluating the material
advantage. At a starting clock of 98, depth one still scores the queen
advantage as 900; depth two reaches the draw threshold. A draw node returns
an empty continuation, so the root PV can stop early even though the final
position has legal replies and unequal material. `eval` remains a material
inspection command and does not adjudicate draws.

Pawn moves, including non-capturing advances and promotions, reset the clock
before the child is searched. Ordinary captures and en passant also reset
it; castling does not. Thus a root pawn move or capture can keep a line going.
Checkmate takes priority: in the earlier `g6g7` mate fixture with clock 99, the mating move
raises the clock to 100, but its child still returns checkmate rather than
a draw.

The root exception is deliberate. A UCI `go` request asks the engine to
choose a move, so a root with legal moves still gets a legal `bestmove` even
at clock 100 or above. A pawn move or capture there can reset the counter,
and a mating move can still win. This is the reference's search behavior;
claiming a draw or ending the game is not a new UCI action in this lesson.
`bestmove 0000` continues to mean that no legal root move exists.

Large FEN counters need care because `apply_move` rejects integer overflow.
On the root copy only, halfmove values above 100 are capped at 100: they have
the same meaning for this threshold test, while leaving room for a root
move to increment the counter. The fullmove number still starts at one on
the copy because it has no effect on search. The user's current position
keeps both original counters, including `INT_MAX` values. `perft` continues
to ignore draw rules and normalize both counters on its own copy.

Tests cover clocks 98, 99, 100, 101, and `INT_MAX`, both colors, pawn and
capture resets, check evasions, mating moves at the boundary, terminal roots,
and position preservation. The C tests exercise the quiescence and recursion
boundaries directly, including an en passant reset with an artificial high
clock to isolate that behavior.

We use a fixed draw score of zero for clarity. Minifish's main search uses
a small node-dependent adjustment to its draw score; its quiescence uses
zero. Matching that distinction belongs to the later search-parity work.
Lesson 22 adds repetition detection. Other draw conditions remain later work.

## Lesson 22: detecting repetitions by comparing positions

The engine now remembers positions supplied through `position ... moves`
and positions visited on the active search branch. A repetition can end a
branch with a zero score and an empty continuation, just like the fifty-move
draw. Checkmate and stalemate are still handled first, and the root continues
searching for a legal move.

`same_repetition_position` compares the board one square at a time, the side
to move, the four castling rights, and the relevant en passant target. The
clocks are excluded: they can differ when the same position returns. Keeping
castling rights matters because moving a king or rook away and back can
restore the board without restoring the right to castle.

For en passant we follow the reference's key construction. A target is ignored
if no pawn of the side to move attacks it. If a pawn attacks it, the target
matters even when that pawn is pinned and the capture would expose its king.
This is a deliberate match to the snapshot's behavior, not a separate
implementation of all rules for adjudicating repetition in a played game.
The original FEN target remains available to board display and move generation;
only the repetition comparison uses this interpretation.

`PositionHistory` is an array of complete position snapshots, an active count,
and a `can_repeat` flag for each entry. There is no hash table or incremental
key calculation. Recording a game position simply copies the structure.
After a pawn move or capture, older positions are discarded because the
position cannot return to them. Otherwise, only the latest 100 game positions
are retained, shifting the array when it fills. This covers the reference's
99-ply history window; beyond that, the fifty-move rule already handles a
non-root node unless a move resets the counter.

The reference has an important distinction between history and search:

- A game position, including the root, is eligible as an earlier match only
  if it already occurred before. A subsequent visit then completes a third
  occurrence. `prepare_repetition_history` sets the flags explicitly instead
  of clearing position keys as the reference does.
- A position first reached below the root is immediately eligible as an
  earlier match. Returning to it ends a search cycle without waiting for a
  third occurrence. A unique root does not get this immediate eligibility.

The reference expresses this policy through `prepare_root_history` in
`position.py`, root-key handling in `search.py`, and `is_draw` in `movegen.py`.
Our comparisons start four plies back, then step back by two. Four plies is
the shortest return in ordinary legal play, and stepping by two keeps the
same side to move. The current halfmove clock limits the scan so a search
branch never compares against positions before its last pawn move or capture.

For example:

```text
position fen 4r2k/8/8/8/8/8/8/KN6 w - - 0 1 moves b1a3 h8g8 a3b1 g8h8 b1a3 h8g8 a3b1 g8h8
go depth 1
info depth 1 score cp 0 nodes 6 pv b1a3
bestmove b1a3
```

White's knight is worth 200 less than Black's rook under our teaching values.
With no preceding moves, or only one copy of that four-ply cycle, depth one
reports -200 and chooses `a1a2`. After two cycles, `b1a3` reaches a position
that already appeared twice, giving White a draw. Loading only the final FEN,
even with the same clocks, loses that earlier history and again scores -200.
A FEN contains a position and counters; it cannot reconstruct past boards.

Input remains atomic. `read_position_command` builds both the new position
and its history in temporary structures. If any FEN field or listed move is
invalid, neither replaces the current state. A successful new `position`
command starts fresh history from its own initial position.

Each `go` copies the game history and prepares its eligibility flags. Before
searching a child, `negamax` appends the child's position and increments the
count. After the call, it decrements the count before handling failure,
cutoff, or the next sibling. Entries beyond the active count are ignored, so
one branch cannot create a repetition in another. There are 64 extra slots
for search, matching the recursion limit. Iterations reuse the restored game
prefix, and the user's history is never changed by search.

A repetition PV can end with legal moves still available and unequal
material. `eval` still reports material; perft still counts legal move
sequences without draw adjudication. The history policy is for search, and
does not add a UCI draw-claim command. Other reference mechanisms, such as
detecting an upcoming game cycle before making its move, remain later work.

Tests cover game-history eligibility, cycles inside search, position identity,
pinned en passant targets, the last history slots, long move lists, resets,
failed-command rollback, repeated searches, and cleanup after a child fails.
The earlier search and perft regressions continue to pass. Draws retain the
teaching score of zero; exact reference search parity is still a later target.

## Lesson 23: reporting the deepest visited ply

The requested search depth does not describe every branch we visit.
Quiescence can continue past the normal horizon to examine captures,
promotions, and check evasions. We now print `seldepth` alongside `depth`
to show the deepest ply reached anywhere in the current iteration.
One ply is one move by either player; the root is ply zero.

For example:

```text
position startpos
go depth 4
info depth 1 seldepth 1 score cp 0 nodes 21 pv b1a3
info depth 2 seldepth 4 score cp 0 nodes 83 pv b1a3 a7a5
info depth 3 seldepth 5 score cp 0 nodes 612 pv b1a3 a7a5 a1b1
info depth 4 seldepth 8 score cp 0 nodes 2506 pv b1a3 a7a5 a1b1 a5a4
bestmove b1a3
```

The last PV has four moves, but some explored branch reached eight plies.
The three measurements answer different questions:

- `depth` is the normal depth requested for this iteration.
- `seldepth` is the largest distance from the root actually visited.
- The PV contains the moves in the selected continuation, including any
  quiescence moves that contribute to that result.

`SearchStats` groups two ordinary counters: `nodes` and `selective_depth`.
Each call to `negamax` increments the node count and compares its `ply`
with the greatest ply seen so far. Updating at entry also counts terminal
leaves, repetition and fifty-move draws, and leaves at the recursion cap.
A terminal root reports zero because no move was searched. The cap keeps
`seldepth` at or below 64.

The counters have different lifetimes. `nodes` accumulates across all
iterations of one `go` command. `selective_depth` starts at zero for each
iteration. Nothing subtracts from it when recursion returns: it remembers
the deepest branch already visited, even if that branch is later rejected.
Both counters start fresh with a new `go` command.

An iteration's selective depth can even decrease as move ordering and
alpha-beta cutoffs change the branches visited. For this position:

```text
position fen 7k/8/3Q4/6r1/8/6p1/8/K7 w - - 0 1
go depth 3
info depth 1 seldepth 6 score cp 900 nodes 66 pv d6h6 h8g8 h6g5 g8f7 g5g3
info depth 2 seldepth 5 score cp 900 nodes 147 pv d6h6 h8g8 h6g5 g8f7 g5g3
info depth 3 seldepth 7 score cp 900 nodes 1170 pv d6h6 h8g8 h6g5 g8f7 g5g3
bestmove d6h6
```

The drop from six to five makes a useful test: carrying the old maximum
into the next iteration would give the wrong report. Other tests cover
terminal roots, quiescence beyond the PV, rule draws, new searches, and the
recursion limit. The earlier score, node-count, and PV checks still pass;
this lesson only observes the search and prints one extra field. Examples
in earlier lessons show the output format at those stages.

This teaching definition differs from the reference's convention. The
reference updates its stored selective depth at principal-variation nodes
in the main search, excludes quiescence from that update, and adds one when
printing the stored value. Our counter deliberately shows all visited
plies so the effect of quiescence is visible. Matching the reference's
precise reporting convention remains part of the later search-parity work.

## Lesson 24: principal variation search

Our move ordering tries promising moves first: captures and promotions,
with the previous iteration's best move moved to the front at the root.
After searching the first move, many later moves will fail to improve it.
Principal variation search (PVS) uses a narrow alpha-beta window to answer
that question before paying for a more detailed search.

The first move still uses the whole available window. For later moves in
the normal search, we first search with the window `alpha` to `alpha + 1`.
Scores are integers, so no score lies strictly between these endpoints.
This is often called a zero-window search or a scout search. It establishes
a bound on the score instead of finding an exact score inside the window.

Suppose alpha is 100 and beta is 500. The scout uses 100 to 101, asking
whether this move can do better than 100. Its result determines our next step:

| Scout result, from the current player's perspective | Next step |
| --- | --- |
| At most alpha | The move cannot improve alpha; continue with the next move. |
| Greater than alpha, but less than beta | Search this move again with the whole available window. |
| At least beta | The bound already proves a cutoff; skip the remaining moves. |

A successful scout only gives a lower bound on the move's score. For
example, a result of 200 does not prove that 200 is its exact value. If
that result is still below beta, the full re-search supplies the score and
continuation we need, or establishes a cutoff at beta. The re-search uses
the current `alpha` and `beta`, before this move changes either value.

The child sees the opposite player's scores. Negating and reversing the
scout window gives `-alpha - 1` to `-alpha`. The full re-search uses
`-beta` to `-alpha`, just as our ordinary alpha-beta search did. Both calls
search the same child at the same depth; PVS does not shorten the search.

In `negamax`, one `if` selects the scout for later normal-search moves.
Another `if` decides whether its result needs a full re-search. Quiescence
keeps its existing alpha-beta loop. An incoming window already one point
wide also keeps that loop, since it already asks the narrow question.
At positive depth every generated legal move is searched unless a cutoff
occurs, so `i > 0` identifies a later move without another counter.

We append the child to repetition history once, before either call, and
remove it once after both calls. A failed scout skips the re-search. A
failed re-search follows the same cleanup path. Neither failure publishes
an incomplete iteration. Both searches contribute to the node count and
the iteration's maximum visited ply. A full re-search replaces the scout's
temporary PV before the parent copies it.

For the defended-rook example from earlier lessons, the current output is:

```text
position fen 7k/8/4p3/3r4/8/8/8/K2Q4 w - - 0 1
go depth 3
info depth 1 seldepth 4 score cp 300 nodes 38 pv d1b1
info depth 2 seldepth 4 score cp 300 nodes 189 pv d1b1 d5d2
info depth 3 seldepth 6 score cp 400 nodes 1099 pv d1e1 d5d3 e1e6
bestmove d1e1
```

The score and PV agree with lesson 23. The node counts differ: that lesson
used 37, 208, and 1005 cumulative nodes. At depth one, the first capture
`Qxd5` loses to `exd5`; a later `Qb1` improves the score and needs a
re-search. Good ordering can save work, but re-searches can also cost more.
For the castling test position, depth three instead drops from 20762 to
5809 cumulative nodes. PVS is useful without guaranteeing a reduction for
every position. Selective depth can change too, because cutoffs change
which branches are visited.

Tests retain exact score, PV, and node expectations for the current search.
Focused C checks exercise an improving scout, a scout that reaches beta,
an already narrow window, and failure during either pass. The UCI checks
still cover repeated searches, ties, draws, mate distance, and legal PVs.
Forty comparisons against the lesson 23 executable preserved every reported
score, PV, and final best move while allowing nodes and selective depth to
change. Earlier lesson transcripts describe their historical search behavior.

The reference also uses narrow searches followed by full PV searches, but
combines them with reductions, extensions, cached results, and other rules
we have not introduced. This lesson teaches the PVS decision itself;
exact reference node counts and reporting conventions remain later work.

## Lesson 25: aspiration windows between iterations

Iterative deepening gives us a score from the previous completed depth.
Often the next depth will find a similar score. An aspiration window uses
that estimate to start the root search with a smaller alpha-beta window,
allowing some branches to cut off sooner.

The first iteration still searches from `-INFINITE_SCORE` to
`INFINITE_SCORE`. Later iterations start 50 centipawns below and above the
previous score. Fifty centipawns is half a pawn under our teaching values.
For a previous score of 300, the starting window is 250 to 350. We clamp
the endpoints to the infinite limits, which matters near mate scores.

The new `search_iteration` function owns this small retry loop:

| Result from the attempt | Meaning | Next step |
| --- | --- | --- |
| At most alpha | Fail low: an upper bound | Set alpha to negative infinity and retry. |
| At least beta | Fail high: a lower bound | Set beta to positive infinity and retry. |
| Strictly between alpha and beta | Exact score | Complete the iteration. |

Equality with an endpoint also requires a retry. A bound tells us which
side of the window contains the score; it does not establish an exact
score just because its number looks plausible. Only a result strictly
inside the window is copied to the completed result.

For this lesson, widening reopens the failed side all the way to infinity.
The other endpoint stays where it was. Each failed attempt therefore opens
a previously finite side. All our material and mate scores lie strictly
between the two infinite limits, so there can be at most two retries.
Every attempt searches the same requested depth. We do not reduce depth
to compensate for the extra work.

Each attempt uses the root move from the previous completed iteration.
A provisional bound and its PV do not replace that hint. The recursive
search restores repetition history before returning, so each retry begins
with the same game history. If any attempt fails, `search_iteration`
returns failure without changing its output. The existing `go` loop can
then retain the last completed iteration and its best move.

Nodes accumulate across all attempts and all completed depths in one
`go` command. Selective depth resets once at the start of an iteration,
then keeps the maximum over that iteration's attempts. The command prints
one `info` line per completed depth; it does not report provisional bounds
as exact scores. A new `go` starts with a full window and fresh counters.

Here is a fail-low example:

```text
position fen 7k/8/8/8/8/8/8/K2Q4 w - - 98 1
go depth 3
info depth 1 seldepth 2 score cp 900 nodes 28 pv a1b1
info depth 2 seldepth 2 score cp 0 nodes 124 pv a1b1 h8g7
info depth 3 seldepth 2 score cp 0 nodes 173 pv a1b1 h8g7
bestmove a1b1
```

At depth one, White retains a queen advantage. At depth two, every line
reaches the fifty-move threshold, giving a draw. The first depth-two
attempt uses 850 to 950 and fails low. Reopening alpha lets the retry
establish zero as an exact result. Its report includes both attempts'
nodes, and the stored position still has a halfmove clock of 98.

The defended-rook position from lesson 24 illustrates fail high. Its
score rises from 300 at depth two to 400 at depth three. The initial
250-to-350 window fails high, so beta is reopened and the search repeats.
The final PV remains `d1e1 d5d3 e1e6`, but the cumulative depth-three
node count rises from 1099 to 1415. Aspiration windows can also save work:
the castling fixture drops from 5809 to 5695 nodes at depth three. A good
estimate helps; a poor estimate costs retries.

Tests cover both failure directions, scores exactly on the window edges,
mate scores near infinity, retained root preferences, cumulative nodes,
and cleanup when either the first attempt or a retry fails. UCI checks
verify the completed reports, unchanged game state, and fresh searches.
Forty comparisons with lesson 24 preserve scores, PVs, and final best moves;
node counts and selective depth are allowed to change.

The reference uses a score-dependent margin, a running score estimate,
gradual widening, and adjustments to search depth after failures. This
lesson introduces the retry decision with a fixed margin and unchanged
depth. Those reference rules, and exact reference search parity, remain
later work. Earlier lesson transcripts retain their historical counts.

## Lesson 26: pruning with mate-distance bounds

Mate scores already include their distance from the root. Being checkmated
at ply `p` scores `-MATE_SCORE + p`; delivering mate at ply `p` scores
`MATE_SCORE - p`. A quicker win scores higher, and a later loss scores
higher than an earlier loss. These conventions also give us limits on
what a branch can possibly achieve.

At a node `ply` moves from the root:

| Limit | Score | Reason |
| --- | --- | --- |
| Lowest possible score | `-MATE_SCORE + ply` | Being checkmated here is the earliest possible loss. |
| Highest possible score | `MATE_SCORE - ply - 1` | The earliest possible win is mating on our next move. |

For example, at ply five these bounds are -99995 and 99994. Ordinary
material scores are well inside that range. The lower bound is conservative:
we retain it even after checking that this node is not already checkmate.

In `negamax`, two local integers name these limits. We raise alpha to the
lower limit when necessary and lower beta to the upper limit. If alpha is
then at least beta, the window is closed: no further search can find an
exact score inside it. We return alpha as a bound with an empty PV.
This does not claim that the current position has a newly discovered mate.

Consider a root that has already found mate in one, scoring 99999. A later
move's scout asks its child to search from -100000 to -99999. That child
is at ply one, where the lowest possible score is -99999. Raising alpha
to that limit closes the window immediately. Negating the returned bound
gives 99999 at the root, which cannot beat the existing move. Our strict
score comparison keeps the earlier move and its complete mating line.

The new block runs only below the root and only at positive normal-search
depth. The root still chooses a move, and quiescence retains its existing
behavior. This follows the reference's scope for mate-distance pruning.
Terminal positions, rule draws, and the recursion cap are handled first,
so an actual checkmate still takes precedence over a rule draw.

We keep legal move generation in its existing place for readability.
A pruned visit therefore still generates moves and counts as one node,
but it searches no children. Its ply still contributes to selective depth.
The caller removes the child from repetition history through the usual
cleanup path. PVS and aspiration retries need no special cases: they
already distinguish bounds from completed exact results.

Here is a position with mate in one:

```text
position fen 7k/8/5KQ1/8/8/8/8/8 w - - 0 1
go depth 4
info depth 1 seldepth 2 score mate 1 nodes 31 pv g6g7
info depth 2 seldepth 1 score mate 1 nodes 55 pv g6g7
info depth 3 seldepth 1 score mate 1 nodes 79 pv g6g7
info depth 4 seldepth 1 score mate 1 nodes 103 pv g6g7
bestmove g6g7
```

Depth one still enters quiescence for every child, so its report is
unchanged. At later depths, `g6g7` is searched first because it was the
previous iteration's choice. Once that mate is confirmed, the other
children close their windows without descending further. Selective depth
falls to one. Lesson 25 used 1348 cumulative nodes at depth four; this
lesson uses 103, with the same score, PV, and best move.

The tests also retain longer mating lines. With White's king on f6, queen
on e5, and Black's king on h8, White to move finds mate in two at depth
three. With Black to move, depth four reports `mate -2`. Their
published PVs are checked by playing every move through to checkmate.

Focused C checks exercise both limits at several plies, including the
last ply before the recursion cap. At a limit the search cuts off; moving
the window one point inward still searches. Further checks cover empty
PVs on cutoffs, root and quiescence exclusions, terminal results, draws,
and the hard cap. All 40 comparison cases preserve lesson 25's scores,
PVs, and final moves while allowing nodes and selective depth to change.
Earlier transcripts retain their historical counts. Full reference search
parity still requires the remaining search and evaluation mechanisms.

## Lesson 27: remembering quiet moves that caused cutoffs

Captures are easy to recognize as promising moves, but a strong move need
not capture anything. A quiet move that reaches beta has already shown
that the caller can reject this branch. At another position the same
distance from the root, that move may provide a useful reply again.
The killer-move heuristic remembers such moves and tries them earlier.

`KillerMoves` contains a plain two-dimensional array:
`moves[MAX_SEARCH_PLY][2]`. Each ply has two slots. Slot zero is the newest
quiet cutoff, and slot one is the preceding distinct move. `clear_killers`
fills both slots with a move whose `from` square is -1, marking an empty
hint. The table is local to one `go` command and is passed explicitly
through the search calls.

When a normal-search move causes a beta cutoff, `is_quiet_move` checks
that its destination was empty, it was not en passant, and it was not a
promotion. Quiet pawn moves and castling qualify. Captures and promotions
do not. A quiet check evasion can qualify in normal search, but quiescence
neither uses nor updates this table. Improving alpha without reaching beta
does not record a killer.

`remember_killer` needs only a comparison and two assignments. If the move
is already newest, the slots stay unchanged. Otherwise, the old newest
move becomes second and the new move becomes first. Reusing the older
move swaps their order; a third distinct move replaces the oldest one.
Moves at one ply do not replace the slots at another ply.

Normal search now orders moves in these stages:

| Priority | Moves |
| --- | --- |
| First, at the root | The previous completed iteration's preferred move, if present |
| Next | Captures and promotions, in the existing material-gain order |
| Next | The newest legal quiet killer, then the older one |
| Last | Other quiet moves, preserving their relative generation order |

The code first performs the existing material sort. Every capture and
promotion has a positive priority, while quiet moves have zero, so the
quiet moves form the final part of that list. `order_killers` finds its
first index, then passes `&moves[first_quiet]` and the remaining count to
`search_move_first`. This is the same array, starting at a later element;
no second move list is needed. Moving the older hint first, then the newer
one, places the newer one ahead. The root preference is applied last so
it remains first overall.

A saved hint is never played directly. `same_move` compares its starting
square, destination, and promotion choice against generated legal moves.
The current legal entry supplies castling and en passant details. A hint
that is illegal here is absent from the list and does nothing. A hint that
has become a capture is outside the quiet part and keeps its ordinary
capture ordering. No move is added or duplicated.

The table persists across siblings, iterative-deepening iterations, PVS
re-searches, and aspiration retries in the same `go`. These hints describe
what worked during this search, so they are not undone with the board or
repetition history. A new `go` clears them, even when there is no new
`position` command. The recursion-cap return occurs before table access,
so the last possible row is ply 63; there is no row for ply 64.

For the starting position, the current output is:

```text
position startpos
go depth 4
info depth 1 seldepth 1 score cp 0 nodes 21 pv b1a3
info depth 2 seldepth 4 score cp 0 nodes 83 pv b1a3 a7a5
info depth 3 seldepth 5 score cp 0 nodes 612 pv b1a3 a7a5 a1b1
info depth 4 seldepth 6 score cp 0 nodes 2166 pv b1a3 a7a5 a1b1 a5a4
bestmove b1a3
```

Lesson 26 used 2494 cumulative nodes at depth four. Here the hints save
work, but they are guesses: in the defended-rook fixture, depth-three work
instead rises from 1415 to 1716 nodes. Its score remains 400, while the PV
changes from `d1e1 d5d3 e1e6` to `d1e1 h8g7 e1e6`. Both Black replies have
the same searched score. Changing the order can change which tied move
is encountered first, so PVs need not match the preceding lesson.

Tests cover distinct slots, replacement order, per-ply independence, stale
hints, stable move lists, castling details, non-quiet exclusions, and the
root preference. They also check quiescence, failed child searches, the
recursion cap, and repeated `go` commands. Earlier focused C tests pass
`NULL` for the table to isolate their original mechanism; every UCI search
uses a real table. The 40 comparison cases preserve all iteration scores
and final best moves. Two PVs change tied replies, and the UCI checks play
those lines to verify their legality and scores.

The reference also keeps two killer slots, but its wider history-update
logic can record a quiet best move after an alpha improvement, and it
clears some deeper slots as search enters new branches. Its staged move
picker also treats captures and evasions differently. This lesson uses
only quiet beta cutoffs and keeps the table for the whole `go`; matching
those additional reference policies remains later work. Earlier lesson
examples retain their historical ordering and counts.

## Lesson 28: ranking quiet moves with a history table

Killer moves remember two recent cutoffs at a particular ply. The history
heuristic keeps a broader record: a quiet move that helped at one ply can
gain priority at another. We now keep an integer for each color, starting
square, and destination in `quiet_history[2][64][64]`.

For example, White's `e2e4` uses `quiet_history[WHITE][12][28]`. The entry
does not depend on the current ply or the piece's type. White and Black
have separate entries, even for identical square coordinates. This table
is separate from `PositionHistory`, which records boards for repetition
detection. The history heuristic records move-ordering hints.

When a quiet normal-search move causes a beta cutoff, it earns a bonus
of `depth * depth`, using the remaining depth at that node. A cutoff at
depth one adds 1; one at depth three adds 9. Deeper cutoffs receive more
weight because they may save more work. These numbers only affect move
ordering. They are not centipawns and never enter the evaluation or the
reported search score.

`reward_quiet_move` adds the bonus and caps the entry at `HISTORY_LIMIT`,
which is 10000. A capped entry stays at the limit on later rewards instead
of overflowing. With the current maximum depth of four, the largest bonus
is 16, so the addition itself fits easily in an `int`. This first version
only adds credit; it does not penalize unsuccessful moves or reduce old
credit. Entries at the limit can tie, and a new `go` clears the table.

The old `KillerMoves` structure is now named `MoveHints`. It contains both
the killer array and the quiet-history array. `clear_move_hints` clears
both through ordinary loops, and the search passes one pointer to that
structure. Hints remain available across siblings, iterations, PVS
re-searches, and aspiration retries within one `go` command.

Move ordering now happens in four explicit steps:

1. Sort captures and promotions by the existing material-gain rule.
2. Sort the final quiet part of the list by descending history score.
3. Move the two killers to the front of that quiet part, newest first.
4. Move the previous completed root choice to the very front, if present.

`order_quiet_history` uses insertion sort, just like our earlier material
sort. It moves an entry only past strictly lower scores. Equal history
scores therefore preserve generation order before the killer and root
hints are applied. The sort stays within the quiet part, so even a history
score of 10000 cannot move a quiet move ahead of a capture or promotion.
The legal list still supplies every move; table entries cannot introduce
an illegal move or change castling details.

The update sits beside the killer update inside the beta-cutoff branch.
Captures, en passant, and promotions earn no quiet-history credit. Quiet
pawn moves and castling qualify, with castling indexed by the king's start
and destination. An alpha improvement without a cutoff earns no credit.
Quiescence neither reads nor updates the table, including when a quiet
check evasion causes a cutoff. A failed child search supplies no score
and cannot produce a reward for that move.

For the defended-rook example:

```text
position fen 7k/8/4p3/3r4/8/8/8/K2Q4 w - - 0 1
go depth 3
info depth 1 seldepth 4 score cp 300 nodes 38 pv d1b1
info depth 2 seldepth 4 score cp 300 nodes 145 pv d1b1 d5d2
info depth 3 seldepth 8 score cp 400 nodes 1687 pv d1e1 h8g7 e1e6
bestmove d1e1
```

The previous lesson used 1716 cumulative nodes at depth three. The history
table saves some work here, while many shallow fixtures remain unchanged:
captures, killers, and the root preference already determine their useful
ordering. History is a guess about which moves to try first, so it does
not guarantee a node reduction for every position. Different ordering can
also change tied choices, as the killer-move lesson demonstrated.

Focused tests reward a move at one ply and reuse it at another with no
killer present. They check color separation, weighted rewards, saturation,
complete resets, stable ties, legal-list preservation, and the priority of
captures, killers, and root hints. Existing cutoff tests now also check
history exclusions and quiescence behavior. The UCI suite exercises the
real tables and repeated searches. All 40 comparisons with lesson 27 keep
the same iteration scores, PVs, and final best moves. The UCI tests retain
exact node-count expectations for their regression fixtures.

The reference also indexes its main history by color and move squares,
but uses signed, damped updates, different bonuses, penalties, and other
history tables in its move picker. Our capped positive rewards introduce
the basic idea with simple arithmetic. Those reference update rules and
full fixed-depth parity remain later work. Earlier lesson transcripts
retain their historical results.

## Lesson 29: penalizing quiet alternatives before a cutoff

The previous lesson only rewarded quiet moves that caused beta cutoffs.
We now also lower the history scores of earlier quiet moves tried at the
same node. Those moves failed to reach beta before the successful move
was found. That is useful ordering evidence, even though those moves may
still be good in other positions.

The update rule is deliberately small:

| Move at this node | History change after a quiet cutoff |
| --- | --- |
| The quiet move that caused the cutoff | Add `depth * depth` |
| An earlier quiet move that was searched | Subtract `depth * depth` |
| An earlier capture or promotion | No quiet-history change |
| Any later, unsearched move | No change |

The reward helper is renamed `update_quiet_history` and now accepts a
signed change. It clamps the result between `-HISTORY_LIMIT` and
`HISTORY_LIMIT`, or -10000 and 10000. A reward can raise a negative entry,
and a penalty can lower an entry already at the positive limit. The
largest change remains 16 at our maximum normal depth of four, so adding
or subtracting it fits easily in an `int` before clamping.

`order_quiet_history` already compares integer scores, so it needs no
changes. Positive entries sort before zero entries, which sort before
negative entries. Equal negative scores retain their generation order.
The capture and promotion prefix, killer priorities, and preferred root
move still take precedence over history ordering.

The new loop sits beside the existing reward inside the quiet-cutoff
branch. If move `i` causes that cutoff, we examine indices zero through
`i - 1` in the node's ordered move array. At positive depth, every one of
those moves was searched: quiescence is the only place our loop skips
quiet moves. A failure would already have returned, and an earlier cutoff
would already have stopped the loop. We can therefore reuse this array
instead of allocating another list of searched quiet moves.

The move array stays in the order chosen at node entry, even while deeper
searches update the shared hints. Each earlier quiet move receives one
penalty in this call. PVS may have searched it twice, but it still occupies
one array entry. An aspiration retry is a new search call and can supply
new feedback of its own. Only the current player's history entries are
changed by this node's update.

For a small example, consider the defended-rook position with a root
window ending at beta 200:

```text
7k/8/4p3/3r4/8/8/8/K2Q4 w - - 0 1
```

At depth one, the ordered search tries `Qxd5` first and sees `exd5`.
Three quiet king moves also fail to reach beta. Then `Qb1` scores 300 and
causes the cutoff. `Qb1` earns one point; `a1b1`, `a1a2`, and `a1b2`
each lose one. The earlier capture keeps its history score, and later
queen moves receive no update because they were never searched. At depth
two, the same root alternatives lose four points each instead.

With ordinary UCI iterative deepening, the current output is:

```text
position fen 7k/8/4p3/3r4/8/8/8/K2Q4 w - - 0 1
go depth 3
info depth 1 seldepth 4 score cp 300 nodes 38 pv d1b1
info depth 2 seldepth 4 score cp 300 nodes 137 pv d1b1 d5d2
info depth 3 seldepth 8 score cp 400 nodes 1656 pv d1e1 h8g7 e1e6
bestmove d1e1
```

Lesson 28 used 1687 cumulative nodes at depth three. The new ordering
saves work here, while the losing mate-in-two fixture rises from 547 to
551 nodes. A history penalty is a guess about useful ordering, and does
not guarantee fewer nodes.

The policy only runs after a successful quiet beta cutoff in normal
search. A capture or promotion cutoff does not trigger quiet penalties
in this lesson. A node that finishes without a cutoff, a failed child or
PVS re-search, and quiescence do not apply this update. Completed feedback
from deeper nodes remains in the shared table; we do not roll it back.
Each new `go` still clears both positive and negative scores.

Tests check signed saturation and recovery, ordering around zero, stable
negative ties, depth-weighted penalties, and the exact entries changed by
the example. They also check unsearched moves, earlier captures, no-cutoff
searches, capture cutoffs after a quiet alternative, and failures during
a scout or re-search. All 40 comparisons preserve lesson 28's scores,
PVs, and final best moves. The UCI fixtures keep explicit current node
counts and test repeated searches.

The reference also penalizes quiet alternatives, but uses different
bonus and penalty formulas, damped signed updates, and broader conditions
for updating its history tables. This lesson adds the negative feedback
with ordinary subtraction and a bounded score. Those remaining policies
and exact reference parity are still later work. Earlier lesson examples
retain their historical ordering and counts.

## Lesson 30: damping quiet-move history

Suppose a quiet move has earned 5,000 history points. Another cutoff at
depth four gives it a reward of 16. How much weight should that reward
have? We now let each new observation retire a fraction of the move's
old score. Repeated successes then add progressively less credit, while
a penalty can bring a once-promising move down the order sooner.

The calculation in `update_quiet_history` uses the existing limit of
10,000. For a change of either +16 or -16, it forgets 16/10,000 of the
old score before applying the signed change.

| Old score | Change | Signed amount forgotten | New score |
| ---: | ---: | ---: | ---: |
| 5,000 | +16 | 8 | 5,008 |
| 5,000 | -16 | 8 | 4,976 |
| -5,000 | +16 | -8 | -4,976 |
| -5,000 | -16 | -8 | -5,008 |

The sign of the amount forgotten comes from the old score. Subtracting
that amount moves the old score toward zero. The sign of the change
comes from the search outcome and determines the direction of the new
evidence. Only the move receiving the reward or penalty gets updated.

We multiply before dividing so that integer arithmetic keeps the useful
part of the fraction. The product can reach 160,000, so the multiplication
uses a C `long`. Division truncates toward zero. For example, with a
change of magnitude 16, a score of 624 loses zero points to decay and a
score of 625 loses one. The two bounds from lesson 29 still apply.

The reference uses this same principle with a scaled table and tuned
update sizes. Here the scale and depth-squared updates carry over from
lesson 29 so the effect of damping can be studied on its own. All 40
fixed-depth comparison runs produced identical UCI transcripts in these
two lessons, including node counts. The focused C checks exercise larger
positive and negative scores where the effect is visible.

## Lesson 31: remembering a reply to the opponent's move

Suppose White plays `e2e4` and Black finds a quiet reply that reaches beta.
Later in the search, a white pawn again arrives on e4. Black can try the
remembered reply early, even at a different ply. This is a *countermove*.

`MoveHints` now stores one reply per colored piece and destination square.
After `e2e4`, the entry is `countermove[WHITE_PAWN][28]`. Each recursive
call passes the destination of the move it just played, including on a PVS
re-search. The child reads the piece on that square from its own board.
For a promotion, this selects the promoted piece. At the root, a value of
-1 marks the start of the search path.

The move list already contains the legal moves for the current position.
Within its quiet part, the search tries the two killers, the remembered
reply, and then the remaining moves in history order. Moving an existing
entry to the front preserves a single copy when a killer and a countermove
name the same reply. A reply that has become illegal or is now a capture
has no match in the quiet part. The previous iteration's root choice
continues to take first priority at the root.

A quiet beta cutoff in normal search replaces the entry for the preceding
move. One table serves all iterations and aspiration retries of a single
`go`. The next `go` starts with an empty table. This teaching policy uses
the reference's piece-and-square key. The reference also updates replies
through its broader quiet-history rules.

Across 40 fixed-depth comparisons with lesson 30, every iteration agreed
on the score and PV, and each search chose the same final move. Ordering
can change how much work it takes to reach that result. The defended-rook
fixture went from 1,656 to 1,659 nodes at depth three. In the losing
mate-in-two test, depth four went from 551 to 522 nodes.

## Lesson 32: choosing which piece takes the rook

Put a white queen on d1, a white pawn on c4, and an undefended black rook
on d5. Both `Qxd5` and `cxd5` gain 500 centipawns. Which capture should
we try first? We choose the pawn. If there were a defender on d5, losing
a pawn on the next move would cost less than losing a queen.

`order_moves` still tries the larger immediate gain first, including any
gain from promotion. When gains tie, it tries the cheaper attacker first.
The king comes last among attackers. Knights and bishops have the same
value here, so their original order breaks a tie. Quiet moves also keep
their order for the later quiet-move rules.

Try `position fen 7k/8/8/3r4/2P5/8/8/K2Q4 w - - 0 1` followed by
`go depth 1`. Lesson 31 chose `d1d5`; this lesson chooses `c4d5`. Both
searches scored the position at +1000 and visited 28 nodes. The first
capture searched wins the tie.

Static exchange evaluation (SEE) asks a further question: after the
capture, what material can each side recover by recapturing on that
square? Our ordering rule never looks for a defender. The reference's
`movepick.py` first ranks captures using the victim and capture history,
then uses `see_test` to decide which captures to try early and which to
save for later.

Across the 40 existing fixed-depth comparisons with lesson 31, all scores,
principal variations, and best moves stayed the same. In the castling
fixture at depth three, the node count fell from 5,695 to 5,373.

## Lesson 33: when should you stop recapturing?

The teaching command `see <capture>` estimates a legal capture's material
gain in centipawns, from the moving side's point of view. Try these three
positions. In each, White takes the rook on d5.

| Position after `position fen` | Command | Score | Why |
| --- | --- | ---: | --- |
| `7k/8/8/3r4/8/8/8/K2Q4 w - - 0 1` | `see d1d5` | +500 | No black piece can recapture. |
| `7k/8/4p3/3r4/8/8/8/K2Q4 w - - 0 1` | `see d1d5` | −400 | After Qxd5 exd5, White has gained a rook (500) and lost a queen (900). |
| `3q3k/8/8/3r4/2P5/8/8/K2R4 w - - 0 1` | `see c4d5` | +500 | Black can play Qxd5 for a pawn, but White would answer Rxd5. Black declines. |

`static_exchange` plays the given capture on a copy of the board. It
looks for the cheapest legal recapture on the same square and asks the
same question from the opponent's side. If that reply gains material,
subtract the gain. If it loses material, the opponent can stop, so
subtract nothing. Only the first capture is compulsory. Each capture
removes a piece, so the calculation ends without a depth limit.

Scanning the new board after each capture reveals sliding pieces that
were blocked before. Checking king safety excludes pinned recaptures
that expose the king. Equal-value attackers keep board scan order. The
first capture uses the player's chosen promotion; a hypothetical pawn
recapturing on its last rank becomes a queen.

This is a material estimate for one square. It considers one attacker
per turn and ignores threats elsewhere, including what happens if a
player leaves the exchange to answer a check. The reference's
`see_test` answers a threshold question and treats special moves
separately. Our command returns a number so we can check it by hand.
Search does not call it yet.

## Lesson 34: finding the reference's SEE boundary

After Qxd5 exd5 in lesson 33, White has traded a queen for a rook. Our
`see d1d5` prints −400: 500 for the rook minus 900 for the queen. The
reference's `see_test` takes a threshold and answers yes or no. Does it
accept −400 and reject −399? It rejects both. Its rook is worth 1,276 and
its queen 2,538. It accepts **−1,262** and rejects **−1,261**. The two
engines agree on the trade and price it differently.

| Exchange | Teaching score | Highest passing reference threshold |
| --- | ---: | ---: |
| Queen takes undefended rook | 500 | 1,276 |
| Queen takes rook, pawn recaptures | −400 | −1,262 |
| Pawn takes rook, opposing queen declines to recapture | 500 | 1,276 |
| En passant wins a pawn outright | 100 | 0 |
| Pawn takes rook and promotes to knight | 700 | 0 |
| Rook takes knight, opposing pawn recaptures and promotes | −1,000 | −495 |

The last three rows show where changing piece values alone would fail.
For an initial en passant capture or promotion, the reference checks
whether zero reaches the threshold. For the last row, the first move is
an ordinary capture. The reference counts the knight taken and the rook
lost (781 − 1,276), with no promotion bonus for the recapturing pawn.
The teaching calculation includes that bonus.

With the November 5 reference folder in the project root and the C engine
built, run this optional comparison:

```powershell
.\.venv\Scripts\python.exe -B tests\compare_see.py build\learning-chess.exe
```

The script sends each of ten positions to the C engine, then calls the
reference function on the same move. It checks the teaching score and the
next integer as thresholds, then checks both sides of the expected
reference boundary. These are SEE checks only; search still follows
lesson 32's capture order.

## Lesson 35: does the exchange reach a given value?

The new diagnostic `see_test <capture> <threshold>` answers yes or no
using the reference's exchange prices. Try the defended rook from lesson 34:

```text
position fen 7k/8/4p3/3r4/8/8/8/K2Q4 w - - 0 1
see_test d1d5 -1262
info string see_test yes
see_test d1d5 -1261
info string see_test no
```

White takes a rook worth 1,276. Even losing the queen leaves White with
1,276 − 2,538 = −1,262, so the first question has an immediate answer.
For the second, Black needs to recover **2,538** to make White fall short:
recovering only 2,537 would leave White exactly at −1,261. The pawn on
e6 can take the queen, and White has no recapture. This is why the
calculation asks for one more than the margin when it switches sides.

`exchange_reaches` keeps the square being fought over empty on a copy
of the board. The price of the piece on offer is kept in a variable.
Removing each attacker from its old square reveals any sliding piece
behind it. The cheapest available attacker goes first, and a king can
recapture only when the square is undefended. For pins we follow the
reference's rule: while any original enemy pinner remains, skip this
side's originally pinned attackers. Initial en passant captures and
capture-promotions use a boundary of zero. A pawn recapturing on its
last rank keeps its pawn price in this calculation.

Run lesson 34's comparison script to check both C commands. It now also
includes a king that can take an undefended queen and a king kept away by
a pawn. The ordinary UCI tests check the expected boundaries without
requiring the Python reference. Search still uses lesson 32's ordering.

## Lesson 36: try a quiet move before giving up a queen

In the defended-rook position from lesson 35, White can play Qxd5 exd5.
The rook is worth 1,276 and the queen 2,538, so SEE puts this exchange
at −1,262. Should White try it before a quiet move like Qb1?

Normal search now gives each capture a loss allowance: multiply the
victim's reference price by seven and divide by sixteen, rounding down.
For the rook the allowance is 558. Qxd5 fails the −558 threshold, so
White tries Qb1 earlier and keeps Qxd5 for later. A small loss can still
pass: trading a bishop (825) for a knight (781) costs only 44, within
the knight's allowance of 341. This formula uses the victim part of the
reference's capture score; we do not yet keep its capture-history term.

After ordering the captures and quiet moves, `defer_losing_captures`
walks the list once. Each passing capture, non-capturing promotion, or
quiet move goes immediately before the captures deferred so far. The
relative order within each group stays intact. A deferred capture is
still searched if the earlier moves do not produce a cutoff. The
previous iteration's preferred root move still has first choice.
Quiescence and nodes where the king is in check keep their earlier order.

Across 40 fixed-depth comparisons with lesson 35, every iteration kept
its score and principal variation, and all final best moves agreed.
Three searches changed their node counts, all at depth three:

| Position | Lesson 35 | Lesson 36 |
| --- | ---: | ---: |
| Defended rook | 1,659 | 1,639 |
| Castling fixture | 5,373 | 5,080 |
| Opening after Bb5 and ...a6 | 1,234 | 1,366 |

SEE judges a sequence of captures on one square. It cannot tell us
which move will cause the earliest cutoff in the full search.

## Lesson 37: remembering which captures worked

Suppose a pawn and a queen can both take a rook on d5. With no history,
we try the pawn first. Now suppose Qxd5 was searched first at depth two
and reached beta. The search adds 290 to the entry for **white queen,
d5, rook**. A queen coming from a different square can reuse that
experience. A pawn taking the same rook uses a different entry.

In an ordinary search node outside check, we rank captures and promotions
by `(7 * victim_price + history) / 16`. For this rook, the queen's score
rises from 558 to 576 while the pawn's stays at 558. Next time, the
queen goes first. Equal scores still use the earlier material and attacker
tie-breaks. The same score sets the loss allowance from lesson 36. The
board square before the move supplies the victim type: en passant and a
promotion without a capture both use the empty-square entry.

At the end of a normal search node, if the best move raised alpha, we
update the history for that move when it was a capture or promotion.
A beta cutoff qualifies, as does an improvement confirmed by searching
the whole list. Among the first 32 moves tried, captures and promotions
that failed to raise alpha receive a penalty, even if the winner was a
quiet move. A scout and its re-search together supply one result.

The update sizes come from the reference. At depth one the adjustment
for a best capture is **−27**; at depth two it is **+290**. An unsuccessful
depth-one capture gets **−134**. Each update also forgets a fraction of the
old entry, so repeating a result has less effect as the entry grows.
All iterations of one `go` share this table. A new `go` clears it.
Quiescence neither reads nor updates capture history in this lesson.

All 40 fixed-depth comparisons with lesson 36 kept the same scores,
principal variations, and final best moves. The castling fixture still
chose Bxa6 at depth three, but visited 6,200 nodes instead of 5,080.
These counts measure the ordering change in our engine; matching one
reference heuristic does not guarantee a smaller search tree.

## Lesson 38: remember captures beyond the horizon

White's queen on d4 can take either of two black rooks. The rook on d2
is defended by a pawn on e3; the rook on g4 is undefended. Both captures
have the same immediate gain. With an empty history table, generation
order puts Qxd2 first. Quiescence looks at ...exd2 before trying Qxg4.
If normal search has already given Qxg4 credit, quiescence can try it
first. In the focused test, beta is +100. Qxg4 scores +300 and reaches
beta in two nodes instead of four.

Outside check, quiescence now reads the same capture score as normal
search: victim price plus the history adjustment, as calculated in
`capture_score`. It still considers the same captures and promotions.
It does not write history or defer captures that fail SEE. When the king
is in check, the engine keeps its existing order for escaping check.

Across 40 fixed-depth comparisons with lesson 37, every iteration kept
its score and every search kept its best move. One principal variation
changed: at depth three in the castling fixture, the line still began
`e2a6 b4c3 b2c3`, but Black continued with `f6d5` instead of `h3g2`.

That position also shows why this ordering can cost nodes. We compared
three ways to rank quiescence captures in the same engine:

| Quiescence capture order | Depth 1 nodes | Depth 3 nodes |
| --- | ---: | ---: |
| Lesson 37: immediate gain, then cheaper attacker | 661 | 6,200 |
| Reference victim prices, with history held at zero in quiescence | 2,462 | 7,930 |
| Lesson 38: reference victim prices and learned history | 2,462 | 9,176 |

Even an empty history can give a different order from lesson 37. For
example, our teaching values price knights and bishops equally, while
the reference prices a bishop above a knight. The middle row separates
the change of scoring rule from the effect of reading learned entries.

## Lesson 39: which reply to check comes first?

Put the white king on e1, a white bishop on b5, a black rook on e8, and
the black king on h8. The rook gives check along the e-file. White has
six legal replies: Bxe8 takes the checker, Be2 blocks the file, and the
king can step to d1, f1, d2, or f2.

The reference uses a separate ordering rule whenever the king is in
check, including in quiescence. Our `order_evasions` starts from the
same legal list as before. Captures come first, ranked by the reference
price of the piece on the destination minus the attacker's type number
(pawn 1 through king 6). En passant counts as a capture even though its
destination is empty. A promotion that blocks check without taking a
piece belongs with the non-captures.

For a non-capturing reply we read its quiet-history entry. In the example,
giving Be2 the highest quiet score orders the replies as **Bxe8, Be2,
Kd1, Kf1, Kd2, Kf2**. The capture stays first and the tied king steps
keep their generation order. The reference also consults history keyed
by the preceding move; we do not yet have that table. Killers, countermoves,
and SEE deferral do not reorder these escapes. As before, the previous
iteration's preferred move can still go first at the root.

Across 40 fixed-depth comparisons with lesson 38, every iteration kept
its score and every final best move agreed. The defended-rook search
at depth three still found `d1e1 h8g7 e1e6`, now in 1,299 nodes instead
of 1,639. In the white promotion position the depth-three line continued
with `h8g7` instead of `h8h7` after `e7e8q`; both searches took 159 nodes.

## Lesson 40: which move gave check?

White can reach the same position by two different checks. In the first
case, a rook moves from g1 to h1 and checks the black king on h8. In the
second, the rook is already on h1: a white knight moves from h2 to f3
and opens the h-file. In both cases White ends up with Ka1, Rh1, Nf3.
Black's only piece is its king, and both Kg7 and Kg8 are legal.

Ordinary quiet history asks how well Kg8 worked in general. **Continuation
history** asks how well it worked *after Rh1*. The previous mover and its
destination select a row. Inside that row, the replying piece and its
destination select an entry. The rook's row and the knight's row can
therefore disagree even when the board and side to move are identical.

In the focused test, normal search learns a value of +2 for Kg8 after
Rh1. With the ordinary history scores tied, the search at the horizon
then chooses **Kg8 after Rh1+**, but **Kg7 after Nf3+**: the knight's
row is untouched, so generation order breaks the tie. Both lines still
score +800 for White.

For a non-capturing escape we add twice this entry to the ordinary quiet
score. This preserves the reference's 128-to-64 weighting. Captures still
come first. At the root there is no preceding search move, so every quiet
escape gets the same neutral adjustment. Quiescence reads the row; normal
search updates it when a quiet best move raises alpha. Quiet alternatives
among the first 32 moves that failed to raise alpha receive a penalty.
The reference scales and dampens these updates before storing each entry
as a signed byte. The table is cleared for each new `go`.

Only the immediately preceding move contributes here. Across the 40
fixed-depth comparisons with lesson 39, all UCI transcripts remained
identical, including node counts. The two-check example isolates the
ordering difference that those fixtures do not expose.

## Lesson 41: remember quiet replies outside check

Suppose Black usually tries ...a6 first, but ...h6 has worked well after
White plays e4. Can the engine use that experience without preferring
...h6 after every opening move?

The focused test gives ...a6 three points in Black's general quiet
history. It gives ...h6 two reply points in the row for a white pawn
arriving on e4. At depth two, the engine tries:

| White's move | Score for ordering ...a6 | Score for ordering ...h6 | First reply |
| --- | ---: | ---: | --- |
| d4 | 3 | 0 | ...a6 |
| e4 | 3 | 4 | ...h6 |

The reply points count twice. For these two terms, the reference uses
weights of 128 for general history and 256 for the immediately preceding
move. Their ratio is the same as for quiet escapes from check, so both
paths now call `quiet_move_score`. With no preceding move at the root,
only general history contributes. Equal scores keep their order. Killers,
countermoves, and the preferred root move retain their earlier priority.

These numbers rank moves; the search still evaluates both opening lines
at zero. This lesson only reads the table learned in lesson 40. The
reference also considers earlier moves and bonuses for escaping threats.

All 40 fixed-depth comparisons against lesson 40 kept their scores,
principal variations, and final best moves. Three searches changed node
counts: the starting position at depth four went from 2,166 to 2,162,
the defended rook at depth three from 1,299 to 1,263, and the white
promotion at depth three from 159 to 165.

## Lesson 42: what did I play on my last turn?

Suppose Black has just played ...a6. White can learn a general reply to
that move, but it can also remember what worked after its *own* last
move. In the lesson test, the ...a6 entry gives a3 one point and the e4
entry gives h3 three. All other relevant entries start at zero.

| First two plies | Ordering score for a3 | Ordering score for h3 | First quiet move tried |
| --- | ---: | ---: | --- |
| d4 a6 | 2 | 0 | a3 |
| e4 a6 | 2 | 3 | h3 |

The ordinary quiet score now adds three terms: general history, twice
the entry for the opponent's last move, and once the entry for our own
last move. These are ordering points. Both opening lines still score
zero in the depth-three search.

We already keep a row for each move along the current search path.
At ply two, the row at index two belongs to Black's move and the row
at index one to White's. At the root neither row is available. At ply
one only the opponent's move is available. Check evasions still read
only the immediate row; outside check the older row is used only at
positive depth.

Learning uses different weights from ordering. When a quiet best move
raises alpha, we update the immediate row with 949/1024 of the change
and the older row with 1003/1024. The same weights apply to penalties
for tried quiet alternatives that failed to raise alpha. For example,
with both rows initially zero and a bonus depth of four, a best move earns
+6 and +7 respectively; a failed alternative gets −11 and −12.

The live reference agreed on both opening preferences and all four
update values. All 40 fixed-depth transcripts matched lesson 41 exactly,
including node counts. The focused test uses known table entries to show
a difference those positions did not expose.

## Lesson 43: which knight retreat escapes the pawns?

Put a white knight on d4 and black pawns on e5 and a4. The e5 pawn
attacks the knight. Nb3 gets away from that pawn but lands on a square
attacked by the a4 pawn. Nf3 escapes both. With equal history scores,
normal search now tries Nf3 before Nb3.

Before sorting quiet moves, we scan the current board once. For each
square we remember whether an enemy pawn, minor piece (knight or bishop),
or rook attacks it, giving the cheaper attacker precedence. The table
below shows when a move earns a bonus. Use the first matching bonus.

| Moving piece | Attack on its starting square | Bonus for the destination |
| --- | --- | --- |
| Queen | Pawn, minor piece, or rook | 51,700 if none of those attack it; otherwise 14,450 if no pawn attacks it |
| Rook | Pawn or minor piece | 25,600 if neither attacks it; otherwise 14,450 if no pawn attacks it |
| Bishop or knight | Pawn | 14,450 if no pawn attacks it |

All other moves get zero bonus. For ordinary quiet moves we multiply
the history score from lesson 42 by 128 before adding the bonus, keeping
the reference's units. Give Nb3 112 points of history: its 14,336 still
loses to Nf3's 14,450. Give it 113 points and its 14,464 wins.
Those are move-ordering scores, not material gains.

The map uses the board *before* the move. For example, a rook on d1
attacks an enemy queen on d5, but the queen blocks its view of d6.
Qd6 gets the full bonus even though the rook could take it on d6.
The reference does the same; the search still has to examine the reply.
This rule applies outside check at positive depth. Captures, promotions,
and check evasions keep their existing scoring rules.

All 40 fixed-depth comparisons with lesson 42 kept the same scores,
principal variations, and final best moves. Six node counts changed.
The opening position went from 1,376 to 1,225 nodes at depth three. The
castling fixture went from 4,469 to 4,490 at depth two and from 9,176
to 9,036 at depth three.

## Lesson 44: what counts as one node?

White has a king on a1. Black has a king on c2 and a pawn on h7. White
cannot play Kb1 or Kb2 because the black king covers both squares. The
only legal move is **Ka2**. Search it to depth one, first with the
halfmove clock at 99, then from a fresh engine with the clock at zero.

| Starting clock | C: UCI nodes | Reference: UCI nodes | Reference: final bench total |
| ---: | ---: | ---: | ---: |
| 99 | 2 | 1 | 2 |
| 0 | 2 | 2 | 3 |

**Clock 99 isolates the counting rule.** Ka2 brings the clock to 100.
Both engines reach the same child and return a draw without trying a
black move. Follow the counters through the depth-one report:

| Event | C counter | Reference counter |
| --- | ---: | ---: |
| Enter the root search | 1 | 0 |
| Play Ka2, before entering the child | 1 | 1 |
| Enter the child at depth zero | 2 | 1 |
| Return the draw and print the iteration | 2 | 1 |

Our [negamax search](main.c) increments the counter on entry. The
reference increments it in [do_move](minifish-reference-2026-11-05/position.py).
Its depth-zero search hands the same position to quiescence, which adds
nothing to the counter until it plays another move.

**Clock zero shows why equal totals can mislead.** Our engine searches
Ka2 once with a full window and reports −100 centipawns. The reference
starts with a narrow window even at depth one. Its first score falls
below that window. It plays Ka2 again in a wider search, reaches
quiescence again, and reports −189 centipawns. Neither quiescence search
plays a black move. Our two nodes are a root and a child; its two nodes
are two applications of Ka2.

The last column is a separate measurement. After printing the iteration,
the reference [plays Ka2 once more](minifish-reference-2026-11-05/search.py)
to look for a ponder reply in its transposition table. That increments
the worker counter before the benchmark reads it. For fixed-depth UCI
parity, compare the **nodes on the iteration's info line**.

Run this comparison against the local reference with one worker:

```powershell
.\.venv\Scripts\python.exe -B tests\compare_nodes.py build\learning-chess.exe
```

This lesson leaves the C search unchanged. Simply subtracting one root
from each report would fail the clock-zero example. Re-searches matter
too: the C search counts another entry when it searches an already-made
child again, while the reference charges a move only when it plays it.

## Lesson 45 — Count a node when search plays a move

Follow the forced **Ka2** from lesson 44. We start the counter at zero.
After `apply_move` succeeds in the search loop, we add one. At clock 99
the child is a draw, so the depth-one report shows exactly one node.
A search that starts in checkmate plays no move and reports zero nodes.

| Halfmove clock before Ka2 | C depth-one nodes | Reference depth-one nodes |
| ---: | ---: | ---: |
| 99 | 1 | 1 |
| 0 | 1 | 2 |

At clock zero the reference restarts the root search with a wider window.
That loop plays Ka2 a second time. Our depth-one search starts with a
full window and plays it once.

Compare that retry with a re-search inside principal variation search.
In the defended-rook test, White tries Qxd5 first and Black replies
exd5. When White later tries Qb1, the narrow search finds that Qb1
improves on Qxd5. The full-window search can examine the child that
already has the queen on b1. Qb1 adds one to the counter across both
calls. Any replies played in either call add their own nodes.

To check the count by hand, run `position startpos` followed by
`go depth 1`. White plays each of its 20 legal moves once, and Black
has no captures in those positions. The report gives 20 nodes.
The separate `seldepth` field still records the deepest ply reached.

## Lesson 46 — Follow Ka2 through a depth-one aspiration window

Set up `8/7p/8/8/8/8/2k5/K7 w - - 0 1`. White has one legal move,
Ka2. A fresh reference worker starts with an estimated score of zero
and searches within 19 units on either side of that estimate. The
table shows the actual arguments and return value of each root call.
Scores in the table use the reference's internal units.

| Halfmove clock | Attempt | Alpha | Beta | Returned score | Nodes before → after |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 0 | 1 | −19 | 19 | −395 | 0 → 1 |
| 0 | 2 | −414 | 0 | −395 | 1 → 2 |
| 99 | 1 | −19 | 19 | 0 | 0 → 1 |

At clock zero the first call plays Ka2 and returns −395. This is below
alpha, so the search has established an upper bound on White's score.
The reference sets the new alpha to the returned score minus the current
margin (`−395 − 19 = −414`). It moves beta to the midpoint of the old
window (`(−19 + 19) / 2 = 0`). The second call plays Ka2 again. This
time −395 lies strictly inside the window, so the search accepts the
score. With 208 internal units per pawn, the UCI conversion truncates
`−395 × 100 / 208` toward zero and prints `score cp -189 nodes 2`.

At clock 99, Ka2 brings the halfmove clock to 100. The draw score fits
inside the first window, so the iteration ends after one move. Our C
engine currently starts depth one with a full window. It plays Ka2 once
in both positions and returns −100 cp at clock zero and 0 cp at clock 99.

Run both positions against a fresh reference worker for each clock:

```powershell
.\.venv\Scripts\python.exe -B tests\compare_nodes.py build\learning-chess.exe
```

The reference search computes each result. The test records the window
and counts around the root call, then checks them against the table.

## Lesson 47 — Give depth one an aspiration window

Before the first move of a search, we have no score from a shallower
iteration. We start with an estimate of zero. The fresh reference worker
in lesson 46 used a margin of 19 internal units. A pawn is 208 units in
the reference and 100 centipawns in our evaluator, so we use 9 centipawns
on each side of zero.

Follow the only legal move, Ka2, in the same two positions:

| Halfmove clock | First C window (cp) | First score (cp) | What the C search does | C / reference nodes |
| ---: | ---: | ---: | --- | ---: |
| 99 | −9 to 9 | 0 | Accepts the draw | 1 / 1 |
| 0 | −9 to 9 | −100 | Lowers alpha and plays Ka2 again | 2 / 2 |

At clock zero, White is a pawn down. The first call returns −100, below
alpha. Our retry loop opens the lower side all the way and keeps beta at
9. The second call returns −100 inside that window, so the engine prints
`score cp -100 nodes 2`. The reference uses the narrower retry window
from lesson 46 and reports −189 cp from its evaluator.

From depth two onward, we have the previous iteration's score and use
our existing 50-centipawn margin around it. Each `go` starts again at
depth one. You can reproduce both Ka2 counts with the comparison command
in lesson 46.

## Lesson 48 — Use the returned score to widen the window

In the forced Ka2 example at clock zero, C searches from −9 to 9 and
returns −100. This **fail-low** score gives us an upper bound. For the
retry we set alpha to the returned score minus the margin (−100 − 9)
and beta to the midpoint of the old window (0). Ka2 returns −100 inside
the new window of −109 to 0. The two attempts play one move each.

For a **fail-high** score we keep alpha and set beta to the returned
score plus the margin. Either kind of failure also grows the margin for
the *following* retry. In C we add one quarter of the current margin,
rounded down, plus one centipawn. The reference adds two internal units
after the quarter, about one centipawn on our scale.

Try `position fen 7k/8/5KQ1/8/8/8/8/8 w - - 0 1` and `go depth 1`.
White has a queen on g6 and can mate on g7. The table follows each C
attempt. Node counts are cumulative from the start of the search.

| Attempt | C window | Returned score | C nodes | Reference nodes |
| ---: | ---: | ---: | ---: | ---: |
| 1 | −9 to 9 | 900 | 7 | 1 |
| 2 | −9 to 909 | 99999 | 23 | 17 |
| 3 | −9 to 100001 | 99999 | 51 | 43 |

The first cutoff proves that White can keep at least a queen's worth of
material. The second search finds Qg7#, whose mate score exceeds 909.
By then the margin has grown to 12. Adding it to 99999 takes beta past
the engine's score limit, so we cap beta at 100001. The third search
can return the mate score inside the window. Both engines report
`score mate 1` and `bestmove g6g7`. Their node counts differ from the
first attempt onward.

## Lesson 49 — Why does the first cutoff take seven nodes?

Put the white king on f6, the white queen on g6, and the black king on
h8. White can mate with Qg7#, but the first aspiration window only asks
whether White can beat a small beta. Both engines reach that cutoff on
**Qb1**. Here is the complete first C attempt, in search order.

| Node | White move | What happens at depth zero | Score for White (cp) |
| ---: | --- | --- | ---: |
| 1 | Ke5 | Stalemate | 0 |
| 2 | Kf5 | Stalemate | 0 |
| 3 | Kg5 | Stalemate | 0 |
| 4 | Ke6 | Stalemate | 0 |
| 5 | Ke7 | Stalemate | 0 |
| 6 | Kf7 | Stalemate | 0 |
| 7 | Qb1 | Black has only the quiet Kg8. Quiescence keeps the material score. | 900 |

After each king move, the queen on g6 covers g8, g7, and h7. Black has
no legal move and is outside check. After Qb1, the queen releases g8.
Quiescence plays no reply, so each row costs exactly one node. The six
zeros fall below beta (9 cp), and 900 reaches the cutoff.

Why does Qb1 come seventh? Our generator scans starting squares in board
order. It reaches the king on f6 before the queen on g6, and the quiet
moves keep their order when their scores tie. The reference generates
queen moves before king moves in this position. Its first legal move is
Qb1, and the root move picker gives that move priority. The reference
trace shows Qb1 returning 2390 internal units against beta 19 after one
node. Qg7# is found on a later attempt.

The focused C test runs the same window twice with fresh move hints.
Giving Qb1 priority brings the first cutoff from seven nodes to one.
Both C runs return 900 cp. To see the reference's first move and its
returned score, run this from PowerShell:

```powershell
@('position fen 7k/8/5KQ1/8/8/8/8/8 w - - 0 1', 'bench 1 1 1 current depth', 'quit') |
    .\.venv\Scripts\python.exe -B tests\trace_root_window.py
```

## Lesson 50 — Choose the first root move

At the start of a fresh search, all 20 moves in the starting position
earn the same material score at depth one. Which move gets to keep that
tie? The reference lists one-square pawn pushes first, in square order.
The C search now tries a2a3 first and reports it after 20 nodes.

The choice uses the reference's generation order once, on the first
attempt at depth one. Pawn pushes, promotions, captures, and en passant
each have their place before the other pieces. After pawns come knights,
bishops, rooks, queens, kings, and castling. The selected move goes
through the same preference mechanism as the best move from a shallower
search.

There is one subtlety when the first candidate leaves its king in check.
The reference fills that slot from the end of its list and checks the
replacement again. Our code gets the same result by finding the last
legal candidate in generation order. For example, with White Ka1, Pb2,
Rd1 against Black Bc3, Kh8, the first candidate b2b3 opens the diagonal
to a1. The replacement is Ka2.

Return to the Qg7# position from lesson 49. Each entry counts only the
moves played during that attempt. The final row is the UCI node count.

| Depth-one search | Previous C | This lesson | Reference |
| --- | ---: | ---: | ---: |
| First attempt | 7 | 1 | 1 |
| Second attempt | 16 | 22 | 16 |
| Third attempt | 28 | 28 | 26 |
| Total | 51 | 51 | 43 |

Qb1 now reaches the first cutoff immediately. Previously, the six king
moves that stalemate Black had already been tried and penalized by that
cutoff. This time they still have their initial history scores when the
second attempt begins. C searches Qb1, then those six king moves, before
it reaches Qg7#. Both engines finish with `score mate 1` and
`bestmove g6g7`.

## Lesson 51 — Account for every move in the second attempt

After Qb1 beats the first window, the engines restart the depth-one
search. C opens its window to −9 through 909 cp. The reference uses −19
through 2409 in its internal units. Both try Qb1 again. Count from one
at the start of this retry so the first attempt's node stays out of the
comparison.

| Moves played, in order | C nodes | Reference nodes |
| --- | ---: | ---: |
| Qb1 | 1 | 1 |
| Ke5, Kf5, Kg5, Ke6, Ke7, Kf7 | 6 | 0 |
| Qg1, Qc2, Qg2, Qd3, Qg3, Qe4, Qg4, Qf5, Qg5 | 9 | 9 |
| Qh5+ Kg8 | 2 | 2 |
| Qh6+ Kg8 | 2 | 2 |
| Qf7 | 1 | 1 |
| Qg7# | 1 | 1 |
| **Second attempt** | **22** | **16** |

The kings start on f6 and h8. After Qb1, C's quiet moves with equal
ordering scores keep their board-scan order, which puts the six moves
from f6 ahead of the remaining moves from g6. Each king move leaves the
queen on g6 covering every escape square, so Black is stalemated and
there is no reply to count. The reference's quiet generator emits queen
moves before king moves. Its search reaches Qg7# and cuts off before
trying any king move.

Both engines play 14 queen moves and two replies. In particular, each
checking line with Kg8 costs two nodes, one for each side's move.
Counting the whole depth-one search gives 51 nodes in C and 43 in the
reference. Six of that eight-node difference arise here and two in the
third attempt.

To replay the comparison, build a copy with move tracing enabled. It
prints a record when search counts a move. A second search of an
already-played child adds a record only if it plays another move.

```powershell
& C:\msys64\ucrt64\bin\gcc.exe -std=c11 -Wall -Wextra -Wpedantic -O0 -g -DTRACE_SEARCH_MOVES main.c -o build\trace-moves.exe
.\.venv\Scripts\python.exe -B tests\compare_retry_moves.py build\trace-moves.exe
```

The comparison prints both sequences, indents Black's replies, and
checks that inserting the six king moves after Qb1 reproduces the
entire C trace for the retry.

## Lesson 52 — Break quiet-move ties at the root

After Qb1 raises the lower bound in the Qg7# position, several quiet
moves have equal ordering scores. Previously C kept them in board-scan
order, so six moves from the king on f6 came before the remaining queen
moves. Now the ordinary quiet-move sort at the root compares generation
order when two scores tie. The comparison from lesson 50 places queen
moves before king moves and visits the queen's destinations in square
order. A higher history or escape score still takes priority.

On the second attempt the engines now play the same 14 queen moves and
the same two replies, in the same order. Qg7# reaches the cutoff before
any king move is tried. Counts below start again at zero for each attempt.

| Depth-one search | Previous C | This lesson | Reference |
| --- | ---: | ---: | ---: |
| First attempt | 1 | 1 | 1 |
| Second attempt | 22 | 16 | 16 |
| Third attempt | 28 | 28 | 26 |
| Total reported | 51 | 45 | 43 |

Run the trace comparison from lesson 51 to replay the retry. It now
checks equality of the complete move sequence, including the ply of each
reply. In the third attempt C still plays two more moves than the
reference.

## Lesson 53 — Why does Black play Kg8 twice more in C?

In the Qg7# fixture both engines enter the third attempt with 17 nodes
already counted. White tries Qg7# first. The wider window admits its
mate score, so the root continues checking the alternatives. This time
both engines play the same 23 White moves in the same order. The
difference occurs one ply deeper, when Black is in check.

| Black to move after | C on attempt 3 | Reference on attempt 3 | Bound saved on attempt 2 |
| --- | --- | --- | ---: |
| Qh5+ | Plays Kg8 | Returns from the table | At least −1946 |
| Qh6+ | Plays Kg8 | Returns from the table | At least −1884 |

The bounds are in reference units, from Black's perspective. On attempt
two the reference played Kg8 in each position and saved a lower bound
in its transposition table. On attempt three the scout search asks
whether Black can score at least **−31999**. Even the weaker bound,
−1946, clears that threshold. Each entry also covers the required
quiescence depth. The reference can return the stored bound immediately.
The C search calculates the answer again, playing Kg8 once in each
position.

The replay from lesson 51 now runs a third search as a control. In a
fresh reference process it treats the table lookups after Qh5+ and Qh6+
as misses. The first two attempts still match the ordinary reference
trace. On the third, the reference plays both king replies and matches
all 28 C moves in order.

| Depth-one nodes | C | Reference | Reference with two forced misses |
| --- | ---: | ---: | ---: |
| First two attempts combined | 17 | 17 | 17 |
| Third attempt | 28 | 26 | 28 |
| UCI total | 45 | 43 | 45 |

To reproduce the comparison with the trace build, run
`python tests/compare_retry_moves.py build/trace-moves.exe` using the
project Python environment.

## Lesson 54 — Remember a quiescence bound

Consider Black's turn after Qh5+ in the Qg7# fixture. On the second
attempt C tries Kg8 and establishes that Black can score at least −900
centipawns. On the third attempt White has already found mate in one.
Black only needs to beat a very low threshold. The saved lower bound
answers that question, and search returns before playing Kg8 again.
The same reasoning applies after Qh6+.

A fresh `go` starts with an empty table of 64 entries. A completed
quiescence move loop records a lower bound when it reaches beta.
Otherwise it records an upper bound. The table fills in order and
replaces its oldest entry when full. For a one-point search window, a
matching entry can end the search under the following conditions.

| Saved result | Return the saved score when |
| --- | --- |
| Lower bound | The score is at least beta |
| Upper bound | The score is at most alpha |

For example, a lower bound of −900 is enough when beta is −900. Raise
beta to −899 and Black must search. A wider window also searches the
moves so it can build a principal variation.

The table compares the actual board, side to move, castling and en
passant rights, and halfmove clock. It also checks the ply, since the
distance to mate and the remaining recursion limit depend on it.
Two paths can reach the same board yet offer different opportunities
to draw by repetition. Each entry therefore remembers the earlier
search positions since the last pawn move or capture, back to the
first child of the root. The game history and root are shared for the
whole `go`. Terminal and draw checks still run before the lookup.

In the depth-one Qg7# replay, C and the reference now play the same
moves in the same order on all three attempts. They spend **1, 16, and
26 nodes** and report `score mate 1`, `nodes 43`, and `pv g6g7`. The
lesson 53 control still adds two Kg8 replies when the reference treats
the corresponding lookups as misses. C reports selective depth 2 for
this fixture and the reference reports 1.

## Lesson 55 — Which visit raises selective depth?

In the Qg7# fixture the engines play the same 43 moves at depth one.
Follow nodes 12 and 13 on the second attempt. White plays Qh5+ from
the root, then Black plays Kg8 in quiescence. The king move leaves the
search two plies from the root. C records that distance as soon as it
enters the child. Its maximum was one after Qb1 at node 1, rises to two
at node 13, and stays there through the third attempt.

The reference updates its worker's maximum inside the positive-depth
search at a principal-variation (PV) node. A depth-zero call goes
straight to quiescence, before that update. At depth one the root is
the only positive-depth PV node and its ply is zero. The worker still
holds zero after each of the three attempts. The reference saves that
value with Qg7 and adds one when printing the move's UCI report.

Now continue the same search to depth two. The first move is Qg7# at
node 44. Its child enters the reference's positive-depth PV search at
ply one, which raises the worker maximum to one. The printed value is
two. C starts its depth counter afresh and reaches only ply one during
this iteration.

| Completed depth | Cumulative nodes in each engine | C UCI seldepth | Reference saved depth | Reference UCI seldepth |
| ---: | ---: | ---: | ---: | ---: |
| 1 | 43 | 2 | 0 | 1 |
| 2 | 66 | 1 | 1 | 2 |

Rebuild the trace executable with the command in lesson 51, then run
the comparison. It records the C moves that raised the maximum and
checks the reference worker, selected move, and UCI reports separately.

```powershell
.\.venv\Scripts\python.exe -B tests\compare_seldepth.py build\trace-moves.exe
```

## Lesson 56 — Save selective depth with the root move

Try the Qg7# position from lesson 55 again. At depth one, the root
is the only PV node with search depth left. Black's reply to Qh5+
still counts as a node in quiescence. The deepest qualifying ply is
zero, so the engine reports `seldepth 1`.

At depth two, Qg7# is searched first. Black enters a PV node at ply
one with a ply of search left. The engine records that visit before
checking whether Black has a legal move. The PV is still just `g6g7`,
and the report now reads `seldepth 2`.

`negamax` carries a node type to tell these visits apart. A scout
asks whether a move beats alpha. The first move at a PV node inherits
the PV role, as does a later move when it earns a full-window re-search.
`deepest_pv_ply` remembers the deepest positive-depth PV visit across
all attempts at the current depth. The first root move saves that
value plus one in the result. A move that beats alpha replaces it.

| Search depth | Best move | Score | Nodes in both engines | UCI seldepth in both engines |
| ---: | --- | --- | ---: | ---: |
| 1 | g6g7 | mate 1 | 43 | 1 |
| 2 | g6g7 | mate 1 | 66 | 2 |
| 3 | g6g7 | mate 1 | 89 | 2 |
| 4 | g6g7 | mate 1 | 112 | 2 |

The trace command in lesson 55 checks the first two rows. Its only
recorded rise in C occurs at node 44, when the second iteration
plays Qg7#.

## Lesson 57 — Why does the opening take 35 nodes?

From the starting position, both engines try `a2a3`, `b2b3`, `c2c3`,
and `d2d3` in that order. All four leave the material balance even.
Our C evaluator returns zero for each of them, as it does for all 20
legal moves. The first move wins the tie, so C prints `bestmove a2a3`
after one pass.

The reference evaluator uses the pieces and their squares as inputs
to a small neural network. The difference shows up on the first move,
before the engines have had a chance to order their moves differently.
Here are the scores each search returned from White's point of view.
One pawn is 100 cp in UCI and 208 units inside the reference.

| Move | C (cp) | Reference (internal units) |
| --- | ---: | ---: |
| a2a3 | 0 | −67 |
| b2b3 | 0 | −42 |
| c2c3 | 0 | −49 |
| d2d3 | 0 | +28 |

The reference starts with an upper bound of 19. On the fourth move,
`d2d3` returns 28. That is enough to stop this attempt, widen the
window, and try `d2d3` first on the next pass. Two more moves exceed
the new upper bounds in turn.

| Reference attempt | Window (internal units) | Best move on this pass | Returned score | Moves played | Cumulative nodes |
| ---: | --- | --- | ---: | ---: | ---: |
| 1 | −19 to 19 | d2d3 | 28 | 4 | 4 |
| 2 | −19 to 47 | e2e3 | 90 | 2 | 6 |
| 3 | −19 to 115 | d2d4 | 150 | 9 | 15 |
| 4 | −19 to 183 | e2e4 | 182 | 20 | 35 |

On the fourth pass, `e2e4` scores 182, one unit below the upper bound.
The reference finishes all 20 moves and prints `score cp 87`. Every
counted node on these four passes is a move played by White. A scout
and its full-window re-search can inspect the same child twice, but
the move is played only once. The first three passes account for the
entire difference between 20 and 35 nodes.

To see each move and its returned score in search order, rebuild the
trace executable as in lesson 51 and run:

```powershell
.\.venv\Scripts\python.exe -B tests\compare_opening.py build\trace-moves.exe
```

## Lesson 58 — Which NNUE input changes after a3?

The reference network has 768 input rows. Each row holds the weights
for one piece on one square, seen from one player's point of view.
Both players use the same table. Its first six groups are friendly
pawns, knights, bishops, rooks, queens, and kings, in that order.
The next six groups are the opposing pieces in the same order.
There are 64 squares in each group.

To find the square within a group, start with file and rank counted
from zero. For Black's view, reverse the rank. For either view, look
at that player's king. If it stands on files e through h, reverse the
file of every piece. This puts the player's home rank first and their
king on the a-through-d half of the network's board. The row number is
`group * 64 + rank * 8 + file`.

In the starting position, both kings stand on the e-file, so the
white a-pawn appears on the h-file in both views. White sees a
friendly pawn in group 0. Black sees an opposing pawn in group 6.

| View | Pawn on a2 | Input row | Pawn on a3 | Input row |
| --- | --- | ---: | --- | ---: |
| White | h2 | 15 | h3 | 23 |
| Black | h7 | 439 | h6 | 431 |

For example, Black's row for the pawn on a3 is `6 * 64 + 5 * 8 + 7 = 431`.
The move changes whose turn it is. Both views still exist, and each
of the other 31 pieces keeps its input row.

Run these commands in the engine to inspect both views of every occupied
square. Compare the lines beginning with `info string input a2` and
`info string input a3`.

```text
position startpos
eval inputs
position startpos moves a2a3
eval inputs
```

The following check asks the reference to visit each occupied square
in isolation. It compares the 64 weights selected by our row number
with the row used by the reference. Additional positions place the two
kings on different sides of the d/e boundary. Search still uses the
material score at this lesson.

```powershell
.\.venv\Scripts\python.exe -B tests\compare_nnue_inputs.py build\learning-chess.exe
```

## Lesson 59 — Add the weights for every piece

Lesson 58 gave each piece a row number. Now we can read the 64 weights
in that row. An accumulator is an array of 64 running sums, one per
column. To build White's view, copy the 64 starting values (the biases)
into the array. Walk over the board. For each occupied square, find its
row from White's perspective and add each weight to the corresponding
sum. Repeat for Black using the same table and Black's row numbers.

Follow column zero after `a2a3`. In the starting position the two views
are symmetric, so both sums start this example at −694. Only one piece
changes squares. We can check the new sums by hand.

| View | Old pawn contribution | New pawn contribution | Column zero after a3 |
| --- | --- | --- | --- |
| White | Row 15 gives 12 | Row 23 gives 14 | −694 − 12 + 14 = **−692** |
| Black | Row 439 gives −1 | Row 431 gives −3 | −694 − (−1) + (−3) = **−696** |

`build_nnue_accumulator` computes those same sums from the whole board
each time. Its signed integer sums can be negative. A later lesson will
use the two arrays to calculate a score. Search still uses material here.

Try these commands in the engine. Each `eval accumulators` prints the 64
sums for White followed by the 64 sums for Black, in column order.

```text
position startpos
eval accumulators
position startpos moves a2a3
eval accumulators
```

The input weights and biases live in `nnue_weights.h` so a normal C build
includes the network data. To reproduce the header from the bundled
MiniFish snapshot, run `python -B tools/export_nnue_weights.py`.
The comparison from lesson 58 now checks all 128 sums in each position
against the reference accumulator as well as checking the selected rows.

```powershell
.\.venv\Scripts\python.exe -B tests\compare_nnue_inputs.py build\learning-chess.exe
```

## Lesson 60 — Turn the accumulators into a raw score

After `a2a3`, Black is to move. The network applies its first set of
64 output weights to Black's accumulator and its second set to White's.
For each column, clip the entry to the range 0 through 255, square it,
and multiply by the corresponding output weight.

Follow column 29, counting from zero. Both entries exceed 255, so they
give the same square, 65,025. The different output weights determine
how much each view contributes.

| View after a3 | Entry | Clipped | Weight | Contribution |
| --- | ---: | ---: | ---: | ---: |
| Black (to move) | 351 | 255 | 44 | 2,861,100 |
| White (opponent) | 352 | 255 | −45 | −2,926,125 |

Column zero from lesson 59 also illustrates clipping. Both entries are
negative, so both contribute zero. Once all 64 columns are included,
Black contributes 849,879 and White contributes −900,442. Here is the
rest of the calculation with C integer arithmetic.

```text
Weighted sum                 849879 - 900442 = -50563
Divide by 255                -50563 / 255 = -198
Add the output bias          -198 + 2993 = 2795
Scale the result             (2795 * 340) / (255 * 64) = 58
```

Both divisions discard the fractional part toward zero. The first one
happens before adding the bias. The result is in raw network units
from the side to move's perspective. The reference applies further
evaluation adjustments before converting a search score to UCI centipawns.

Try these commands in the engine. The first `eval raw` returns 64 for
White, the second returns 58 for Black, and the third returns −157 for
Black. Search still uses the material evaluator at this lesson.

```text
position startpos
eval raw
position startpos moves a2a3
eval raw
position startpos moves e2e4
eval raw
```

The comparison in lesson 59 also checks each raw score against the reference.
It includes the position after a3 with the turn changed back to White.
Swapping the two sets of output weights on that board gives 68 for White.

## Lesson 61 — From a raw score of 58 to a static evaluation of 67

After `a2a3`, Black's raw NNUE score is 58. To obtain its static
evaluation, the reference first counts the material on the board.
It gives each pawn a weight of 592 for this calculation, then adds
781 per knight, 825 per bishop, 1276 per rook and 2538 per queen.
Both colors contribute. A capture changes the scale even if the side
to move and its raw network score are held fixed.

All 32 pieces remain after a3. The 16 pawns contribute 9472 and the
other pieces contribute 16604, giving a material total of 26076.
The first opening search starts with zero optimism, and the pawn move
resets the halfmove clock to zero. These are the steps in C integer
arithmetic.

```text
Raw score times its weight       58 * (77045 + 26076) = 5981018
Optimism times its weight         0 * (7446 + 26076) = 0
Divide the sum                    5981018 / 88903 = 67
Subtract the clock deduction      67 - (67 * 0 / 256) = 67
```

Black is the side to move. Negating its 67 gives White's −67 for a3
in lesson 57. After e4, the raw score is −157 for Black and the static
score is −182. From White's side of the board that is +182. These
values use reference score units, with 208 units per pawn.

Optimism is a signed adjustment supplied by search. The reference
derives it from the previous root estimate and gives opposite signs to
the two players. To inspect its effect, `eval static` accepts an optional
optimism for the side to move, from −136 to +136. Each request defaults
to zero. After a3, the commands below print 58, 67, and 92 respectively.

```text
position startpos moves a2a3
eval raw
eval static
eval static 68
```

The clock deduction uses the score after the material and optimism
adjustment. For the same board at a hypothetical clock of 64, zero
optimism gives `67 - (67 * 64 / 256) = 51`. The division discards its
fraction before the subtraction. The final score is limited to −31743
through +31743 to reserve higher magnitudes for tablebase and mate scores.

Search still uses material evaluation in this lesson. To compare the
new inspector with the reference evaluator, run:

```powershell
.\.venv\Scripts\python.exe -B tests\compare_static_eval.py build\learning-chess.exe
```

## Lesson 62 — Search the opening with NNUE

Run `position startpos` followed by `go depth 1`. White plays a move,
then Black's quiescence search evaluates the resulting position. After
a3, Black can stand pat at +67, giving White −67. After e4, Black's
stand-pat score is −182, giving White +182. The search keeps these
values in reference units when it compares moves and widens windows.
UCI converts the completed score with `182 * 100 / 208 = 87`.

The first attempt starts with the window −19 to +19. When d3 reaches
+28, the search has enough evidence to stop the attempt. It tries d3
first on the retry and widens the window. Both engines reach the same
moves and scores in the same order through all four passes.

| Window | Best move on this pass | Score in reference units | Moves played |
| --- | --- | ---: | ---: |
| −19 to 19 | d2d3 | 28 | 4 |
| −19 to 47 | e2e3 | 90 | 2 |
| −19 to 115 | d2d4 | 150 | 9 |
| −19 to 183 | e2e4 | 182 | 20 |

```text
info depth 1 seldepth 1 score cp 87 nodes 35 pv e2e4
bestmove e2e4
```

The normal engine uses the adjusted NNUE score both for stand pat and
at the recursion limit. Optimism changes sign with the side to move.
When a new iteration changes optimism, C clears the cached quiescence
bounds because they were measured with the previous evaluation.
The focused C search tests use material leaves to keep their cutoff
examples reproducible. The UCI tests exercise the NNUE search.

Rebuild the trace executable as in lesson 51. The opening comparison
checks each attempt's window, each played move and its returned score,
and the final UCI result.

```powershell
.\.venv\Scripts\python.exe -B tests\compare_opening.py build\trace-moves.exe
```

At depth two, the first difference is already visible before a move is
played. C centers its window on the last completed score, 182, and opens
at 161 to 203. The reference centers on e4's running average, 121, and
opens at 102 to 140. The depth-two reports both choose e4. C reports
+50 cp at 235 cumulative nodes, and the reference reports +87 cp at 56.

## Lesson 63 — Keep a running score for each root move

A root move is a move we can play from the position given to `go`.
One move can be searched several times as we widen a window or try a
greater depth. Each time its search finishes, we give its latest score
twice the weight of its old average. We use internal score units throughout.

```c
average = (2 * score + average) / 3;
```

Each move starts at zero. In the opening, d2d3 scores 28 on four attempts.
With C's integer division its average goes from 18 to 24 to 26 to 27.
The fourth attempt also searches e2e4, which scores 182 on its first visit.
Its average becomes 121. We keep the averages by starting square, ending
square and promotion piece so that move ordering can change between attempts
and all four promotions can have their own scores.

At the next depth, e2e4 is the preferred move. Its average of 121 gives
an initial window of 102 to 140 and an optimism value of 54. The completed
depth-one report still gives e2e4's score of +87 cp at 35 nodes.
To compare all 20 averages against the reference, use the trace build from
lesson 62 and run

```powershell
.\.venv\Scripts\python.exe -B tests\compare_opening.py build\trace-moves.exe
```

The comparison starts both engines fresh. C initializes the averages for
each `go`. A reference worker can retain averages across searches.

At depth two both engines play e2e4 at node 36. The reference returns 182
from that attempt, above the upper bound of 140, and plays e2e4 again at
node 37 with a wider window. C plays Black's reply a7a5 at node 37.
Both finish with e2e4. C reports +48 cp at 169 cumulative nodes and the
reference reports +87 cp at 56. The next question is why the reference
can return from the position after e2e4 before playing a black move.

## Lesson 64 — Follow e4 into quiescence

At node 36 White has just played e2e4. Black has one ply left to
search. White's window of 102 to 140 becomes −140 to −102 for Black
because negamax reverses the signs and swaps the ends.

The reference looks up the position in its transposition table, which
stores results from earlier visits. It finds a static evaluation of
−182, an upper bound of −182, and an empty move field. The score and
the move answer two different questions here.

1. **How deep should Black search?** This is a principal-variation node,
   Black is outside check, and the table has no move to try first.
   The reference reduces the remaining depth by one. That takes it
   from depth one into quiescence at depth zero.
2. **What score does quiescence start with?** It reads −182 from the
   table as its stand-pat score. No tactical reply is played, so Black
   returns −182 with the node counter still at 36. A fresh static
   evaluation with Black's depth-two optimism of −54 gives −202.

Back at the root, White's +182 exceeds the upper end of 140. The
reference retries e2e4 at node 37 with a window of 102 to 201 and an
effective root depth of one. The completed depth-two iteration reports
+87 cp at 56 nodes. C spends node 37 on Black's a7a5 and finishes at
+48 cp and 169 nodes.

Run the opening comparison with the trace build from lesson 51. It checks
the reference's two table reads, the transition to quiescence, the score
on return, and the retry. It also prints the move each engine plays at
node 37 so that we can see it change as we implement these rules in C.

```powershell
.\.venv\Scripts\python.exe -B tests\compare_opening.py build\trace-moves.exe
```

## Lesson 65 — Remember the static evaluation

Imagine White has a rook on b1, Black has a queen on g1, and White can
play Rxg1. Using the material values in our focused C test, White starts
at −400. Searching the capture gives +500. Both numbers belong to the
same starting position. We save the first as its static evaluation and
the second as a bound on the result of searching its moves.

The C table now has 64 slots for static evaluations alongside its slots
for search bounds. At an unchecked position, search looks for an entry
with the same pieces, side to move, castling rights, effective en passant
square, and halfmove clock. The clock matters because it affects the
NNUE score. On a miss, search evaluates the position with the current
optimism and saves the result. Once the slots are full, the oldest entry
is replaced. At the quiescence horizon, this score supplies stand pat.

Static evaluations survive an optimism change within a single `go`.
After e2e4, depth one saves −182 for Black. At depth two, Black's optimism
is −54, which would give −202 on a fresh evaluation. The trace build
shows which score the C search actually retrieves.

```text
play 36 ply 0 e2e4
seldepth-rise 1 nodes 36
cached-static -182 optimism -54 nodes 36
play 37 ply 1 a7a5
```

Rebuild the trace executable as in lesson 51, then run the comparison.

```powershell
.\.venv\Scripts\python.exe -B tests\compare_opening.py build\trace-moves.exe
```

Both engines now read −182 at node 36. C still has one ply to search and
plays a7a5. The reference reduces that ply to zero and uses the score in
quiescence. At depth two C reports +48 cp at 169 nodes and the reference
reports +87 cp at 56.

## Lesson 66 — Remember the move that raised alpha

In the position from lesson 65, White can play Rxg1 and score +500.
Should the table remember Rxg1? That depends on what the search asked
the move to prove. In a wide window, White can stand pat at −400.
Rxg1 raises alpha to +500, so we save it. If alpha already starts at
+500, the same capture ties the threshold. A first visit with that
window leaves the move slot empty. If an earlier visit already saved
Rxg1, the tie leaves that move available.

The C search records alpha just before the move loop, after considering
stand pat. When the loop finishes with a higher alpha, the first move of
the best line tells us which move earned that increase. The same rule
works when a quiet king move gets out of check or a capture reaches beta
and ends the search early.

The table keeps up to 64 positions with saved moves during each `go`.
A new improving move for the same position updates its slot. Keeping the
move slots separate lets us save a check evasion even though a checked
king cannot stand pat.

There are two consecutive lookups to watch in the opening trace.
At the start of depth two, the starting position has e2e4 saved for
White. After White plays it, the table has Black's evaluation of −182.
Black stood pat there at depth one, so the move lookup is empty.

```text
cached-move e2e4 nodes 35
play 36 ply 0 e2e4
seldepth-rise 1 nodes 36
cached-static -182 optimism -54 nodes 36
cached-move none nodes 36
```

Rebuild the trace executable as in lesson 51 and run the comparison.
It checks both C lookups and the reference entry after e2e4.

```powershell
.\.venv\Scripts\python.exe -B tests\compare_opening.py build\trace-moves.exe
```

## Lesson 67 — Reduce a PV node by one ply when it has no preferred move

After White plays e2e4 at node 36, Black has one ply left on the
principal variation (PV). Black is outside check and the table has no
reply saved. C now follows the reference here and subtracts one from
the remaining depth. At zero it enters quiescence on the same board.
The node counter advances only when search plays a move.

Black stands pat at the saved −182 and plays no capture. White therefore
gets +182, above the window of 102 to 140. The first attempt ends at node
36. Both engines widen the window to 102 to 201 and play e2e4 again at
node 37. Rebuild the trace executable as in lesson 51 to check this sequence.

```powershell
.\.venv\Scripts\python.exe -B tests\compare_opening.py build\trace-moves.exe
```

With two plies remaining, the same rule leaves one ply of ordinary
search. A saved move, a check evasion, or a scout search keeps its
full depth. The root already has a candidate move. Selective depth
records arrival at the PV node before the reduction.

| Starting position at depth two | C | Reference |
| --- | --- | --- |
| UCI score and PV | +87 cp, e2e4 | +87 cp, e2e4 |
| Cumulative nodes | 84 | 56 |

At node 38 both play d2d4. C retries at root depth two, so its scout
search plays Black's a7a5 at node 39. The reference retries at root
depth one after exceeding beta. Its node 39 is White's next candidate,
e2e3. This retry depth is the next difference to study.

## Lesson 68 — Shorten the root retry after a fail-high

When a root move scores at least beta, the search has enough evidence to
stop the attempt. We widen the window and try again. The reference also
shortens this retry by one ply. A second consecutive fail-high takes off
another ply, down to a minimum of one. If the score falls at or below
alpha, the next attempt returns to the full depth of the iteration.

The C loop keeps two integers for this. `depth` is the iteration that UCI
will report. `attempt_depth` is how many plies to give the next root search.
Only the latter changes between retries. Nodes accumulate across attempts,
and the selective depth reached on the first attempt still counts.

In the opening, the depth-one iteration has already used 35 nodes. The
first attempt at depth two plays e2e4. It returns +182 in internal units,
above beta. The retry starts with e2e4 again and searches all 20 moves
with a single ply at the root.

| Attempt depth | Window | Returned score | Nodes played | Cumulative nodes |
| ---: | --- | ---: | ---: | ---: |
| 2 | 102 to 140 | 182 | 1 | 36 |
| 1 | 102 to 201 | 182 | 20 | 56 |

Both engines report `depth 2 seldepth 2 score cp 87 nodes 56 pv e2e4`.
To check every played move and its returned score through both opening
iterations, rebuild the trace executable as in lesson 51 and run

```powershell
.\.venv\Scripts\python.exe -B tests\compare_opening.py build\trace-moves.exe
```

At depth three both engines start with e2e4 at node 57. The next move
differs. C tries a7a5 at node 58 and the reference tries a7a6.

## Lesson 69 — Break ties between quiet replies

At depth three, both engines play e2e4 at node 57. Why did C then try
a7a5 while the reference tried a7a6? There are 20 legal replies, all
quiet. The reference assigns every reply the same ordering score, −384.
C also has a tie across all 20 replies, at zero. Within each engine,
the order of generation decides which move comes first.

| | First four candidates before quiet sorting |
| --- | --- |
| C board scan | a7a5, a7a6, b7b5, b7b6 |
| Reference pawn batches | a7a6, b7b6, c7c6, d7d6 |

The reference generates all eight single pawn pushes, then all eight
double pushes, then the four knight moves. We already described that
order in C for root moves. The quiet-move sort now uses the same
comparison below the root whenever two scores tie. A higher history
score can still bring a later candidate to the front.

Rebuild the trace executable as in lesson 51 and run the opening
comparison. It reads all 20 scores from the reference move picker and
checks that both engines play a7a6 at node 58.

```powershell
.\.venv\Scripts\python.exe -B tests\compare_opening.py build\trace-moves.exe
```

At node 59, C tries Black's next reply, b7b6. The reference has already
returned +364 to White, above the root window of 155 to 195, and plays
e2e4 again on its retry. Depth two still matches at 56 nodes. At depth
three, C reports +63 cp at 1066 nodes and the reference reports +175 cp
at 78 nodes.

## Lesson 70 — Why Black returns after a6

At nodes 57 and 58, both engines play e2e4 and a7a6. White now has a
quiescence window of 155 to 195. The C engine evaluates the board at
+353. The reference starts with the same evaluation, adds a learned
correction of 11, and stands pat at +364. Both values reach beta, so
White can return immediately.

Now look at the same result from Black's side. Black gets −364 for a6
with a window of −195 to −155. That result is below alpha. Black still
has a reason to look for a better reply. The reference does ask its
move picker for another candidate.

| What happens at Black's node | Nodes so far |
| --- | ---: |
| Play a7a6 and receive −364 | 58 |
| Pick b7b6 as the second legal candidate | 58 |
| Reject b7b6 using continuation history | 58 |
| Ask the picker to skip further quiet moves and exhaust the list | 58 |

Continuation history records how a reply has scored after particular
earlier moves. The reference reads three entries for b6. Their values
are 0, −1, and −1. Their weighted sum is `128 * (0 - 1 - 1) = -256`.
At the remaining depth of one, the shallow quiet-move pruning threshold
is zero. The negative sum lets search skip b6 before playing it.

The move-count rule also takes effect on this second candidate. Black's
static evaluation is classified as non-improving, giving a limit of
`(3 + 1 * 1) / 2 = 2`. The picker has already delivered b6 when search
sets the flag. Its **next** call skips quiet moves. Every remaining reply
here is quiet, so Black returns −364 for the one move it searched.

White receives +364 at the root and retries e2e4 at node 59. C spends
that node playing b7b6. In a control run, letting just this b6 pass the
reference's history test made it play b7b6 at node 59 as well.

Rebuild the trace executable as in lesson 51 and run the comparison to
see the two windows, the evaluation correction, and the difference
between picking a candidate and playing it.

```powershell
.\.venv\Scripts\python.exe -B tests\compare_opening.py build\trace-moves.exe
```

## Lesson 71 — When to stop trying quiet moves

After `1. e4`, Black has 20 legal replies. At the first depth-three
attempt, Black's search has one ply left. It tries `a7a6` first and
picks `b7b6` second. This second candidate is where the move-count
rule takes effect. It tells the move picker to skip the ordinary quiet
moves **after** this candidate. The C engine still plays `b7b6`.

How many candidates should search consider? Compare the current static
evaluation with the one two plies earlier, when the same side was on
move. A higher score means the position is improving. At remaining
depth `d`, the limit is `3 + d * d` for an improving position. Otherwise,
divide that number by two, rounding down. A side's first turn has no
earlier evaluation and uses the smaller limit. At depth one this gives
Black a limit of two. Every legal candidate counts toward it, including
captures.

The rule applies below the root when the side to move has a knight,
bishop, rook or queen, and a move already searched has scored above
the tablebase-loss boundary. Check evasions stay available. A preferred
move, killer moves and the remembered countermove also keep their places.
When the limit is reached, a loop copies the moves that survive into
the remaining slots. This preserves the order of any deferred captures
and promotions.

| Starting position, first depth-three attempt | C | Reference |
| --- | --- | --- |
| First reply | `a7a6` at node 58 | `a7a6` at node 58 |
| Second candidate | Plays `b7b6` at node 59 | Rejects `b7b6` by continuation history |
| Remaining 18 ordinary quiet replies | Skips all 18 | Skips all 18 |
| First root retry | `e2e4` at node 60 | `e2e4` at node 59 |

The completed depth-three search now reports `e2e4` at +87 cp and
102 nodes, down from 1,066 nodes in lesson 70. The reference reports
`e2e4` at +175 cp and 78 nodes. Its continuation-history test for
`b7b6` and its evaluation correction after `a7a6` are still visible
in the opening comparison.

## Lesson 72 — Why picking b6 costs no node

After `1. e4`, Black has searched `a7a6` and picked `b7b6`. Lesson 71
removed the 18 ordinary quiet replies that follow. Search now has one
more decision to make about the candidate already in hand. Has this
pawn move done well enough after earlier moves to deserve a search?

For a quiet move that gives no check, look up the moving piece and its
destination in three continuation-history rows. Each row belongs to a
move on the current search path. A real move starts with zero for every
reply. A move before the root contributes −1.

| How far back from Black's turn? | Row used for the black pawn going to b6 | Value |
| --- | --- | ---: |
| One ply | White's e2e4 | 0 |
| Two plies | Before the root | −1 |
| Four plies | Before the root | −1 |

Multiply the sum by 128. Black gets `128 * (0 - 1 - 1) = -256`.
At remaining depth `d`, skip the candidate if the result is strictly
below `-3875 * (d - 1)`. Here one ply remains, so the threshold is
zero. A score of exactly zero would let b6 through.

Search makes this test below the root, with non-pawn material on the
moving side, after an earlier move has scored above the tablebase-loss
boundary. It makes a board copy to check whether the candidate gives
check. If history rejects the move, the copy is discarded before the
node counter advances. Only played alternatives can later earn a
history penalty.

Both engines now retry `e2e4` at node 59 and try `d2d4` at node 60.
The scores already differ on the retry. C gets +182 internal units
for e4 and the reference gets +364. At node 61 C searches Black's
`a7a6` after d4, while the reference has returned to the root for
`e2e3`. The completed depth-three reports are +87 cp in 97 nodes
for C and +175 cp in 78 nodes for the reference.

## Lesson 73 — From `go depth 3` to `bestmove`

Start a fresh engine and enter `position startpos`, then `go depth 3`.
White has 20 legal moves. The job of the root search is to choose one of
them. The job of a recursive search is smaller. Given a position, a
remaining depth and a score window, what can the side to move achieve?

### Follow the calls

| Who makes the decision? | What happens in this search? | Where to read |
| --- | --- | --- |
| UCI and the root driver | Keep the game position. Search depths 1, 2 and 3 in order. Report the best line after each completed depth, then print its first move as `bestmove`. | C `read_go_command`. Reference `go` in `uci.py` and `thread_search` in `search.py`. |
| One root iteration | Start with a window around the leading move's estimated score. If the result reaches either edge, adjust the window and try again. Several attempts can produce one depth report. | C `search_iteration`. Reference retry loop in `thread_search`. |
| Main search | Check for draws and mate-distance limits. Probe saved search information, evaluate the board when needed, then consider moves in order. Search a child with the colors reversed and negate its score on return. A move reaching the upper edge of the window can end the loop. | C `negamax`. Reference `search_node`. |
| Quiescence search | At the horizon, a capture may have an immediate recapture. Outside check, start with a static evaluation and see whether tactical moves improve it. In check, search evasions. Return the score to the caller. | C depth-zero path in `negamax`. Reference `qsearch_node`. |

On the way back up, a better move can become the first move in the
**principal variation** (PV). The child's line supplies the replies.
Move order matters here. An early cutoff can save an entire subtree,
so engines can agree on the best move and still visit different numbers
of nodes.

### What survives a return?

| Where the information belongs | What it is used for |
| --- | --- |
| One branch | After `e2e4`, the child has Black to move. C uses a board copy and temporarily appends it to the repetition history. When White tries `d2d4` instead, the pawn is back on e2 and the e4 branch is absent from that history. |
| One `go` command | The node count and root-move averages carry across retries and depths. `MoveHints` also survives a return, so a quiet reply that caused a cutoff can be tried early on a later branch. |
| A table entry for one position | On return, search can save a move, a static evaluation, or a searched score for the next visit. A static evaluation describes the board before looking at replies. A searched lower bound means “at least this good after looking at replies.” Whether that bound permits a cutoff depends on the stored depth and the new window. |

The board, legal moves, NNUE evaluation and iterative search are already
runnable in C. Three parts of the reference design are still partial.

- **Saved results.** C keeps separate small arrays for static evaluations,
  moves and quiescence bounds. The reference stores the move, evaluation,
  searched value, depth and bound together and probes them in both searches.
- **Evaluation.** C computes the NNUE score and adjusts it for material,
  optimism and the halfmove clock. The reference also learns a correction
  from earlier searches and applies it before making pruning decisions.
- **Move selection and depth.** C orders a list of legal moves and already
  skips some late quiet replies. The reference asks a move picker for one
  candidate at a time. It can search a late move at reduced depth and
  search it again if the score warrants a closer look.

### A baseline for the next change

| Completed depth | C score / cumulative nodes | Reference score / cumulative nodes |
| --- | ---: | ---: |
| 1 | +87 cp / 35 | +87 cp / 35 |
| 2 | +87 cp / 56 | +87 cp / 56 |
| 3 | +87 cp / 97 | +175 cp / 78 |

Both engines print `bestmove e2e4`. Our next structural step is to give
quiescence its own C function. Entering it on the same board costs zero
nodes. Playing a capture inside it costs one. Those two cases give us a
concrete check on the split, alongside the scores, PVs and counts above.

## Lesson 74 — Give quiescence its own move loop

Consider this depth-one search. White's king on h1 is in check from
the rook on a1. The only legal move is Kh2. Black then has a pawn on
e2 that can promote immediately.

```text
position fen 8/8/8/8/8/5k2/4p3/r6K w - - 0 1
go depth 1
```

The reported line is `h1h2 e2e1q`. Main search spends its one ply
on Kh2. At Black's turn the remaining depth is zero. The new
`quiescence` function takes the legal moves already generated for
that position, starts with Black's static score, and tries captures
and promotions. Promoting to a queen improves Black's score. White
receives the negated score and the promotion appears in the line.

Read `negamax` up to its call to `quiescence`. This is the common
entry for a position. It checks for mate and draws and handles eligible
table cutoffs. When it hands the current position to quiescence, the
board, ply and node count stay the same. Inside `quiescence`, playing
a move enters a child and adds one node, just as in main search.
The child comes back through `negamax` at depth zero. A child in check
must consider quiet escapes as well as captures. A child outside check
can return its static score immediately if it reaches beta.

Both loops use `enter_search_child` to count the move and append its
position to the search history. After the child returns, the caller
pops that history entry. Both use `keep_best_line` to put a better move
in front of the child's replies. The positive-depth loop handles late
quiet-move pruning and history bonuses. The root driver handles retries.

The before-and-after check used all 46 ordinary-chess positions in the
reference benchmark. Every iteration from depth one through four gave
the same UCI report as the previous C engine, including its score,
principal variation and cumulative node count. The starting position
still gives `e2e4`, +87 cp and 97 nodes at depth three.

## Lesson 75 — What can one table entry tell us?

White has a king on a1 and a rook on b1. Black has a king on h8 and
a queen on g1. White to move can play **Rxg1**. Using the material
evaluator in our C search tests, the board starts at −400 for White.
After White takes the queen, the depth-one search returns +500. A
later visit to the starting board has a use for both numbers.

`struct TranspositionEntry` keeps the position and five facts about it.
Here is the entry after searching that position with a window of 499 to
501. A ply is one move by one side.

| Field | Value | What the next search learns |
| --- | --- | --- |
| `move` | `b1g1` | This move raised alpha and is worth trying again. |
| `static_eval` | −400 | White's evaluation before looking at replies. |
| `score` | +500 | The result of looking ahead, from White's side. |
| `depth` | 1 | The search had one ply remaining at this position. |
| `bound` | `BOUND_EXACT` | The returned score fell inside the window of this principal-variation search. |

Change only the window and the same number carries a different promise.
With alpha at 499 and beta at 500, Rxg1 reaches beta. Search can stop
there. Another move might be better, so +500 is a **lower bound**. With
alpha at 500 and beta at 501, no move beats alpha. The result is an
**upper bound**. That visit can keep Rxg1 from an earlier visit even
though it found no new move to save.

An entry can also contain just an evaluation. Its bound is `BOUND_NONE`
and a move with `from == -1` means no move has been saved. Zero is a
valid evaluation. In check, the entry uses `NO_STATIC_EVAL` because
the evaluation inherited from an earlier ply belongs to the search path.

Both main search and quiescence write entries when their move loops
finish. Quiescence records depth zero and uses the reference's lower
or upper bound convention. Both look up the position again on return
because a child may have reused its slot. The C table searches a plain array and reuses
the oldest allocated slot when full. Its 128 positions share the space
previously divided between 64 evaluations and 64 moves. This changes
which evaluations and moves can survive a retry.

For now, search reads the saved evaluation and checks for a saved move
when deciding whether to reduce depth. Quiescence still checks its
separate record of ply and repetition history before returning a cached
bound. The next question is when a main-search caller can safely return
a stored score for its own depth and window.

## Lesson 76 — When can a saved score answer a scout search?

Return to the rook and queen from lesson 75. A depth-one scout searches
the window 499 to 500. Its question is “Can White reach 500?” The first
visit plays Rxg1, reaches beta, and saves a lower bound of 500. On the
second visit the table answers yes. The first visit counts one move.
The second counts zero and returns the score with an empty line of moves.
A principal-variation visit still searches for the line it will report.

The reader checks both the **direction** of the bound and the **depth**
that produced it. Here are examples for a scout at depth one with beta
equal to 500.

| Saved score | Bound | Minimum saved depth for a cutoff | What it proves |
| ---: | --- | ---: | --- |
| 499 | Upper | 1 | White can reach at most 499. |
| 500 | Lower | 1 | White can reach at least 500. |
| 501 | Lower | 2 | White can reach at least 501. The reference requires one extra ply above beta. |
| 500 | Upper | — | White might score exactly 500 or less. The scout still needs an answer. |

An exact score can answer in either direction, subject to the same depth
rule. An entry containing only a static evaluation cannot answer. The
main-search probe comes after mate, draw and mate-distance checks.
Starting at a halfmove clock of 90, the reference continues searching
because the fifty-move draw is close.

**Mate distance travels with the board.** Suppose White can mate in one
move. If search reaches this board at ply two, mate is three plies from
the root. At ply five it is six plies away. We save the distance of one
ply in the table's mate score and restore the root distance on lookup.
A win and a loss use opposite signs. Ordinary evaluation scores pass
through this conversion unchanged.

In C, `scout_table_cutoff` reads the entry and answers the one-point
question. Its caller returns before playing another move on a hit.
Quiescence continues to use its own path-sensitive bounds. The reference
also updates move histories on some table hits, a separate part of how
it orders later moves.

## Lesson 77 — Try the table move first

Put a white pawn on d4, black pawns on c5 and e5, and the kings on a1
and h8. White can capture either pawn. In the material evaluator used by
the C tests, both captures score zero. A scout with a window of −1 to 0
can therefore stop as soon as it tries either capture.

| Visit | First capture | Why search chooses it |
| --- | --- | --- |
| Depth one, empty table | `d4c5` | It comes first in the ordinary capture order. |
| Quiescence, with `d4e5` explicitly tried first in the test | `d4e5` | It reaches beta. The entry saves the move and a depth-zero lower bound. |
| Depth one again | `d4e5` | The saved bound is too shallow to answer. The saved move goes first, and playing it costs one node. |

Lesson 76 asked whether we could return a score. This lesson asks which
move to play when search must continue. Below the root, `negamax` looks
up the saved move and matches its starting square, destination and
promotion choice against the legal list. With a match it can use the
move as its first choice. A missing or invalid hint leaves the ordinary
order and the existing depth-reduction rule in effect.

After sorting the moves, `search_move_first` lifts the matching legal
move to the front and slides the preceding moves over one place. Every
other move keeps its relative order. The list still contains exactly
one copy of the move, complete with any castling or en passant details.

The root driver keeps its choice from iterative deepening or a retry.
Inside the tree, even a saved quiet pawn push can come before captures.
At the horizon, C can try a saved capture or promotion first. In check,
it can also try a saved quiet evasion first. The reference offers saved quiet moves to its
quiescence pruning rules outside check. That is a further difference
in which moves the two engines search.

## Lesson 78 — What can a saved bound tell quiescence before a capture?

Put a white king on a1, a white rook on b1, a black queen on g1 and a
black king on h8. White can play Rxg1. With the material evaluator used
in the C search tests, White starts at −400 and finishes the capture at
+500. Suppose an earlier search of this board saved a lower bound of
+100. How much work does the next visit need to do?

| Window on the next visit | What White does | Score | Moves played |
| --- | --- | ---: | ---: |
| 0 to 100 | The saved bound already reaches beta. | +100 | 0 |
| 0 to 501 | Start at +100, then play Rxg1. | +500 | 1 |

Outside check, `stand_pat_score` starts with the static evaluation.
A lower bound can raise it. An upper bound can lower it. An exact
score can replace it in either direction. A table entry containing
only a static evaluation leaves the starting score alone. In check,
the king needs an evasion, so quiescence skips stand pat altogether.

The table still holds −400 as the static evaluation of the rook
position. The bound changes the starting score for this visit. If it
ends the visit immediately, the principal variation can finish on this
board even though an earlier search looked further.

The same rule appears in an ordinary opening. At depth three from
`startpos`, the C engine tries e4, sees ...a6, and later retries e4.
Black's cached static evaluation after e4 is −182. The previous search
has now given Black an upper bound of −353, so White gets +353 on the
retry. These are internal scores. Over UCI, C reports +169 cp in 98
nodes and the reference reports +175 cp in 78 nodes. Both choose e4.
The reference trace shows one remaining difference after e4 a6. Its
evaluation starts at +353 and its learned correction adds 11.

## Lesson 79 — Learn an evaluation correction from the pawn structure

Play Nf3 and ...Nf6 from the starting position. Both knights have moved,
so NNUE sees a different board. All sixteen pawns are still on their
original squares, and White is on move again. What can White reuse?
It can reuse a small adjustment learned from earlier searches with
these pawns. NNUE still evaluates the pieces on their current squares.

The focused C test gives the starting position a deliberately low
evaluation of −512. A depth-one search finds a quiet move worth 0 with
the test's material evaluator. The difference is +512. Starting with an
empty history, the reference arithmetic gives the following values.

| Step | Result in this example |
| --- | --- |
| Multiply the error by depth and divide by 8. Limit the bonus to −256 through +256. | 512 × 1 / 8 = 64 |
| Add the bonus to the scaled entry. Store it in steps of eight. | (0 + 64) / 8 = 8 |
| Read the entry with the reference's pawn weight. | 10 × (8 × 8) / 128 = +5 |

After the two knight moves, White starts quiescence at +5. Black has its
own row and still gets zero from this pawn structure. A pawn move selects
a new index by combining the keys for every remaining pawn and square.
C scans the 64 squares each time. Each side has 16,384 entries, so different
pawn structures can occasionally share a slot.

Both main search and quiescence apply the correction when they read a
static evaluation. The transposition table keeps the evaluation before
correction, so another visit can apply the latest entry exactly once.
Only a completed main-search move loop can teach a correction. A node
in check skips learning, as does a node whose best move was a capture
or promotion. A lower bound must exceed the estimate to teach an increase.
A fail-low must fall below the estimate to teach a decrease. Later updates
also subtract a fraction of the old entry to keep repeated evidence bounded.

To see the lifetime of the table, run these commands from a fresh engine.

```text
position startpos
go depth 4
go depth 1
ucinewgame
go depth 1
```

Look at the three depth-one reports. White chooses e4 in 35 nodes each
time. The scores are +87, +89 and +87 cp. The second search can use
what the first search learned. The new-game command clears that memory.
The reference also learns from minor pieces and from each side's non-pawn
pieces. This lesson implements the pawn contribution.

## Lesson 80 — What can two positions share after a knight moves?

Go back to the starting position from Lesson 79. In our material test,
White's quiet move scored 512 internal units above the initial estimate.
At depth one, that earned a bonus of 64. The search now uses this evidence
twice. It remembers the pawn structure, and it remembers the squares of
both sides' knights and bishops. White and Black each have their own entries.

Starting from zero, the pawn entry stores 8. The minor-piece entry
stores `64 * 150 / 128`, which is 75. On the next visit, search adds
the two weighted contributions and divides once, rounding toward zero.

| Position with White to move | Matching entries | Adjustment in internal units |
| --- | --- | ---: |
| Original board | Pawns and minor pieces | (10 × 8 × 8 + 7 × 75) / 128 = +9 |
| After Nf3 Nf6 | Pawns | (10 × 8 × 8) / 128 = +5 |
| After e4 e5 | Minor pieces | (7 × 75) / 128 = +4 |

The second and third rows are separate lines from the starting position.
The focused test searches both at the quiescence horizon. Each board
has a material evaluation of zero, so the returned score shows exactly
which correction carried over.

`correction_index` scans the board once. A pawn contributes its color
and square to the pawn index. A knight or bishop contributes its color,
type and square to the minor-piece index. A promotion to a bishop
therefore changes both indices. This lesson stored the low 14 bits of
each square key in `correction_keys.h`. Lesson 120 generates the full
keys and takes those same bits when building the indices.

On later updates, the current minor-piece entry affects how much it
changes. For example, a bonus of −256 gives a change of −300. From
+75, the new entry is `75 - 300 - (75 * 300 / 1024)`, or −246.
The worked test checks that negative update as well as the first one.

## Lesson 81 — What changes when one rook moves?

Give White a king on a1 and a rook on b1. Give Black a king on h8 and
a rook on g8. White can play Rb2 or Rb3. After either move, Black is
on turn. The material is level, the board has no pawns or minor pieces,
and Black's pieces occupy the same squares. Only White's rook square
distinguishes the two positions.

The reference keeps two more correction entries for Black to consult.
One describes White's non-pawn pieces, including the white king. The
other describes Black's non-pawn pieces, including the black king.
Each piece contributes its color, type and square to its owner's index.
Each index selects one of 8,192 entries. White has its own pair of
tables for the positions where White is on turn.

In the C test, give Black's position after Rb2 the same learning bonus
of +64 used in Lessons 79 and 80. Both non-pawn entries start at zero
and each stores +64. Search now combines four contributions and divides
once. The test searches both boards with the material evaluator so the
adjustment is visible directly in the returned score.

| Black to move after | Pawn contribution | Minor-piece contribution | White non-pawn contribution | Black non-pawn contribution | Total divided by 128 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Rb2 | 640 | 525 | 512 | 512 | +17 |
| Rb3 | 640 | 525 | 0 | 512 | +13 |

The zero after Rb3 comes from a fresh entry for White's pieces. Black's
rook and king still contribute through the entry learned after Rb2.
On a later update each entry uses its own previous value. For example,
a bonus of −256 applied to +64 gives `64 - 256 - (64 * 256 / 1024)`,
which stores −208.

From the ordinary starting position, C and the reference now evaluate
the depth-three continuation e4 a6 at +364 internal units. Both report
e4 at +175 cp. C plays 98 moves in the search and the reference plays 78.

## Lesson 82 — When can a scout switch to quiescence?

White has a king on a1. Black has a king on h8 and a queen on f7.
White can move its king, but has nothing to capture. Our material test
evaluates this board at −900. How far below alpha must that estimate
fall before the search can skip the quiet king moves?

The reference calls this decision *razoring*. At a positive-depth scout
node outside check, it starts with the corrected evaluation and refines
it with a compatible table bound. It switches to quiescence when
`estimate < alpha - (469 + 307 * depth * depth)`. All three scores use
internal units. At depth one the margin is 776. Equality matters here.

| Alpha | Alpha minus margin | What happens with an estimate of −900 |
| ---: | ---: | --- |
| −124 | −900 | The estimate equals the threshold. Main search plays king moves. |
| −123 | −899 | The estimate is below the threshold. Quiescence stands pat at −900 and plays zero moves. |

Quiescence gets the window from `alpha - 1` to `alpha`, on the same
board and at the same ply. The scout returns the score quiescence finds.
Consider White's king on a1 and rook on b1 against Black's queen on g1
and king on h8. White starts at −400. With alpha at +500 and depth one,
the threshold is −276, so the scout hands the board to quiescence.
Rxg1 reaches +500 in one node. That reaches the top of the quiescence
window, and the table records a depth-zero lower bound. A quiet move
could also help in another position. Skipping those moves is the
assumption that saves work.

At depth two the margin grows to 1,697. Deeper searches need a larger
gap to take this shortcut. Principal-variation nodes and positions
in check continue through their usual search paths.

To see the effect in the UCI engine, try `position fen 7k/4P3/8/8/8/8/8/7K w - - 0 1`
and `go depth 3` from a fresh game. White still chooses Kg2 at +825 cp.
The search now visits 75 nodes, down from 114 in Lesson 81. The reference
promotes immediately with e8=Q, scoring +876 cp in 77 nodes.

## Lesson 83 — When can a scout return before playing a move?

A scout asks whether the side to move can reach a target score called beta.
Suppose White has a king on a1 and a queen on d1 against a lone king on h8.
The material evaluator used in the focused C test scores this position at
+900. With one ply to search, steady evaluations and neutral history, the
reference allows a margin of 180. Consider two nearly identical searches.

| Beta | What the scout does |
| ---: | --- |
| 720 | Returns +900 immediately because 900 − 180 reaches 720. |
| 721 | Plays a move because 900 − 180 falls one point short. |

This shortcut is called **reverse futility pruning**. The margin starts at
180 per remaining ply. It shrinks by 90 if our corrected evaluation improved
since our last turn, and by another 60 if the current and previous players’
corrected evaluations sum to more than two. Each evaluation is from the
perspective of the player to move, so a positive sum favors the current player.
The previous move’s history score divided by 256 and the absolute size of the
evaluation correction are added to the margin.

The scout compares beta with the same estimate used for razoring. A saved
search bound can raise or lower that estimate. The engine uses the shortcut
only outside check, below depth eight, with an estimate at least beta and
below 22266. A principal-variation mark also protects a position, even if a
later visit reaches it as a scout.

Try `position startpos` and `go depth 3` from a fresh game. Both engines
choose `e2e4` at +175 cp and visit 78 nodes. The opening comparison
checks the move and ply of every one of those visits.

## Lesson 84 — What changes when search passes the turn?

A null move lets search ask, “What could my opponent do if I gave them
the turn?” Suppose White has just played d2–d4 beside a black pawn on e4.
Black could capture on d3 en passant. If Black passes, it becomes White’s
turn, every piece stays on its square, and the en passant opportunity expires.
The original board still lets Black play e4xd3 when search returns to it.

`enter_null_child` copies the parent position, switches the side to move,
clears the en passant target, and advances the halfmove clock. The game’s
fullmove number and castling rights carry over. Search records the child
in its temporary position history. Discarding the copy and popping one
history entry returns to the parent. The pass itself costs zero played nodes.

The two counters have different jobs. Suppose nine quiet moves have been
played and Black passes. The fifty-move clock reaches ten. The repetition
lookback starts at zero because an earlier board belongs to the line before
the hypothetical pass. If both kings step away and back, a new repetition
is possible entirely within this branch.

| In the worked king example | Halfmove clock | Plies available for repetition | Repetition? |
| --- | ---: | ---: | --- |
| Immediately after the pass | 10 | 0 | No |
| After White plays Kb1 | 11 | 1 | No |
| After Kb1, ...Kg8, Ka1, ...Kh8 | 14 | 4 | Yes |

`test_repetition_after_null_move` builds the move history on both sides
of that boundary. The C engine and the Python reference first detect the
repeat on the fourth real move after the pass. The focused tests exercise
the pass directly. Choosing when a scout should try it is the next lesson.

## Lesson 85 — Can we reach beta even if we pass?

Suppose White has a queen and both sides have a king. The material evaluator
in the focused test gives White +900. A scout has two plies left. Its
earlier evaluation was also +900, so the reference asks for a surplus of
`201 - 23 * 2 = 155` before trying a null move. At beta 745 White can try
passing. At beta 746 White plays a real move. If the evaluation improved
since White’s last turn, the required surplus drops by five.

This decision comes after reverse futility pruning. Search can try a pass
at an unchecked scout below the root when the player has a knight, bishop,
rook or queen. The previous move must be a real move in the game tree and
its history score must be below 15075. The table-adjusted estimate must
reach both beta and the corrected static evaluation.

The pass gives the opponent the window `[-beta, 1 - beta]`. Start the
depth reduction at four plies, add one for every three plies remaining,
and add one for each 189 points the estimate exceeds beta, up to six extra.
At our supported root depths of one through four, the reply goes straight
to quiescence. On a table miss it starts with the negative of the parent’s
corrected evaluation and applies the new side’s correction. It can still
play captures.

Give Black a rook on d8 facing White’s queen on d1. Passing now lets Black
play ...Rxd1+. Negating the reply gives White −500, well below beta 245.
White resumes ordinary search and finds Qxd8+. When the pass *does* reach
beta, the scout returns its score with an empty line. The score is capped
below the tablebase-win range because a pass cannot prove a forced win.
The reference adds a verification search from depth 14 onward.

From a fresh starting position, try `go depth 4`. At node 88 C has just
played d2d4. Black’s scout needs −415 and gets −230 by passing. The node
counter still reads 88. Both engines choose e2e4 for White. C reports
+199 cp in 106 nodes, and the reference reports +267 cp in 150 nodes.
Depth three continues to match move for move through all 78 nodes.

## Lesson 86 — When does quiescence try a quiet check?

Give Black a king on h8 and White a king on f6 and a queen on g5. Black
has just one legal move, Kh7. A depth-one search reaches its horizon
immediately after that move. White can now play Qg7 mate. The queen moves
to an empty square, so a search that considered only captures would miss it.

Quiescence starts at depth zero and subtracts one for every move it plays.
The depth controls which candidates it generates when the player is outside
check.

| Quiescence depth | Generated candidates |
| --- | --- |
| 0 | Captures and queen promotions, followed by quiet checks in generation order |
| −1 through −4 | Captures and queen promotions |
| −5 and below | Captures and queen promotions landing on the previous move’s destination |

A legal table move gets the first turn at any depth. A player in check
gets all legal evasions. The quiet-check stage includes discovered checks.
For example, moving a knight off the h-file can uncover a rook’s attack
on the king. Castling belongs to the ordinary quiet stage. Quiescence can
receive a checking castle through the table-move exception.

Selecting a candidate gives search a chance to try it. Two negative
continuation-history entries can rule out a quiet check, as can an exchange
that loses too much material. The horizon cache records the quiescence
depth and, for recaptures, the target square. A score obtained while
searching only recaptures on c3 answers a different question from one
obtained while searching only recaptures on e3.

Try `position fen 7k/8/5K2/6Q1/8/8/8/8 b - - 0 1` and `go depth 3`
from a fresh game. Both engines report `mate -1` in 23, 25, and 27
cumulative nodes at depths one, two, and three. The first report gives
Black’s forced move `h8h7`. The next two show the mating reply `g5g7` as well.

## Lesson 87 — Could this capture raise alpha?

Put White’s king on a1 and pawn on c3, and Black’s king on h8 and pawn
on d4. White can play cxd4. With fresh history and zero optimism, both
engines give White a static evaluation of +78. Quiescence allows 139
points of uncertainty and 208 for the pawn on d4. Its capture estimate is
therefore `78 + 139 + 208 = 425`. All numbers here are internal search units.

| One-point search window | What happens to cxd4? | Returned score | Nodes |
| --- | --- | ---: | ---: |
| 424 to 425 | The estimate clears alpha. White plays the capture. | 131 | 1 |
| 425 to 426 | The estimate equals alpha. White skips the capture. | 425 | 0 |

The reference and C give these same results. The second window asks whether
White can do better than 425. Returning 425 answers that question while
leaving the exact score unresolved. A skipped move can raise the best
estimate returned to the caller, but it earns no place in the principal
variation.

The starting point is the corrected static evaluation plus 139, even if a
table bound changed the stand-pat score. When the victim’s value would lift
the estimate above alpha but the starting point alone falls at or below it,
search asks SEE whether the exchange gains at least one point. If it fails,
only the starting point contributes. En passant has an empty destination,
so the reference gives it zero victim value in this calculation.

Only the first two legal candidates get this material test. Later eligible
candidates are skipped immediately. Checks, promotions, and moves back to
the previous destination are exempt, even as the third candidate. Positions
in check also bypass this rule. The focused test uses the same board twice
to show why the horizon cache must remember the previous destination.

## Lesson 88 — How much can a horizon capture lose?

Put a white bishop on c4, a black knight on d5, and a black pawn on e6.
After Bxd5, Black can reply exd5. The knight is worth 781 and the bishop
825, so White gives up 44 internal units. Replace the bishop with a queen
worth 2538 and the same sequence costs White 1757.

Quiescence uses static exchange evaluation (SEE) just before searching
a move. It accepts an estimated exchange of −83 or better. The bishop
therefore gets a search, while the queen stays on c4. Lesson 87 also used
SEE, with a threshold of +1, to decide whether a capture could raise alpha.
A recapture is exempt from that earlier test and still faces this final one.

In check, the side to move must play. Its best score starts at negative
infinity, and the final exchange test applies only once the best score is
strictly above `TABLEBASE_LOSS`. To see why, put White’s king on a1, pawns
on a2 and b2, and queen on g4. With black rooks on d1 and d8, the only
reply to the rook check is Qxd1. Searching it reveals ...Rxd1 mate two
plies from the starting position. Skipping Qxd1 would get the distance wrong.

These are direct quiescence searches at depth −1 with a full window and
the NNUE evaluator. The C engine and the reference agree on all three.
Scores are from White’s perspective in internal units. The node count is
the number of moves actually searched.

| Position (White to move) | Score | Nodes |
| --- | ---: | ---: |
| `7k/8/4p3/3n4/2B5/8/8/K7` | −158 | 2 |
| `7k/8/4p3/3n4/2Q5/8/8/K7` | +1001 | 0 |
| `3r3k/8/8/8/6Q1/8/PP6/K2r4` | −31998 | 2 |

## Lesson 89 — Which tied capture comes second?

A white rook on d4 can take black pawns on d2 and b4, or a black queen on
g4. With empty capture history, the queen capture has the highest ordering
score. Which pawn capture will the search try next?

| Step | First | Second | Third |
| --- | --- | --- | --- |
| Generate the rook's captures in destination-square order | Rxd2 | Rxb4 | Rxg4 |
| Swap the queen capture into the first slot | Rxg4 | Rxb4 | Rxd2 |

The two pawns have equal value. The reference takes the first maximum
among the remaining moves, so Rxb4 is next. Rxd2 moved to the end in the
first swap. That matters because Lesson 87 can skip the third capture.
Capture history can change the ordering score. SEE from Lesson 88 gets
its say later, when search decides whether to play the chosen move.

In C, `generate_quiescence_moves` first puts the captures in the reference's
generation order. `pick_best_capture` uses a loop and a swap to choose the
next one. A pinned piece can still influence the order. Its capture takes
part in the swaps, then the king-safety test removes it before search counts
a node.

The recapture-only stage shows the same effect. Start from
`7k/8/8/4p3/7N/3P1P2/6q1/K7 b - - 0 1` and play ...e4. White generates
dxe4, fxe4, and Nxg2. Taking the queen on g2 scores highest, so Nxg2 swaps
with dxe4. At quiescence depth −5 only moves back to e4 qualify. White
therefore tries fxe4 first.

With NNUE, an empty table, and a full window, both engines choose fxe4,
return −942 internal units, and search two nodes. Set beta to −1452 with
the same starting alpha of −32001, and fxe4 answers the question in one
node. The second pawn capture never needs to be played.

## Lesson 90 — Which quiescence moves belong in the principal variation?

Return to the forced check from Lesson 88. The position is
`3r3k/8/8/8/6Q1/8/PP6/K2r4 w - - 0 1`. White must play Qxd1 and Black
replies Rxd1 mate. Searching from this board gives White a score of −31998,
two plies away from the engine's mate score of −32000.

A scout asks whether White can reach beta. If it searches a move that
succeeds, it can save that move and a lower bound in the table. A principal
variation (PV) search also builds a line. Whenever a played move improves
both the best score and alpha, it copies that move followed by the child's
PV. Reaching beta counts as an improvement. Merely tying alpha leaves
the line empty if no earlier move improved it.

Here are four successive visits at quiescence depth −1. Start with an
empty table and keep it between visits. The C engine and the reference
return −31998 every time and agree on each node count and continuation.

| Visit | White's window | Nodes this visit | Continuation |
| --- | --- | ---: | --- |
| Scout | −31999 to −31998 | 2 | Empty |
| Same scout again | −31999 to −31998 | 0 | Empty |
| PV | −31999 to −31998 | 2 | Qxd1 |
| PV | −32001 to +32001 | 2 | Qxd1 Rxd1# |

The second scout can answer from the saved lower bound. The third visit
still searches the check evasion. A PV child receives the window
`[-beta, -alpha]`, so Black's alpha is +31998. Rxd1# scores exactly
+31998, and Black returns an empty line. White beats its own alpha and
records Qxd1. In the last visit Black also beats alpha, so White can copy
the mating reply.

In C, `quiescence` passes the node type to each child. A scout child gets
the one-point window `[-beta, 1 - beta]`. The move used as a table hint
is kept separately from the line copied into the PV.

## Lesson 91 — Why search the root move again after it reaches beta?

Play `1.e4 e5 2.Nf3 Nc6 3.Bb5 a6` and ask for depth one. The first
search window is −19 to +19 in internal units. White tries a3 at node 1.
It scores −110, leaving alpha at −19. At node 2 White plays Bxc6 and
asks a narrower question with a scout. Can Bxc6 beat −19?

| Search of the position after Bxc6 | Window from White's side | New nodes (move played) | Score for White |
| --- | --- | --- | ---: |
| Scout | −19 to −18 | 3 (d7c6), 4 (f3e5), 5 (b7c6) | +54 |
| Principal variation search | −19 to +19 | 6 (d7c6), 7 (b7c6) | +54 |

The two pawn recaptures are alternatives for Black. The scout already
clears beta, but White may need to report Bxc6 as its new best root move.
The reference searches
Black's position again with the root's current window so it can collect
the continuation. The bishop stays on c6 for both calls. Only moves
played below it add nodes during the second call.

Both calls return a lower bound of +54. Only now does the root finish
this attempt and widen its window. The C engine and the reference finish
depth one with the same **+91 cp, 47 nodes, and Bxc6 dxc6**. Their traces
agree through node 44. At node 45 C tries Nxe5 and the reference tries Bxa6.

In `negamax`, the first PV move uses the current window directly. Later
moves start with a scout. An improvement strictly above alpha gets a PV
search at the root, including when the score equals beta. Below the root,
a later move at a PV node gets that second search only for a score
strictly between alpha and beta. A scout node needs only its bound.

## Lesson 92 — How deep should the next move be searched?

Return to the Ruy Lopez after `1.e4 e5 2.Nf3 Nc6 3.Bb5 a6`. Depth one
ended at node 47. White begins depth two with a window of +153 to +193
in internal units. Watch the depth passed to Black for two successive moves.

| Root move | Node | Depth passed to Black | What happens |
| --- | ---: | ---: | --- |
| Bxc6 | 48 | 1 | The search returns +191 for White, raising alpha from +153. |
| Bf1 | 52 | 0 | Black starts in quiescence. White's scout returns −148. |

The first score falls strictly inside the window. White keeps the score
and line for Bxc6, then reduces its local depth from two to one. The child
of the next move gets `depth - 1`, which is now zero. Both engines finish
the requested depth-two iteration at **+91 cp and 82 nodes**, with the line
Bxc6 dxc6 Nxe5.

The C code changes `depth` inside the move loop in `negamax`. The move
must beat alpha and stay below beta. At least two plies must remain, beta
must be below +12535, and the score must be above −12535. These limits
use internal units. Equality at either limit preserves the depth. A second
improvement can shorten the search again until the local depth reaches one.

Later moves use that depth for their replies and for the limit on quiet
moves. When this visit finishes, its history updates and transposition
table entry use the final local depth. The caller still has its own depth.

One position shows why this rule alone cannot reproduce every search.
With White Ke6 and Qb4 against Black Kh8, the preceding lesson found
Kf7 and mate in two at depth four. This version chooses Qb8 (+1058 cp,
346 nodes). The reference still finds Kf7 (mate in two, 270 nodes).

## Lesson 93 — When does a late move earn another search?

Play `1.e4 e5 2.f4` and search to depth four. In the line starting with
2...d6, Black's search asks whether White can reach
−296. White has a one-point window from −297 to −296. The second move
tried for White is b3. Both engines make the following decisions, with
scores given from White's side in internal units.

| Visit to b3 | Depth passed to Black | Result for White |
| --- | ---: | --- |
| First scout | 1 | −296 beats alpha by one point. |
| Second scout | 3 | −410 falls below alpha. White keeps looking. |

Why does a one-point improvement earn **three** plies when two were
planned? The test compares the scout score with the best move actually
searched. Before b3 that score was −409 in the reference and −399 in C.
Both are well below alpha. With two plies planned, a gain of more than
`42 + 2 × 2 = 46` over that best move earns an extra ply.

The first scout depth depends on the current depth and the move's place
in the list. The reference uses logarithms of both numbers, then adjusts
for the window, node type, previous cutoffs and move history. In C,
`late_scout_depth` does the arithmetic in units of 1/1024 of a ply.
It divides by 1024, dropping the fractional part. The trial depth ranges
from one ply to one beyond the planned child depth.

Only a scout that started shorter than planned and beat alpha enters
the retry decision. For a planned child depth of `d`, a score below
`best + d` removes a ply. A score above `best + 42 + 2 × d` adds one.
Equality at either boundary keeps `d`. If the revised depth has already
been searched, no second scout is needed. Otherwise search visits the same
child again with the same one-point window. A PV search can still follow
under the rule from Lesson 91. The parent plays the move just once.

In the Ke6/Qb4 versus Kh8 ending from Lesson 92, the C engine again
finds Kf7 and reports mate in two at depth four. Both engines give the
line Kf7 Kh7. C counts 413 nodes and the reference counts 270.

## Lesson 94 — What did the last quiet move do for its player?

At node 36 of a fresh starting-position search, White has just played e4.
Before the move, White's corrected static evaluation was +79. After the
move, Black evaluates the board at −182. From White's seat that is +182,
a gain of 103 internal units. What can the engine learn before Black has
even searched a reply?

Both engines add `16 × 103 = 1648` to the history for White's e2–e4.
One stored history point represents 64 units. The entry started at zero,
so it becomes `1648 / 64 = 25`, rounding toward zero. The move picker
reads that entry the next time it ranks quiet moves. The evaluation of
the board itself stays the same.

In `learn_from_evaluation`, the signed gain is `-after - before` because
the two players evaluate from opposite sides. The bonus is limited to
±2000. Each update also forgets a fraction of the old scaled entry,
`abs(bonus) / 7183`. Multiply before dividing to keep the fractional
effect on large entries. The final stored value fits in −128 through +127.

The parent remembers which history entry its child can update. The move
must start outside check, leave the opponent outside check, and take no
piece. En passant removes a pawn.
Castling and a forward promotion can qualify. Castling uses the rook's
starting square as the destination in the history table.

A main-search visit applies the update after obtaining its corrected
static evaluation. That includes the depth-one PV visit at node 36,
where the missing preferred move sends the search into quiescence.
A visit that starts in quiescence skips the update.

The next e4 visit shows how two learning rules interact. At node 57,
the reference starts with a history entry of 27, and C starts with 29.
Both use the same static evaluations (+89 and −182) and finish with
entries of 44 and 46. Between these visits the engines gave e4 different
credit for its search results. They still agree on every move through node 78.
At depth four, C chooses d4 in 122 nodes. The reference chooses e4 in
150. In the queen ending from Lesson 93, C now chooses Qb8 in 261
nodes and misses the reference's mate in two with Kf7 in 270 nodes.

## Lesson 95 — Which quiet moves should a completed search remember?

A move can raise alpha and give us a better line even when the search
continues. When the node finishes, the engine remembers the quiet move
that raised alpha to its final value. It becomes the newest killer at
this ply and the countermove to the previous move, if there was one.

In `record_quiet_results`, the depth determines how much to change the
history entries. Use the depth at the end of the move loop. Add one if
the best score beats beta by more than 140 internal units. The winning
quiet move receives `history_bonus(depth) × 873 / 1024`. Each quiet move
among the first 32 candidates that was searched and failed to raise
alpha receives `-history_penalty(depth) × 1185 / 1024` in main history.
An earlier move that raised alpha escapes the penalty when a later move
overtakes it. A skipped move contributed no score, so it gets no penalty.

Follow White's e4 entry across two opening iterations. These are stored
history points. The middle column is the change passed to the update
function, in units of 1/64 of a point.

| Event | Change | Entry before → after |
| --- | ---: | ---: |
| Node 36, the evaluation improves after e4 | +1648 | 0 → 25 |
| e4 reaches beta on the first depth-two attempt | +302 | 25 → 28 |
| e4 stays best on the retry, which finishes at depth one | −28 | 28 → 27 |
| Node 57, the evaluation improves after e4 again | +1488 | 27 → 44 |

The depth-one formula gives `388 × 1 − 421 = −33`. Multiplying by
`873 / 1024` and rounding toward zero gives the small negative update.
Both sources of feedback now write to the same signed-byte entry using
the decay and rounding from Lesson 94.

From a fresh starting position at depth four, both engines choose e4,
score +267 cp, and give the line **1.e4 b6 2.d4**. The opening comparison
checks all 150 played moves in order, including their ply. In the queen
ending C chooses Qb8 in 261 nodes, while the reference finds mate in
two with Kf7 in 270.

## Lesson 96 — What does a failed reply tell us about the previous move?

At node 57 of the opening search, White has played e4 and Black needs
to beat alpha, −195. Black tries a6. At node 58, White's position scores
+364. From Black's seat that is −364. The remaining replies get pruned,
so Black finishes below alpha. This is a **fail-low**. The completed
search now supplies evidence about the move that set Black this problem,
White's e4.

`fail_low_weight` combines several observations. Here is the calculation
at node 58, using the reference's internal score units.

| Observation | Weight |
| --- | ---: |
| Black is searching a principal-variation node. | 39 |
| −364 is at least 108 below Black's static evaluation of −182. | 115 |
| −364 is at least 83 below White's static evaluation of +89 viewed from Black's seat (−89). | 119 |
| e4's move-ordering statistic was −2907. Dividing 2907 by 113 rounds down to 25. | 25 |
| **Total** | **298** |

An expected cut node earns the same 39 points as a principal-variation
node. Depths above five and a previous move tried ninth or later add weight too.
Each evaluation comparison applies only when its side was outside check.
An established move with a high ordering statistic can reduce the
weight, down to zero.

At depth one the history bonus is −33. Main history receives
`−33 × 298 / 307 = −32` after rounding toward zero. Both engines
therefore change White's e4 entry from **44 to 43**. The negative sign
comes from the shallow-depth bonus. At depth two that bonus is +355.

The same result also updates the continuation histories for e4, starting
with the move immediately before e4 and looking back up to six moves.
These updates use a divisor of 160 followed by each row's usual weight.
If White was escaping check, only the nearest two rows participate.
There are no earlier search moves in this opening example. If the previous
move was a capture or a search pass, it gets no fail-low update. A noncapturing promotion
qualifies, with the promoted piece on the destination for the reply lookup.

The opening still matches through all 150 moves searched at depth four.
In the Ke6/Qb4 versus Kh8 ending, C chooses Qb8 in 261 nodes and the
reference finds mate in two with Kf7 in 270.

## Lesson 97 — Which earlier move allowed a strong reply?

In the depth-four opening search, Black tries both …b6 and …c6 after
1.e4. Each time, White finds 2.d4. Lesson 95 taught the engine to
remember White's successful reply. There is also something to learn
about Black's choice. The continuation-history row for e4 records how
well each Black reply has worked after that particular move.

The parent marks a noncapturing move for a possible penalty in two cases.
First, its place in the move list matters. A transposition-table miss
selects the first candidate, and a hit selects the second. A hit counts
even if the entry contains only an evaluation. Second, the newest killer
at the parent's ply qualifies wherever it appears in the list.

The child applies the penalty when it finishes searching with a move that
raised alpha. That reply can be a capture, and it can finish inside the
window or reach beta. The penalty goes to the previous move's
continuation histories. Its main-history entry receives no penalty from
this rule.

| Node | Black's move after e4 | Why it qualifies | Reply | Entry before → after |
| ---: | --- | --- | --- | ---: |
| 104 | b6 | Newest killer, tried first after a table hit | d4 | 2 → 1 |
| 107 | c6 | Second candidate after a table hit | d4 | 0 → −3 |

Both engines give these updates. At node 107, White's search finishes at
depth two. The depth penalty is 548. Weighting it by 993/1024 gives a
penalty of 531. The nearest continuation row receives
`−531 × 949 / 1024 = −492`, rounded toward zero. At 128 units per stored
point, the entry goes from 0 to −3. The existing continuation update
handles older rows and the shorter lookback after a check evasion.

From the starting position, the fixed-depth comparison still matches all
150 played moves in order and the line **1.e4 b6 2.d4** at +267 cp.
In the Ke6/Qb4 versus Kh8 ending, C still chooses Qb8 in 261 nodes,
while the reference finds mate in two with Kf7 in 270.

## Lesson 98 — What can a saved move teach without being played again?

A scout asks whether the side to move can reach beta. Suppose White
needs 500 and a sufficiently deep table entry already gives a lower
bound of 500 with the quiet move Rc1. White can answer the question
without playing Rc1. The reference also remembers *how* White reached
that bound.

In the focused test, White asks this question at depth two after …Rg1.
The bonus for the saved quiet move is `355 × 1124 / 1024 = 389` units.
Starting from zero, Rc1 gains six main-history points and two points in
the continuation row for replies to …Rg1. It also becomes a killer and
the countermove to …Rg1. The scout returns 500 after searching zero moves.

There is a second update when the previous move took no piece and was
one of its parent's first two candidates. Its continuation histories
receive a penalty. In the same test, the entry for …Rg1 after Ka1 drops
from zero to −7. A saved capture such as Rxg1 can trigger this penalty
too. A bound below beta or an entry with no move supplies no move to
learn from.

The halfmove clock separates two decisions. At 89 a qualifying bound
can end the scout immediately. At 90 the engine still applies the
history updates, then searches on because the fifty-move draw is near.

In the Ke6/Qb4 versus Kh8 ending, both engines reuse a saved …Kh7 at
depth one. Its bonus is −36 units. At C's node 243 the entry rounds
back to −13. At the reference's node 269 it rounds back to −5. The
update rule agrees even though the earlier search histories differ.

### Fixed-depth comparison set

`tests/compare_fixed_depth.py` runs the same 12 positions at depths one
through four. Each position and depth gets a fresh process for each engine.
The reference uses one worker and a 1 MiB hash table. Both engines receive
the same UCI position command, including the played moves in the repetition
case. An exact pair requires the same best move, score type and value,
principal variation, and reported node count.

```powershell
.\.venv\Scripts\python.exe -B tests\compare_fixed_depth.py build\learning-chess.exe --max-depth 4
```

Each differing cell names the fields that disagree. Add `--strict` to
return a failing exit status if any pair differs. The Lesson 97 baseline
and the Lesson 98 result both have **28 of 48 exact pairs**.

| Positions | Depths matching at Lesson 98 |
| --- | --- |
| Starting position, knight repetition, en passant, check evasion, pawn ending, fifty-move boundary | 1, 2, 3, 4 |
| King's knight opening | 1, 2 |
| Castling rights, queen mate in two | 1 |
| King's Gambit, queen recapture, promotion | None yet |

The separate opening trace also checks the order of all 150 played moves
at depth four. The comparison set measures the UCI results across positions.

## Lesson 99 — When does search try an underpromotion?

Put a white king on c6, a white pawn on c7, a black king on h7, and a
black rook on b8. White can promote by pushing or capturing. On the
depth-one retry, both engines now try the moves in this order.

| Move-picker stage | White's candidates, in order |
| --- | --- |
| Preferred move | cxb8=Q |
| Remaining capture-stage move | c8=Q |
| Quiet stage, with tied history scores | cxb8=R, cxb8=B, cxb8=N, c8=R, c8=B, c8=N, Kc5, Kd5, Kd6, Kd7 |

The reference groups promotions by the piece the pawn **becomes**.
A queen promotion enters the capture stage even on an empty square.
A rook, bishop, or knight promotion enters the quiet stage even when
it takes a rook. Here the tied moves follow generation order. A better
quiet-history score can bring the forward underpromotions ahead of the
capturing ones. All promotions still count as tactical moves when the
search records the result.

`in_capture_stage` expresses that distinction in C. The main search
uses it to order moves, defer losing captures, and skip later quiets.
Quiescence uses it when collecting captures. A side in check uses its
separate evasion list. In the position above, both engines choose
**cxb8=Q**, score it at **+815 cp**, and visit **13 nodes** at depth one.
Those three results already agreed in Lesson 98. The order in which the
engines reach them now agrees too.

### Why the promotion fixture still differs

Remove the black rook and move the black king to a7. Both engines try
c8=Q first. It stalemates Black. C checks for legal moves on arrival
and scores the draw at zero. The reference enters quiescence outside
check and uses its static evaluation, returning +1781 internal units
from White's perspective. That difference occurs before either engine
tries an underpromotion.

At depth one C chooses **c8=R** in 12 nodes, while the reference
chooses **c8=Q** in 11. The fixed comparison set still has **28 of 48**
exact results. This position gives us a separate question to examine
about how quiescence recognizes the end of a game.

## Lesson 100 — When does search recognize stalemate?

White has a king on c6 and a pawn on c7. Black has only a king on a7.
After **c8=Q**, the queen covers a8 and b8 along the eighth rank
and a6 along the c8–b7–a6 diagonal. The white king covers b6 and b7.
Black is outside check and has no legal move.
The game is drawn.

Why, then, do both engines choose c8=Q at depth one and report **+856 cp
in 11 nodes**? The answer depends on which search sees Black's turn.

| Where the position is examined | What the search does |
| --- | --- |
| UCI root after c8=Q | Reports a draw. C prints `bestmove 0000`. |
| Main search below the root | If the full move loop finds no legal move outside check, it scores the draw at zero. |
| Quiescence outside check | Starts with the static evaluation (the stand-pat score). With no tactical move to improve it, Black keeps the evaluation of being a queen down. |

A depth-one search reaches the third row immediately after promotion.
The C engine already has the legal move list at this point. Previously
it returned zero as soon as it saw the empty list. Now `negamax` lets
the search that examines the position assign its score. The distinction
also matters when a depth reduction sends a main-search visit into
quiescence. In check, the engine still looks for an evasion and scores
checkmate when none exists.

These commands show both results in the same UCI session.

```text
position fen 8/k1P5/2K5/8/8/8/8/8 w - - 0 1
go depth 1
position fen 8/k1P5/2K5/8/8/8/8/8 w - - 0 1 moves c7c8q
go depth 1
```

The fixed-depth comparison now has **29 of 48 exact results**, up from
28. At depth two both engines still choose c8=Q at +856 cp. C uses 22
nodes and the reference uses 21. On the retry, C plays ...Ka6 after
c8=N a second time. The reference skips that reply. At depths three
and four the reference finds mate in two with c8=R. C chooses Kd7 at
both depths and misses the mate.

## Lesson 101 — When can quiescence skip a reply?

Return to White's king on c6 and pawn on c7 against Black's king on a7.
White has already found c8=Q. When the search tries **c8=N+**, it only
needs to know whether the knight promotion could improve on the queen.
It asks that question with a one-point window. From Black's side,
any reply scoring at least **−1781** is enough to reject the knight.

| Visit after c8=N+ | What Black knows | Nodes spent on Black's reply |
| --- | --- | ---: |
| Depth-one iteration | Black plays ...Ka6 and scores −122. The search saves that lower bound. | 1 |
| Depth-two retry | The table says Black can reach at least −122. That already clears −1781. | 0 |

These numbers are internal search units. The lower bound tells us what
Black can achieve with one reply. Black could have an even better move
and the choice between the two promotions would stay the same.

The C engine now reads that bound from the same transposition table
where it saved the position's evaluation and move. Earlier lessons kept
a second list of quiescence results and cleared it when the next
iteration changed the evaluation's optimism. That discarded the proof
from ...Ka6.

Two details determine whether the table can answer a scout. First, the
saved search must be deep enough. A position in check or a depth-zero
visit needs a stored depth of at least 0. Other quiescence visits can use
depth −1. Second, the bound must answer the window's question. A lower
bound at or above beta proves the cutoff. An upper bound below beta
proves the move falls short. An exact score answers either way. A
principal-variation visit still searches for the moves in its line,
and the engine checks for a draw before probing for a cutoff.

At depth two, both engines now choose **c8=Q at +856 cp in 21 nodes**.
The queen mate-in-two fixture also matches at depths two and three,
bringing the comparison to **32 of 48 exact results**. At depths three
and four in the promotion puzzle, the reference finds mate with c8=R
and C still chooses Kd7.

## Lesson 102 — Which parts of a table entry should a new search replace?

A table entry helps answer two questions. Which move should we try
first? How much do we already know about the score? Different searches
of the same board can supply the best answer to each question.

In the C test, White has a king on a1 and a rook on b1. Black has a king
on h8 and a queen on g1. We give the table a depth-six upper bound of
−380 with no preferred move. Then we ask quiescence to search the board.
It finds **Rxg1** and returns **+500** with the test's material evaluator.
The caller receives +500 from this search. The table keeps the depth-six
score and records Rxg1 for the next visit.

In `save_search_result`, a supplied move is written first. A visit with
no move keeps the one already saved for the same position. The score,
bound, static evaluation, depth, and principal-variation (PV) mark are
then updated together. An incoming exact score always replaces them.
For other bounds, a new search can be up to three plies shallower than
the saved search, or five plies shallower when the new result carries
the PV mark.

| Incoming result for a saved depth-six entry | Score kept in the table |
| --- | --- |
| Ordinary bound at depth two | Old score |
| Ordinary bound at depth three | New score |
| PV-marked bound at depth zero | Old score |
| PV-marked bound at depth one | New score |
| Exact score at depth zero | New score |

Those five cases give the same decisions in C and in the reference's
`tte_save`. When a slot changes boards, C clears the old move and
starts the new entry at evaluation-only depth (−6). The fixed-depth
comparison still has **32 of 48 exact results** through depth four.

## Lesson 103 — When do two halfmove clocks share a table entry?

Put White's king on e6, White's queen on b4, and Black's king on h8.
During the depth-four search the reference reaches the same board by
two routes. On that board the queen is on b1, the black king is on g8,
and White is to move. The first route takes two quiet plies. The second
takes four. At node 191 the reference finds the entry from clock 2,
including its saved move Qa1, while searching at clock 4.

The halfmove clock counts plies since the last pawn move or capture.
The reference uses the ordinary board key for clocks 0 through 13.
Starting at 14, it combines the board key with a number from
`make_key((clock - 14) // 8)`. Even `make_key(0)` is nonzero, so 14
starts a separate group.

| Halfmove clocks | Entry used for the same board |
| --- | --- |
| 0–13 | One shared entry |
| 14–21 | A second entry |
| 22–29 | A third entry, with a new group every eight plies thereafter |

Our C table already compares boards directly. `table_clock_group`
returns 0, 1, 2, and so on for these ranges. Two positions can share a
table entry when the groups match and the pieces, side to move, castling
rights, and relevant en passant square agree.

The actual clock still decides draws. For example, clocks 99 and 100
belong to one group. If Black has a legal reply at clock 100 below the
root, search returns the fifty-move draw before using a saved score
from clock 99. Reading a saved mate score also uses the current clock
to check how many reversible plies remain.

In the queen ending both engines now choose **Kf7** at depth four and
report **mate in two, 270 nodes**, with the line `e6f7 h8h7`. You can
finish that line on the board with **Qh4#**. The fixed-depth comparison
now has **33 of 48 exact results**, up from 32.

## Lesson 104 — What does standing pat put in the table?

At node 58 of a depth-three search from the starting position, White is
to move after **1.e4 a6**. In the reference, the raw evaluation is 353.
History correction adds 11, giving **364**. The search window is 155 to
195. White already reaches beta (195) by standing pat, so quiescence
returns 364 before playing a move.

This is the first visit to that position. The transposition table records
two scores with different jobs.

| Field | Stored value | How a later visit uses it |
| --- | --- | --- |
| Static evaluation | 353 | Apply the current history correction to this raw value. |
| Search score and bound | 364, lower bound | Raise the stand-pat score to 364 if the new estimate is lower. |
| Depth | −6 (evaluation only) | A depth-zero scout still has to consider its own stand-pat score and window. |
| Move | None | White reached beta before choosing a move. |

In C, evaluating a position used to create a table entry immediately.
By the time quiescence tested beta, that new entry looked like a hit.
Now evaluation only reads the table. On a miss, quiescence saves the
raw evaluation and the lower bound together when stand pat reaches beta.
On a hit, it returns the score and keeps the existing entry. Main search
still saves its raw evaluation before pruning.

The C test shows what happens when the window changes. White has a rook
on b1 that can take a black queen on g1. A stand-pat score of −383 meets
beta at −383. On a later visit the corrected evaluation falls to −400,
but the saved lower bound still settles the same question. When beta
rises one point to −382, White searches **Rxg1** and scores +500 with
the material evaluator.

At depth two in Kiwipete, both engines now report **+74 cp** and the
line `e2a6 b4c3 d2c3`. C visits **194 nodes** and the reference visits
**196**. The full comparison remains at **33 of 48 exact results**.

## Lesson 105 — How can an illegal capture change the order of two king moves?

Put White's king on e1, Black's pawn on d2, and Black's king on h8.
The pawn checks White. The generator lists the five king moves in square
order. With fresh histories the four quiet moves have equal scores.

| Step | King moves in order |
| --- | --- |
| Generate candidates | Kd1, Kf1, Kxd2, Ke2, Kf2 |
| Swap the highest-scoring move into the first slot | Kxd2, Kf1, Kd1, Ke2, Kf2 |

Kxd2 scores highest because it takes the checking pawn. The swap puts
Kd1 in the slot Kxd2 just left. When the picker looks for the next move,
Kf1 is now the first of the tied quiet moves.

Now add a black rook on d8. The same five candidates receive the same
scores, so the picker makes the same swap. The legality test then rejects
Kxd2 because the rook attacks d2. The search tries **Kf1, Kd1, Ke2,
Kf2**. Filtering out Kxd2 before ranking would have left Kd1 first.

In C, main search and quiescence both use `generate_ordered_evasions`
when the side to move is in check. It starts in the reference's generation
order. At each slot it selects the first remaining move with the highest
score, swaps it into place, and keeps it if the king is safe. Only the
replies that search actually plays contribute to the node count.

The fixed-depth suite now has **38 of 48 exact results**, up from 33.
The five new matches are the King's Gambit at depths one through three
and the queen-recapture position at depths one and two. In Kiwipete the
engines now play the same first 147 moves of the depth-two search.
C finishes at 194 nodes and the reference at 196.

## Lesson 106 — Which captures wait until after the quiet moves?

Put a white rook on d4 and a white king on a1. Black has a queen on g4,
pawns on b4 and d2, and a king on h8. The rook can take any of the three
pieces. With fresh history scores, the reference's main search handles
them in three steps.

| Step | Move order | Reason |
| --- | --- | --- |
| Generate captures | Rxd2, Rxb4, Rxg4 | The rook's destinations come out in square order. |
| Rank captures | Rxg4, Rxb4, Rxd2 | The queen capture scores 1110. Swapping it with Rxd2 leaves Rxb4 first among the two pawn captures, which each score 91. |
| Apply SEE | Rxg4, Rxd2, all quiet moves, Rxb4 | After Rxb4 the queen on g4 can take the rook along the fourth rank. |

The capture score combines the value of the piece on the destination
with capture history. The most valuable target often comes first. For
ties, the picker takes the first maximum in the remaining list. Even a
pinned piece can displace another candidate before the legality check.

The static exchange evaluation (SEE) asks a different question. Would
the exchange on the capture square score at least the **negative of the
capture score**? Here the threshold for Rxb4 is −91. Losing a rook for
a pawn exceeds that allowance, so the search keeps Rxb4 for later.
Deferred captures keep their relative order. A legal preferred move
from the table or the root can still go first.

Main search and quiescence now share `order_captures_first`. Main
search uses `defer_losing_captures` to place the captures that fail SEE
behind the quiet moves. Quiescence applies its own horizon pruning.

In the two-way pawn-capture example below, the C engine previously chose
cxb5. Both engines now choose **cxd5**, report **−131 cp**, and visit
**54 nodes** at depth two. This example is outside the regular comparison
suite, which still has **38 of 48 exact results**.

```text
position fen 7k/8/2p5/1p1p4/2P5/8/8/K7 w - - 0 1
go depth 2
```

## Lesson 107 — How far back does a quiet move look?

Suppose the search reaches **1.Nf3 Nf6 2.Nc3 Nc6 3.Ng1 Ng8**.
White can play a3 or h3. Both are quiet pawn moves. Neither earns a
bonus for escaping an attack. What would make the picker try h3 first?

Each move on the search path identifies a history row by the piece
that moved and its destination. Within that row, the picker looks up
the candidate's piece and destination. For h3 it reads the entry for
a white pawn going to h3. The following example uses deliberately
chosen entries so the arithmetic is easy to check.

| Earlier move | Plies back | Weight | Entry for a3 | Entry for h3 |
| --- | ---: | ---: | ---: | ---: |
| Black's Ng8 | 1 | 2 | 2 | 0 |
| White's Ng1 | 2 | 1 | 1 | 0 |
| White's Nc3 | 4 | 1 | 0 | 3 |
| White's Nf3 | 6 | 1 | 0 | 3 |

The general quiet-history entry is zero for both candidates here. For
a3, the two recent moves contribute **2 × 2 + 1 = 5**. For h3, the
two older moves contribute **3 + 3 = 6**. Each point counts for 128
move-ordering units, giving **640 for a3** and **768 for h3**. Set the
six-ply entry to zero and h3 falls to 384. Both engines then rank a3
first. These scores decide which move to search first. The search
itself still decides the chess score.

In C, `enter_search_child` records the row for the move just played.
At ply six the row at index six belongs to Black's Ng8, and the row at
index one belongs to White's Nf3. `ordinary_quiet_score` reads the
rows one, two, four, and six plies back. An unavailable row contributes
−1 before weighting, as it does in the reference. At the root, the four
missing rows therefore contribute the same −640 to every quiet move.

The focused search test reaches ply six directly and checks that h3 is
searched first with the entries above. The ordinary UCI comparison covers
depths one through four and still has **38 of 48 exact results**.

## Lesson 108 — Which earlier moves learn from a quiet reply?

Take the same line, **1.Nf3 Nf6 2.Nc3 Nc6 3.Ng1 Ng8**. Suppose White
tries a3 without raising alpha, then finds that h3 raises it. When this
node finishes, the engine records two observations in the row for Black's Ng8. A white
pawn going to h3 gets a reward. A white pawn going to a3 gets a penalty.
The next time the engine considers either reply after a black knight
goes to g8, it can use what it learned here.

The search also updates the rows for the other five moves on the path.
Here is one update starting with empty entries, using a bonus depth of
five. The reference gives h3 a bonus of 1295 and a3 a penalty of −1834.
Each row receives a fraction of those amounts. It takes 128 units to
store one point, and integer division rounds toward zero.

| Earlier move | Plies back | Share out of 1024 | Stored for h3 | Stored for a3 |
| --- | ---: | ---: | ---: | ---: |
| Black's Ng8 | 1 | 949 | 9 | −13 |
| White's Ng1 | 2 | 1003 | 9 | −14 |
| Black's Nc6 | 3 | 596 | 5 | −8 |
| White's Nc3 | 4 | 1001 | 9 | −14 |
| Black's Nf6 | 5 | 122 | 1 | −1 |
| White's Nf3 | 6 | 977 | 9 | −13 |

For example, the row for Black's Nc6 receives `1295 * 596 / 1024`,
or 753 units. Dividing by 128 gives the five points shown for h3.
Lesson 107's quiet picker reads four rows. A later search can use the
new five-point entry when White considers h3 immediately after Black
plays Nc6.

In C, `record_quiet_results` uses `update_earlier_replies` for both
the best quiet move and the quiet alternatives that were tried and
failed. If the side to move is in check, the loop stops after the two
most recent plies. If a ply was a null move, the loop skips that slot
and keeps the original distance for every older move. The focused C
tests check all twelve entries above, a missing last move, and a king
choosing between two quiet escapes.

## Lesson 109 — How much of the quiet move list gets sorted?

A cutoff ends the search of a position as soon as one move reaches beta.
The order of the moves can therefore change the node count. In ordinary
main search the reference spends less effort ordering quiet moves near
the horizon. Its sorting threshold is `-3000 * depth`, where depth is
the number of plies left to search at this node.

Take six white pawn pushes from the starting position. Give them these
ordering scores using the quiet history from Lesson 107.

| Generated move | a3 | b3 | c3 | d3 | e3 | f3 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Score | −4480 | −3456 | −5120 | −3840 | −640 | −640 |

At **depth one**, the first move, a3, starts the sorted part of the list
regardless of its score. Of the five remaining moves, only e3 and f3
reach the −3000 threshold. Each insertion leaves a slot in the array
where the qualifying move used to be.

| Step | Move order |
| --- | --- |
| Generated | a3 b3 c3 d3 e3 f3 |
| Insert e3 ahead of a3. Move b3 into e3's old slot. | e3 a3 c3 d3 b3 f3 |
| Insert f3 after the equally scored e3. Move c3 into f3's old slot. | e3 f3 a3 d3 b3 c3 |

At **depth two**, the threshold falls to −6000. Every move qualifies,
giving **e3 f3 b3 d3 a3 c3**. Both depths keep e3 ahead of f3.
The lower-scoring moves remain available to search at both depths.

In C, `order_quiet_moves` first puts the candidates in generation order.
The variable `sorted_end` marks the last slot in the sorted part.
King safety is checked after sorting because even a move that will be
rejected can displace another candidate. The focused test includes a
white king on e1 and a black rook attacking f1. A high history score for
castling moves h4 to the back of the list. Castling through f1 is then
rejected, and h4 keeps its new place.

## Lesson 110 — When are quiet moves scored?

Suppose White has a saved move, d4, and a killer move, c4, in the
starting position. The picker offers those two moves first. Searching
either branch can update White's history. What should happen if h3
earns a better score while the search is away from the root?

The reference reads quiet history when it needs the first ordinary
quiet move. We can see the timing by supplying a small history update
between calls to the picker. All entries start equal in this example.

| History update after d4 and c4 | First four moves offered |
| --- | --- |
| Leave the entries at zero | d4, c4, a3, b3 |
| Give h3 two main-history points | d4, c4, h3, a3 |

Those two points add 256 ordering units to h3. Now give g3 eight
points just after the third move has been picked. The fourth move in
each row stays the same. The picker has already sorted this batch.
The new score can matter the next time a search starts a quiet stage.

In C, `generate_main_moves` saves the quiet candidates and the depth
at which the picker started. When the move loop reaches its first
ordinary quiet, `begin_quiet_stage` applies Lesson 109's partial sort
using the history at that moment. It copies legal moves into the space
between the early moves and the deferred captures. Saved moves and
killers participate in the sort if they belong to the quiet stage, then
the copy skips any move already offered. An early cutoff can finish the
node before any quiet scoring is needed.

This changes a search result we first studied in Lesson 99. With White's
king on c6 and pawn on c7 against a black king on a7, promoting to a
queen leaves Black stalemated. Promoting to a rook leaves Black exactly
one move. Both engines now report **mate in two** at depth three with
`c7c8r` after **45 nodes**. At depth four both give the full line
`c7c8r a7a6 c8a8` after **57 nodes**. The fixed-depth comparison now
matches on best move, score, principal variation, and nodes in **40 of
48 cases**.

## Lesson 111 — When are captures scored?

White has a pawn on c4 and a queen on d1. Both can take Black's rook
on d5. Suppose the search has a saved move, **Qh5+**, to try first.
Should it score the two captures before playing the check or after
the checking line returns?

```text
position fen 7k/8/8/3r2p1/2P5/8/8/K2Q4 w - - 0 1
```

The reference waits. In our material-only search test, the checking
line begins **Qh5+ Kg7 cxd5**. White plays cxd5 at depth one, where
the capture-history formula gives it a change of −27. The history
entry identifies the moving piece, destination, and captured piece.
Back at the root, cxd5 still means a white pawn taking a rook on d5.
Qxd5 has its own entry because a different piece makes the capture.

| Capture | Score before Qh5+ | Score when the capture stage starts |
| --- | ---: | ---: |
| cxd5 | 558 | 556 |
| Qxd5 | 558 | 558 |

The rook is worth 1276 in the ordering formula. With empty history,
both moves score `7 * 1276 / 16`, and generation order puts cxd5
first. The update makes the pawn capture's score `(7 * 1276 - 27) / 16`.
We checked both orders with the reference picker. In the C test,
searching Qxd5 first after the check returns takes **78 nodes**.
Scoring the captures before the check took **81** and found the same
best move.

In `negamax`, `capture_start` is zero when there is no preferred move
and one when the first slot belongs to a saved move. At that index
the search ranks the captures and uses their current scores to decide
which exchanges to defer. Those decisions last for the rest of this
visit. A cutoff on the saved move skips the capture stage altogether.
The killer moves, countermove, and quiet-sort depth are remembered at
node entry, so the search can still use them after the child returns.

The ordinary UCI engine uses NNUE and chooses its own first move.
On this board at depth three, both engines report +1405 cp and the line
`d1d5 g5g4 d5d4 h8h7`. C visits 98 nodes and the reference visits 97.
The standard 12-position UCI comparison matches on best move, score,
principal variation, and node count in **40 of 48 cases**.

## Lesson 112 — When does the search rank replies to check?

A black rook on e8 checks White's king on e1. White's bishop on d2 can
block with **Be3**, and the king has three legal escapes. Suppose Be3 is
the saved move. The reference tries it immediately. Only if the search
needs a second reply does it score the evasions, using the history left
by the Be3 branch.

```text
position fen 4r2k/8/8/8/8/8/3B4/4K3 w - - 0 1
```

In the depth-four material test, all history entries start at zero except
Ke2, which gets two points. A history entry can come from another board.
Here the rook attacks e2, so Ke2 participates in the swaps from Lesson
105 and fails the king-safety test. Searching Be3 includes the reply
**...Rxe3+**, which makes White consider king moves again.

| When the root reads history | Kd1 | Kf1 | Kf2 | Legal replies after Be3 |
| --- | ---: | ---: | ---: | --- |
| Before searching Be3 | 0 | 0 | 0 | Kd1, Kf1, Kf2 |
| After the Be3 branch returns | −2 | 0 | −2 | Kf1, Kd1, Kf2 |

The reference picker gives these orders with the indicated entries.
In the C test, reading history early chose **Kd1** in **31 nodes**.
Reading it after Be3 chooses **Kf1** in **29 nodes**, with the same
material search score of −200. If Be3 itself reaches beta, the search
can finish without ranking the other replies.

Main search and quiescence now share this sequence. With no saved reply
they rank the evasions at slot zero. With a saved reply they do it at
slot one. The saved move still participates in ranking because its swap
can change the order of tied moves. The C picker then puts it back in
the slot already searched, and the loop continues with the next reply.

With NNUE and the ordinary UCI settings, both engines choose **Kf2** on
this board at depth four and report **+9 cp** with the same five-move
line. C visits 130 nodes and the reference visits 114. The standard
fixed-depth suite has **40 of 48 exact matches**.

## Lesson 113 — When can a checked side skip searching its escape?

Put White's king on h1, a black rook on h2, and Black's king on h8.
White can answer the check with **Kxh2**. Suppose a scout is searching
four plies deep with beta at 100. It only needs to know whether White
can reach 100. How much confidence should it place in a shallower
table entry for Kxh2?

MiniFish uses a margin of **401 internal score units** for this decision.
Here the threshold is 501. The table below changes one entry at a time
on the same board, with a lower bound saved for Kxh2.

| Saved depth | Saved score | What the depth-four scout does |
| ---: | ---: | --- |
| 0 | 500 | Searches an escape. |
| 0 | 501 | Returns 501 without playing a move. |
| 0 | 650 | Returns 501 without playing a move. |
| −1 | 650 | Searches an escape. The entry is five plies shallower. |
| 5 | 650 | The ordinary table cutoff returns 650 first. |

The depth-zero entry can come from quiescence. Its depth must be at
least `depth - 4`, and its bound must be lower or exact. The saved move
must capture or promote. Even a pawn promoting to a knight on an empty
square can qualify if it blocks the check. Both beta and the decoded
table score must lie between −10000 and +10000, inclusive.

In `negamax`, the ordinary table cutoff gets the first chance. The new
rule runs in positive-depth main search, after a checked node has
inherited its static evaluation and before it picks an evasion. It
returns `beta + 401` with an empty principal variation. A PV node
continues searching for the line it needs to report.

There is a UCI example with no hand-set table entries.

```text
position fen 7k/8/4K3/8/6Q1/8/8/8 w - - 0 1
go depth 3
```

In a fresh search, two queen checks leave Black with beta at −2154.
The saved king captures on g7 and g8 have lower or exact bounds above
−1753. Each scout returns −1753 before playing the capture. The C engine
previously visited 190 nodes. Both engines now report **Qg1, +1067 cp,
188 nodes**. This endgame is outside the standard 12-position suite,
which still has **40 of 48 exact matches**.

## Lesson 114 — Which branches share a killer move?

After **1.e4 e5 2.a3**, suppose Black tries **...h6** and it reaches
beta. The search remembers h7h6 in its first killer slot at ply three.
An older quiet reply, **...g6**, sits in the second slot. Can another
branch try h6 first?

| Where the search goes next | What happens to Black's ply-three slots |
| --- | --- |
| Back to the position after 1.e4, then down a different line, 1...c5 2.a3 | Both moves are still available. The focused test tries h6 first. |
| Back to the root, then into a new main-search visit after 1.d4 | The visit at ply one clears both slots at ply three. |

The reference stores one pair per ply. On entering the main search at
ply `p`, it clears the pair at `p + 2`, before checking for a table
cutoff. The grandchildren of that visit can then teach each other quiet
replies. Entering a child at `p + 1` clears the slots at `p + 3`, so
the pair at `p + 2` survives the switch between children.

In C, `negamax` resets the two moves alongside the grandchild cutoff
count. It checks that the killer row exists near the recursion limit.
The test also visits the position after 1.d4 with an exact table entry.
At depth zero, quiescence returns with h6 and g6 still in the slots.
At depth one, main search empties both slots. Each visit plays zero
moves. The reference gives the same result.

The standard fixed-depth suite remains at **40 of 48 exact matches**.
The change can still affect a UCI search. After **1.e4 c5 2.Nf3 d6
3.d4 cxd4**, the depth-four C search still chooses **Bb5+**, but now
visits **506 nodes**, up from 420. The reference chooses **Na3** in
**410 nodes** on that position.

## Lesson 115 — When can the search see a repetition coming?

Put White's king on a1, knight on b1, and rook on e1, with Black's king
on h8. Start a search here and follow **1.Na3 Kg8 2.Nb1 Kh8**. White
can now play Na3 again. The search has already seen the resulting board
after 1.Na3. One ply earlier, Black's ...Kh8 would have returned to the
root, which had occurred only once and was therefore ineligible.

The reference finds this pattern using position keys and a table of
reversible moves. In C, `has_upcoming_repetition` looks back 3, 5, 7,
and more plies through eligible positions. The distance is odd because
the next move will change whose turn it is. For each earlier board,
`cycle_piece` looks for one non-pawn piece on a different square, with
matching castling and en passant rights and a clear path back. It checks
move geometry and skips king-safety testing. If the earlier board is at
or before the root, the piece must belong to the side to move. Strictly
below the root, the reference accepts either color.

Below the root, a cycle can raise a negative alpha. With eight nodes
visited, the draw estimate is −1. With nine, it is +1. In the test
window from −2 to −1, either score reaches beta, so the search can
return before playing another move. A wider window leaves White free
to search for a win with the extra rook and knight.

To see the effect through UCI, supply the four moves as game history,
then start a fresh depth-four search.

```text
position fen 7k/8/8/8/8/8/8/KN2R3 w - - 0 1 moves b1a3 h8g8 a3b1 g8h8
go depth 4
```

Both engines choose **Kb2** at **+572 cp**, with the line **Kb2 Kh7 Nc3**.
The previous lesson visited **220 nodes**. This lesson and the reference
visit **213**. The standard comparison still matches **40 of 48** results
across depths one through four.

## Lesson 116 — What score does a completed repetition return?

Start with White's king on a1 and knight on b1, and Black's king on h8
and rook on e8. Follow **1.Na3 Kg8 2.Nb1 Kh8 3.Na3** inside the search.
Black now sees exactly the position after **1.Na3**, with Black to move
both times. The branch ends here. What score should the search hand back
to White?

The reference gives the following scores from **Black's** point of view.
The focused C test visits this same board with a wide search window.

| Nodes already visited | Main search, one ply left | Quiescence, at or past the horizon |
| ---: | ---: | ---: |
| 8 | −1 | 0 |
| 9 | +1 | 0 |

These are internal score units. All three values print as `score cp 0`.
Returning the score plays no move, so the node counter stays at eight
or nine. White negates the returned score when comparing its moves.
An internal difference of one can therefore change which move wins a tie
in the printed scores.

To see a completed repetition in UCI, give both players a knight and
supply the preceding moves.

```text
position fen 7k/8/8/8/8/8/8/KN5n w - - 0 1 moves b1a3 h8g8 a3b1 g8h8 b1a3 h8g8 a3b1
go depth 3
```

Black chooses **...Kh8**. The starting position has now occurred three
times. Both engines report **0 cp in 50 nodes**, with just **g8h8** in
the principal variation. The previous lesson used 51 nodes.

The fifty-move rule uses this same return. For a visible example, put
White's king on a1 and queen on d1, Black's king on h8, and set the
halfmove clock to 99. Every legal move reaches 100. At depths one and
two, both engines choose **Qb1**. At depth three, both choose **Qc1**,
reporting **0 cp in 69 nodes**. The previous lesson still chose Qb1.

## Lesson 117 — What happens on the last search ply?

`go depth 4` sets the depth of the main search. Quiescence can still
follow a capture or answer a check beyond that depth. Both engines now
allow a line to reach **128 plies** from the root. At that limit the
search returns a score and adds no move to the principal variation.

Put Black's king on h8 and pawn on c7, White's king on f6 and rook
on h1. Black is in check. The only escape is **...Kg8**. Starting
quiescence one ply further from the root changes whether Black can play it.

| Starting ply | What the search does | Internal score for Black | Moves played |
| ---: | --- | ---: | ---: |
| 127 | Plays ...Kg8, then evaluates the child with NNUE | −893 | 1 |
| 128 | Stops with Black still in check | 0 | 0 |

Main search uses the same stopping point. With the king in check it
returns the draw score from Lesson 116, **−1** at an even node count
and **+1** at an odd count. This return happens before generating
escapes. Even a checkmated board gets that fallback at ply 128. The
same mate at ply 127 can still be recognized and scored.

With the king out of check, both searches return the static evaluation.
For example, put White's king on a1 and queen on d1, Black's king on h8,
and set the halfmove clock to 100 with White to move. At ply 127
quiescence recognizes a fifty-move draw and returns zero. At ply 128
the stopping rule calls the evaluator, which gives **+1144** internal
units with zero optimism. Both engines give these results when tested
directly at the boundary.

## Lesson 118 — Can mate distance answer a scout without playing a move?

At ply five the lowest possible score is **−31995**. That is what the
side to move scores if it is already checkmated. The highest possible
score is **31994**, for delivering mate on the next move. Both numbers
use the distance from the root. The main search tests these bounds below
the root while it still has at least one ply to search.

A principal-variation (PV) search can start with a wide window. It keeps
the part that overlaps the possible scores. A scout asks a narrower
question, “Can this move score above alpha?” Its beta is exactly
`alpha + 1`. If alpha is below −31995, even the worst possible score
answers yes. If alpha is at least 31994, even the best possible score
answers no. Inside those limits the scout still has work to do.

Take the position from Lesson 117, where Black's only escape is **...Kg8**.
Start the main search at ply five with one ply remaining. These are the
scout results with NNUE and an empty search table in both engines.

| Alpha | Beta | Returned score | Nodes added |
| ---: | ---: | ---: | ---: |
| −31996 | −31995 | −31995 | 0 |
| −31995 | −31994 | −893 | 3 |
| 31993 | 31994 | −893 | 1 |
| 31994 | 31995 | 31994 | 0 |
| 31996 | 31997 | 31996 | 0 |

The last row shows why the returned number needs context. Black cannot
score above 31994, so the caller can safely use 31996 as an upper bound.
No move was played and the principal variation is empty.

This ordering also matters on a checkmated board. Put Black's king on
a8, White's queen on b7 and White's king on c6. With Black to move at
ply five, an open PV window returns the mate score **−31995**. A scout
with alpha **31994** can return **31994** before reporting mate. Both
answers settle the question their caller asked.

## Lesson 119 — What does the table remember about checkmate?

Keep the position from Lesson 118. Black's king is on a8, White's queen
is on b7 and White's king is on c6. Black is to move and has no escape.
Suppose the search reaches this board five plies from the root. It
returns **−31995**. If the same board turns up nine plies from the root,
the score should be **−31991**. What number can both visits share?

The transposition table measures the distance from the **saved board**.
On this board Black is already mated, so that distance is zero and the
stored score is **−32000**. Reading the entry adds the current ply back.
The focused test starts with an empty table and a halfmove clock of zero.

| Visit to the same board | Returned score | Table after the visit |
| --- | ---: | --- |
| Quiescence at ply 5 | −31995 | Empty. Quiescence returns as soon as it establishes mate. |
| Main search at ply 5, depth 3, full window | −31995 | Stores −32000 at depth 3 as an upper bound. |
| Scout at ply 9, depth 2, window −1 to 0 | −31991 | Reuses the depth-3 entry. |
| Scout at ply 9, depth 4, window −1 to 0 | −31991 | Establishes mate again and records depth 4. |

Every row adds **zero nodes** because Black plays no move. The stored
depth lets us see which scout reused the result. The depth-3 entry also
carries the principal-variation flag from the full-window visit. Its
bound is upper because no move raised alpha. Its move and static
evaluation fields are empty.

A quiescence scout can also read a bound that main search saved. Once
the search passes the draw and mate-distance checks, it probes the table.
If the scout still needs to establish mate, quiescence returns the score
directly. Main search passes it through the usual table-saving code.

## Lesson 120 — How does a board get its position key?

Try the teaching command `key` before and after both knights go out and
come home.

```text
position startpos
key
info string key 8f8f01d4562f59fb
position startpos moves g1f3 g8f6 f3g1 f6g8
key
info string key 8f8f01d4562f59fb
```

Four moves have passed, but the pieces, player to move, castling rights
and en passant possibilities are the same. Those are the ingredients
of the **Zobrist position key**. The halfmove and fullmove counters
contribute nothing to this number. The reference applies its halfmove
clock adjustment separately when it looks in the search table.

`init_position_keys` starts a 64-bit number generator with the reference
seed, 1070372. It fills 64 squares for each of the twelve colored pieces,
starting with a white pawn on a1. Then it draws eight en passant file
keys, sixteen castling keys, a Black-to-move key and a key for the empty
pawn structure. That last value starts the pawn correction index only.

`position_key` scans the board and combines its ingredients with the C
XOR operator, `^`. XORing a number twice cancels it. For example, after
**1.e4**, removing the white pawn on e2, adding it on e4 and switching
the player produces **b46022469e3dd31b**. Black has no pawn attacking e3,
so the en passant file contributes nothing. If a pawn attacks the target,
the key includes the target's file even when that pawn is pinned. Castling contributes
one number for the whole combination of rights, including the combination
with all four rights gone.

The C code recomputes the key from the current board whenever you ask for
it. The reference updates its key as it makes each move. This gives us two
ways to check captures, castling, en passant and promotions against one
another. Choosing a transposition-table slot comes in the next lesson.

## Lesson 121 — Where does the search look for a saved position?

In the starting position, the board key is `8f8f01d4562f59fb`. When
search wants a saved move or score, it goes straight to group **4454**
and looks for the tag **59fb**. It examines at most three entries.
Both the main search and quiescence use this lookup.

The comparison suite gives the reference a 1 MiB hash table. Its 64-bit
Python layout budgets 56 bytes for the header and 44 for each entry.
That leaves room for **7,943 groups** of three. The C table has the same
number of groups. Each entry is an ordinary struct with named fields.

Two parts of the lookup are worth following in the code.

1. `search_table_key` starts with the board key from Lesson 120. Clocks
   0 through 13 use it directly. At clock 14, the search mixes in the
   reference's number for the first eight-ply clock group. The starting
   board then goes to group 4826. It stays there through clock 21 and
   moves to group 7069 at clock 22. This lets a search near the fifty-move
   draw have its own saved result.
2. `table_group_index` scales the unsigned 64-bit key into the range
   0 through 7942. On paper, multiply the key by 7943 and discard the
   low 64 bits. In C, we multiply each 32-bit half separately and carry
   the upper half of the low product into the high product. The low 16
   bits of the original search key supply the tag. Two keys with both
   the same group and the same tag share an entry, just as in the reference.

The collision test starts with White's king on a1 and rook on b1,
Black's queen on g1 and king on h8. It saves **Rxg1** in group 6669.
Adding pawns gives us three other boards with different tags in that
same group. The first two fit alongside the saved capture. Saving the
third reuses its slot and clears the old move. All the while, the
starting position's score is still available in group 4454.

One change shows up in Kiwipete at depth three. Both engines now report
+74 cp and the line `e2a6 b4c3 d2c3 h3g2 f3g2`. The C search visits
314 nodes and the reference visits 289. This case still counts as a
difference in the fixed-depth suite.

For this lesson a full group replaces its entries in turn. The next
lesson covers how the reference chooses an entry using depth and age.

## Lesson 122 — Which result gives up its slot?

Suppose three positions share a group. Their saved depths are ten, four,
and three plies. The depth-ten result came from the previous search.
The depth-four result was found again in this search, and the depth-three
result was just saved. A fourth position needs a slot. Which one goes?

| Saved depth | Searches since the last save or hit | Depth minus eight times age |
| ---: | ---: | ---: |
| 10 | 1 | 2 |
| 4 | 0 | 4 |
| 3 | 0 | 3 |

The depth-ten entry gives up its slot. Its replacement value is **2**,
the lowest of the three. Looking up the depth-four entry brought its age
back to zero even though its saved score stayed the same. If all three
entries are current, the shallowest one goes. A tie goes to the first
slot with the lowest value. Empty slots are always used first.

The reference packs its generation, bound and PV flag into one byte.
Advancing one search adds eight to that byte, leaving room for 32
generations. Our C code keeps the generation in its own integer,
counts from 0 through 31, and subtracts eight plies for each generation
of age. A result saved at 31 and queried at 0 is one search old.
After a full 32 searches the counter repeats. The collision test uses
the four boards from Lesson 121 to exercise the wrap and the tie.

Each accepted `go` starts one generation. Its iterative-deepening
passes and aspiration retries share it. A `position` command leaves
the table available, so another search can use results it finds again.
`ucinewgame` clears the entries.

You can see this with `position fen 7k/8/4K3/8/6Q1/8/8/8 w - - 0 1`.
In the C engine, `go depth 3` finds **Qg1**. Follow it with `go depth 1`
and the engine finds **Qg1** in 34 nodes. The reference also chooses
**Qg1** on that second search and visits 29 nodes. In the C engine,
send `ucinewgame` and repeat `go depth 1` on the same board. The
empty-table search chooses **Qd4** in 62 nodes.

## Lesson 123 — Where does a parent save after its child returns?

Set up `position fen 4k3/8/8/8/8/8/8/Q2qK3 w - - 0 1`. Black's
queen on d1 checks the white king on e1. White can answer **Qxd1**
from a1. The board before the capture and the board after it have
different keys, but both use group **5501** in the 1 MiB reference table.

Here is what happens on the first visit in the reference's depth-one
search. Slot numbers start at zero.

| Step | Board | What happens in slot 16503 |
| --- | --- | --- |
| 1 | White in check | White finds the first slot empty and remembers its address. |
| 2 | Black after Qxd1 | Black also finds that slot empty. |
| 3 | Black finishes | Black writes its result with tag `1649`. |
| 4 | White finishes | White writes its result at the remembered address with tag `5f90`. |

At step 1, choosing a slot leaves it available to the child. At step 4,
a fresh lookup for White would choose the empty slot next door. That
would leave Black's result available on the next visit. Remembering the
original slot reproduces which result survives.

In C, `probe_search_table` gives each visit a `TableProbe`. Its `saved`
field holds a copy of the entry found on a hit, so a child can overwrite
the table while the parent still has its original move, score and depth.
Its `slot` field points to the place where the parent will write.
`save_search_result` checks the tag and depth **currently in that slot**.
A different tag discards the displaced board's move. With a matching
tag, a deeper bound saved during recursion can survive the parent's
shallower result.

The C test plays Qxd1 through both the main search and quiescence and
checks which board occupies the slot afterward. The Lesson 122 and 123
engines both report four nodes at depth one on this board. Inspecting the slot
exposes a difference the final UCI report alone cannot show.

## Lesson 124 — Which captures qualify for a ProbCut trial?

White can take the rook on d5 with either the c4 pawn or the d1 rook.
Try the new teaching command on this board. Its argument is the minimum
gain required by static exchange evaluation (SEE), in the reference
engine's internal units.

```text
position fen 3q3k/8/8/3r4/2P5/8/8/K2R4 w - - 0 1
probcut 1276
info string probcut c4d5 d1d5
probcut 1276 d1d5
info string probcut d1d5 c4d5
probcut 1277
info string probcut
```

Both captures pass at exactly 1276, the rook's exchange value. Raising
the threshold by one removes both. The optional second argument supplies
a legal move as if it came from the transposition table. In the second
query, that puts the rook capture first. The command uses zero capture
history so the example is repeatable.

ProbCut asks whether a promising capture can beat beta by a margin.
The reference subtracts the current corrected static evaluation from
that higher target to get the SEE threshold. For example, a target of
300 and an evaluation of 220 ask for an exchange gain of at least 80.
Passing SEE earns the move a trial search.

The picker works in two stages. First, a legal table move goes first
if it takes an enemy piece and passes SEE. Then the engine orders the
capture-stage moves by victim value and capture history, skips the table
move, and keeps the legal moves that pass the same threshold. Ordering
happens before filtering because the swaps can change the order of ties.

Promotions show why the two stages have different jobs. With a white
pawn on a7 and a black rook on b8, the generated list can contain both
`a7b8q` and `a7a8q` at threshold zero. A saved `a7b8n` takes the rook
and goes first. A saved `a7a8q` takes nothing, so it misses the first
stage and the second stage skips it as the table move. Promotions and
en passant pass the reference's SEE test at thresholds of zero or lower.

`tests/compare_probcut.py` compares the ordered lists directly with the
reference picker. This lesson exposes selection through `probcut`. The
next lesson connects those candidates to the trial searches inside `go`.

## Lesson 125 — Can a promising capture end a search early?

Try a position where Black is one step from promoting.

```text
position fen 7k/8/8/8/8/8/3p4/4K3 w - - 0 1
go depth 5
```

White chooses **Kxd2**. During the fifth iteration White also tries
**Kf2** and **Kf1**, leaving the pawn on the board each time. Both replies
give Black the chance to play **d1=Q**. Here is what the C engine and
the reference recorded, using their internal score units.

| White tries | Black tries | ProbCut target | Verified score for Black | Nodes so far |
| --- | --- | ---: | ---: | ---: |
| Kf2 | d1=Q | 103 | 1468 | 189 |
| Kf1 | d1=Q | 103 | 1582 | 193 |

Black is answering a scout search with four plies left. A score reaching
beta would already let White reject that king move. ProbCut asks a harder
question first. Its target is beta plus 170, with 53 deducted if the
moving side is improving and 30 deducted if the opponent is worsening.
It runs outside check, in a non-PV search with at least four plies left
and beta inside the ordinary score range. A saved score below the target
suppresses the trial if its depth is at least the current depth minus three.

For each candidate from Lesson 124, play the move once. Search the child
with a one-point window at the target. First use quiescence. If the score
reaches the target, search the same child again at the original depth
minus four. At depth four this second call reaches quiescence again and
can use what the first call saved. At depth five the opponent gets a
full ply to challenge the result. Each reply actually played adds a node.

If both searches pass, save the move and its verified score as a lower
bound at the original depth minus three. Return the verified score minus
the margin to the caller. For example, in the material test, **Rxg1**
scores 500 against a target of 500. With beta at 330, the table stores
500 and the caller receives 330. If every trial falls short, the ordinary
move loop continues.

The UCI limit is now five so a scout below the root can reach this code.
On the pawn position above, both engines finish with **+8 cp**, the line
`e1d2 h8g7 d2c3 g7f6`, and **355 nodes**.

## Lesson 126 — How much material can a checking move give up?

Try the queen and rook position from the exchange lessons.

```text
position fen 7k/8/4p3/3r4/8/8/8/K2Q4 w - - 0 1
go depth 3
```

White tries **Qf1**. Black has already searched **…e5** when the move
picker offers **…Rd1+**. The check is legal, but the queen on f1 can take
the rook on d1. With one ply left at this node, both engines skip the
check. Their node counters stay at 90. Both finish the iteration at
**113 nodes**, with **+217 cp** and the line `d1f1 d5a5 a1b2`.

In the ordinary move loop, captures, promotions, and moves that give check
use the same static exchange test. Look at the board before the move and
ask whether the exchange on its destination can reach `-214 * depth` in
the reference's internal material units. One ply allows a loss of 214
units. Two plies allow 428, giving the engine more room to explore a
sacrifice. The reference's exchange test treats en passant, promotions,
and castling as passing any nonpositive threshold.

Three conditions enable this shortcut. The search is below the root, the
moving side still has a knight, bishop, rook, or queen, and an earlier
move has scored above the tablebase-loss bound. That last condition keeps
the first legal reply available even if it loses material. A move that
fails the test is skipped before the search counts its child.

In Kiwipete, after **Bxa6**, both engines reject **…Nbxd5**, **…Nxe4**,
and **…Nfxd5** at node 149. The previous C engine searched all three.
The depth-two total drops from 199 to the reference's **196 nodes**, with
the same line `e2a6 b4c3 d2c3`.

## Lesson 127 — When can the search skip a capture before testing the exchange?

Search Kiwipete one ply deeper than in Lesson 126.

```text
ucinewgame
position fen r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1
go depth 4
```

At node 318, White is considering **gxh3**. This scout is asking whether
White can beat alpha, currently 155. The static evaluation is −420, and
the black pawn on h3 is worth 208 in the engine's internal units. How
much room should the search allow for the capture to do better?

```text
estimate = static evaluation + victim value + 424
         + 138 * estimated depth + capture history / 7
```

The estimated depth comes from the same base reduction used for late
moves. Subtract its whole plies from the child depth, with a minimum
result of zero. Here the estimated depth is zero. The history entry for
this pawn capture is −1057, contributing −151. That gives
**−420 + 208 + 424 − 151 = 61**. Since 61 is below 155, both engines
skip the move before testing the exchange or counting a child. Equality
keeps the move for the exchange test. The estimate only decides whether
to search this candidate. The score returned still comes from moves
actually searched.

This shortcut applies below the root in a scout search, once the moving
side has non-pawn material and an earlier move has scored above the
tablebase-loss bound. The estimated depth must be below seven, the mover
must be out of check, and the capture must land on an occupied square
without giving check. That last pair of conditions lets en passant and
checking captures pass through to the exchange test.

The depth-four result is **Bxa6**, **+74 cp**, and
`e2a6 b4c3 d2c3 h3g2 f3g2`. The node count drops from 407 to **395**.
Both engines play the same 395 moves in the same order, including the
earlier iterations.

## Lesson 128 — Can a quiet move raise alpha?

```text
ucinewgame
position fen 8/2Q5/8/8/8/5K2/8/7k b - - 0 1
go depth 4
```

After **…Kg1**, White finds **Qg3+**, leading to mate. The search can
still consider other queen moves. At node 45, with the mating score
already setting alpha to 31996, White considers **Qc2**. Its destination
is empty and it gives no check. How much could this move improve the
position?

Start with the estimated child depth from Lesson 127. The engine first
looks up how this move fared as a reply to the moves one, two, and four
plies back. When the estimated depth is below four, a sufficiently poor
reply history can already discard the move. For a surviving quiet move,
add the main history entry for its starting and destination squares.
Each of the four entries carries a weight of 128.

```text
adjusted depth = estimated child depth + weighted history / 16384
estimate = static evaluation + margin + 125 * adjusted depth + weighted history / 64
```

The margin starts at 237 and falls to 147 once an earlier move at this
node has raised alpha. History affects both the score allowance and the
depth allowance. Integer division rounds toward zero, and the adjusted
depth can be negative. For **Qc2** the static evaluation is 2081, the
adjusted depth is zero, and the weighted history is −256. The estimate
is **2081 + 147 − 4 = 2224**, well below 31996.

This test skips a move when its estimate is **at or below alpha** and
its adjusted depth is below eleven. It applies below the root, after
an earlier move has scored above the tablebase-loss bound, with non-pawn
material on the moving side. The mover must start out of check and the
move must give no check. Both scout and principal-variation searches
use this test.

Both engines skip **Qc2** at node 45. In the fourth iteration they skip
**Qc2**, **Qc3**, **Qc4**, and **Qf4** at node 51. They report mate in
two against Black with the line `h1g1 c7g3 g1h1 g3g2`. The previous
C engine visited 56 nodes. Both engines now visit **51**.

## Lesson 129 — Can a quiet move afford to lose material on its new square?

```text
ucinewgame
position fen r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1
go depth 5
```

In Kiwipete, follow **Bxa6 bxc3**. At node 412 White considers moving
the other bishop from d2 to h6. The square is empty, so **Bh6** gains
nothing on arrival. Black can play **…Bxh6** with the bishop on g7.
Lesson 128's estimate let **Bh6** through. Now the search asks whether
White can afford the exchange on h6.

A quiet move that gives no check uses the depth already adjusted by move
history. Set a negative depth to zero, then multiply its square by −25
to get the minimum acceptable exchange score. The scores are in the
reference's internal material units.

| Adjusted depth | Minimum exchange score |
| ---: | ---: |
| 0 | 0 |
| 1 | −25 |
| 2 | −100 |
| 3 | −225 |

At depth zero, breaking even is enough. **Bh6** loses material, so both
engines skip it before counting a child. The same rule can allow a
sacrifice deeper in the tree. For example, the focused search test uses
a pawn push that loses 208 units. At an adjusted depth of two the pawn
stays put. At three the search tries the push.

The first legal move still gets searched. Below the root, once the moving
side has non-pawn material and an earlier move has scored above the
tablebase-loss bound, subsequent moves face the exchange test. Captures,
promotions, and checks keep the threshold from Lesson 126. All use the
same exchange calculation on the board before the move.

Both engines finish Kiwipete at **565 nodes**, with **+74 cp** and the line
`e2a6 b4c3 d2c3 h3g2 f3g2`. Their played moves agree in order across
all five iterations. The starting position also matches move for move,
finishing at **600 nodes** with `e2e4 d7d5 e4d5`.

To repeat the comparison for fresh searches of all 12 standard positions
at all five depths, run the following command from the project root.
All 60 results match on best move, score, principal variation, and nodes.

```powershell
.\.venv\Scripts\python.exe -B tests\compare_fixed_depth.py build\learning-chess.exe --max-depth 5 --strict
```

## Lesson 130 — What does the sixth iteration search?

```text
ucinewgame
position startpos
go depth 6
```

At depth five, White chooses **e4** and the node count reaches 600.
The sixth iteration reuses the table entries and move histories from the
first five. Both engines again choose **e4**, this time with **+83 cp**
and the line `e2e4 d7d5 e4d5 e7e5 d5e6 c8e6`. They play the same
841 moves in the same order across the six iterations.

One branch shows what the extra depth buys. After **1.e4 f5**, White
tries **2.exf5** in a ProbCut search with five plies remaining. The
target is 259 in internal score units. Quiescence returns 464 at node
766, enough to justify verification. ProbCut verifies at the remaining
depth minus four. Here that leaves one full ply for Black, who plays
**2…d5**. White's verified score is 482 at node 767, so the cutoff holds.
With four plies remaining, the same calculation would send verification
straight to quiescence. The C engine already had both paths from Lesson 125.

The requested root depth and the remaining depth at an interior node are
different quantities. Across these twelve sixth iterations, the greatest
remaining depth observed below the reference root was five. Singular
verification requires at least six there, plus a qualifying move from
the transposition table. The deep-check extension requires more than
eight plies remaining. Neither extension ran in these searches.

| Position | Depth-six best move | Score for side to move | Nodes in each engine |
| --- | --- | ---: | ---: |
| Starting position | `e2e4` | +83 cp | 841 |
| King's knight opening | `b8c6` | −65 cp | 1673 |
| King's Gambit | `e5f4` | +108 cp | 1317 |
| Knight repetition | `e2e4` | +83 cp | 841 |
| Castling rights (Kiwipete) | `e2a6` | +74 cp | 763 |
| Queen recapture | `d1e1` | +249 cp | 2169 |
| En passant | `e5d6` | +752 cp | 198 |
| Promotion | `c7c8r` | Mate in 2 | 81 |
| Check evasion | `b5e8` | −9 cp | 296 |
| Queen mate in two | `e6f7` | Mate in 2 | 349 |
| Pawn ending | `a1a2` | −299 cp | 645 |
| Fifty-move boundary | `a1a2` | 0 cp | 6 |

Run the comparison below for the best move, score, full principal
variation, and node count. Each position and depth starts a fresh
single-worker search. All **72 of 72** results match.

```powershell
.\.venv\Scripts\python.exe -B tests\compare_fixed_depth.py build\learning-chess.exe --max-depth 6 --strict
```

## Lesson 131 — What if the saved move were unavailable?

Black has just one legal reply in this position. The rook on h1 checks
the king on h8, and the white king covers g7. Black must play **Kg8**.

```text
position fen 7k/2p5/5K2/8/8/8/8/7R b - - 0 1
moves
```

Suppose the search table recommends **Kg8**. A singular extension asks
whether that move deserves extra depth because every alternative falls
short. This lesson builds the smaller search needed to answer that
question. At the current ply, skip one specified legal move and search
the others against a one-point window.

In the focused test the window is [40, 41]. With **Kg8** excluded, the
move loop finds no alternative. Both the reference and the C engine
return **40** and count **zero child nodes**. Here 40 is the lower edge
of the window. It tells the caller that no alternative reached 41.
Clear the exclusion and the ordinary search plays **Kg8**, counting
one node. The board has been the same throughout.

The move picker still orders moves normally. The search skips the
excluded move before assigning a move number, so the first alternative
gets move number one. ProbCut also skips it when looking for a capture,
and the restricted search disables null-move pruning. Descendants reached
by playing an alternative search normally.

The transposition table must distinguish the two questions. For this
visit, the engine combines the ordinary position key with a key made
from the excluded move. The reference's move number includes the kind of
promotion, so excluding **a8=Q** leaves **a8=R** available. In the
material test, the ordinary table entry holds 900 for the queen. The
restricted scout with window [399, 400] finds the rook promotion worth
500. The ordinary entry still holds 900 afterward. The restricted visit
skips the usual table-bound cutoff and final table save, while its
children can read and write their ordinary entries.

The focused search tests call this building block directly. Choosing
when to run it and whether its result earns an extra ply is the next
step. The standard single-worker UCI suite still matches all **72 of 72**
searches through depth six.

## Lesson 132 — When does a saved move earn one more ply?

Take this rook ending with White to move. The halfmove clock is 98, so
two quiet moves can reach the fifty-move draw.

```text
position fen 7k/7r/8/8/8/8/R7/K7 w - - 98 1
```

Suppose a transposition table entry recommends **Kb1**. It records a
lower bound for White. At six plies remaining, how much worse would
every other move have to be for the engine to spend another ply on Kb1?

The main search now asks that question when it reaches a qualifying
table move. It runs the search from Lesson 131 on the **same board, at
the same ply**, with the saved move excluded. For a principal-variation
node, the target is the saved score minus three times the remaining depth.
The alternatives get a one-point window ending at that target and a
search depth of `(depth - 1) / 2`. At depth six they get two plies.

The focused test starts this position one ply below the root of a
seven-ply iteration, with six plies left. It uses the material evaluator
and supplies the same saved moves to both engines. Only the score stored
for Kb1 changes. The scores in the table are internal search units.

| Saved score | Target | Alternatives return | Depth given to the child after Kb1 | Total nodes |
| ---: | ---: | ---: | ---: | ---: |
| 18 | 0 | 0 | 5 | 32 |
| 19 | 1 | 0 | 6 | 42 |

At target zero an alternative reaches the target, so Kb1 gets its usual
five plies in the child. At target one the alternatives fall short, so
the child gets six. The reference and the C engine agree on both node
counts. The extra ply belongs to Kb1 alone.

Several conditions govern this test. The saved move must be legal and
its entry must give a lower or exact bound, searched to at least the
current depth minus three. The absolute saved score must be below 10000.
The minimum remaining depth is six, rising to eight when both the node
and the entry are marked as principal variation. A scout at a node
marked as principal variation gives the alternatives a wider margin of
four score units per remaining ply. The search starts verification below
the root and before twice the requested iteration depth. It can never
start another verification at the ply where a move is already excluded.

The controlled test enters the main move loop directly. Ordinary UCI
searches accept depths one through six, and all **72 of 72** standard
results match. Later lessons will cover the reference's larger extensions
for much weaker alternatives and its responses when an alternative
reaches the target.

## Lesson 133 — When does a move earn two or three extra plies?

Start with the King's Gambit, **1.e4 e5 2.f4**. During its depth-seven
search the reference examines two White replies on different branches.
Each time, it has six plies left and a move saved in the transposition
table. It searches the alternatives for two plies, as in Lesson 132.
These are the scores the reference returns, in internal search units.

| Saved move | Target | Alternatives return | Gap | Extra plies | Depth after playing the move |
| --- | ---: | ---: | ---: | ---: | ---: |
| `e4d5` (pawn captures on d5) | −201 | −246 | 45 | 2 | 7 |
| `g2g3` (pawn advances to g3) | 2150 | −228 | 2378 | 3 | 8 |

Subtract the alternatives' score from the target. A positive gap earns
one ply. At a scout node, a gap **greater than 32** earns two plies.
A quiet move with a gap **greater than 200** earns three. A capture or
promotion can earn at most two, and a principal-variation node can earn
at most one. Equality matters. A quiet move with a gap of exactly 200
gets two plies.

There are two depths to keep track of. With six plies left, playing
`g2g3` would normally leave five for Black. Its three extra plies give
Black **eight**. The search also raises the depth of the current node
from six to seven, so a later White candidate starts with six plies
for Black before any further adjustments. This second increase happens
only for a double or triple extension when the current depth is below 12.

The engine counts how many earlier moves on this line earned at least
two extra plies. A triple counts once. With ten such moves already on
the line, one more is allowed. With eleven, a verified move can earn only
one ply. When search returns to try a sibling, it starts with the count
from their common parent.

The focused rook-ending test checks gaps of 32, 33, 200 and 201, the
path limit, and both depths saved in the table. In a depth-seven test
build, the C engine gives both King's Gambit moves the extensions shown
above. The complete search still differs. It chooses `e5f4` in 3404
nodes, while the reference chooses it in 2459. The public UCI depth
limit is six.

## Lesson 134 — When can the alternatives finish the search?

In the depth-seven King's Gambit search, Black has a saved queen move,
`d8h4`. Before playing it, both engines search the other moves for two
plies. At node 1489, that search returns **348**. Two thresholds tell us
what Black can do with this score.

| Threshold | Value | What reaching it tells us |
| --- | ---: | --- |
| Verification target | 257 | An alternative did well enough to deny the queen move an extension. |
| Beta of the original search | 245 | The caller already has enough evidence to reject this branch. |

The alternatives reached both thresholds. Black returns **348** immediately.
The score is already from Black's perspective because verification started
on the same board with Black to move. The engine counts the work spent
searching the alternatives and skips the full search of `d8h4`.

Both comparisons include equality. If the alternatives fall short of the
verification target, the saved move still earns its extension, even when
the alternatives reached beta. If they reach the target but fall short
of beta, the caller still needs a score from the regular move search.
The shortcut also requires a score strictly inside the tablebase win and
loss boundaries.

The focused rook-ending test gives Kb1 a target of zero and sets beta
to −2. The alternatives return zero after two nodes. The search returns
that zero, leaves the saved entry for the original board intact, and
never visits the child after Kb1.

In the experimental depth-seven build, the full King's Gambit result
now agrees with the reference. Both engines report **+89 cp** after
**2459 nodes** and give the same line of play.

```text
e5f4 d1f3 b8c6 b1c3 g8f6 f3f4
```

At depth seven, 11 of the 12 standard positions now match on best move,
score, principal variation and nodes. In the queen-recapture position
the move and line agree, but the scores differ and the C engine visits
3438 nodes to the reference's 3208. The public UCI limit is six, with
all 72 comparisons through that depth matching exactly.

## Lesson 135 — When does a saved move get a shorter search?

In the queen-recapture position, White's queen on e1 can take the pawn
on e6. During the depth-seven iteration the table recommends this capture
with a saved score of **501**. The search has six plies left and a window
from **551 to 552**. All three numbers are in internal search units.

First White searches the alternatives to `e1e6`. They return **477**,
exactly their verification target. The capture earns no extra ply, and
477 falls short of the 552 needed to end the search. White will still
try the capture. How much depth should Black get to answer it?

Now look back at the **saved score**. The engine applies the first
matching row after verification has ruled out an extension and a cutoff.

| Condition | Change to the saved move's child depth |
| --- | --- |
| Saved score reaches or exceeds beta | Subtract two plies |
| Saved score is at or below alpha | Subtract one ply |
| This is a cut node, where the search expects a move to reach beta | Subtract one ply |
| Otherwise | Use the usual depth |

Here 501 is below alpha (551), so White plays `e1e6` and gives Black
**four plies** instead of the usual five. The change applies to this
move alone. The focused rook-ending test checks the depth saved for
the child at both edges of the window and checks that the parent still
records six plies.

The experimental depth-seven search now matches the reference in all
12 standard positions on best move, score, principal variation and node
count. In the queen-recapture position, both engines report **+806 cp**
after **3208 nodes** and give the line `d1e1 h8g7 e1e6`. The public
UCI command accepts depths one through six, with all 72 comparisons
matching exactly.

## Lesson 136 — What does the seventh iteration tell us?

The public engine now accepts `go depth 7`. Try it from the starting
position with a fresh search history.

```text
ucinewgame
position startpos
go depth 7
```

The engine reports each completed iteration. Compare its last two lines
of search information.

```text
info depth 6 seldepth 6 score cp 83 nodes 841 pv e2e4 d7d5 e4d5 e7e5 d5e6 c8e6
info depth 7 seldepth 7 score cp 43 nodes 1439 pv e2e4 d7d5 e4d5 d8d5 d2d4 g8f6
bestmove e2e4
```

Both iterations choose **1.e4**. They agree through **1…d5 2.exd5**,
then the seventh iteration expects Black to recapture with the queen.
White's score falls from +83 to +43 centipawns. The node counter covers
the whole search, so the seventh iteration adds **598 nodes** to the 841
already visited.

The standard comparison now runs all 12 positions at each depth from one
through seven by default. Each pair starts fresh, with one reference
worker and a 1 MiB hash table. All **84 of 84** pairs agree on best move,
score type and value, full principal variation, and reported node count.
The UCI test also checks all seven starting-position reports in order.

## Lesson 137 — When does giving check earn another ply?

Put White's king on a1, its rook on a2, and Black's king on h8. The
halfmove clock is 98. White can play **Ra8+**, forcing Black to answer
the check. The nearby fifty-move draw keeps this example small.

```text
position fen 7k/8/8/8/8/8/R7/K7 w - - 98 1
```

In a depth-ten test build, the reference and the C engine both reach
the following decisions. The remaining depth when the picker reaches
Ra8+ can be lower than the iteration depth because earlier moves can
change the depth given to their siblings.

| Iteration | Plies left when White tries Ra8+ | Usual child depth | Child depth after the check |
| ---: | ---: | ---: | ---: |
| 9 | 8 | 7 | 7 |
| 10 | 9 | 8 | 9 |

The test uses the depth left **before playing the move**. With more than
eight plies left, giving check adds one ply, provided the current ply is
below twice the iteration depth. If the move comes late in the move
order, its reduced scout search starts from this adjusted child depth.

What if the table recommends Ra8+? A shallow entry can put it first in
the move order, and the check can still earn a ply. If the entry qualifies
for singular verification, that search decides the depth. In the focused
test, White has nine plies left. With a saved lower bound of zero, the
alternatives reach their target and Ra8+ gives Black seven plies. With a
saved lower bound of 300, the alternatives fall short and Black gets nine.
Neither result receives another ply for check.

In the full rook-ending search both engines choose `a2b2` at depth ten,
score the position at 0 cp, and visit 360 nodes. The public UCI limit
is seven. All 84 standard comparisons through that depth match.

## Lesson 138 — Does depth eight still match?

At depth eight, all twelve positions produce the same best move, score
and principal variation in both engines. Eleven also have the same node
count. Each search starts in a fresh process, with one reference worker
and a 1 MiB hash table.

| Position | Best move | C nodes | Reference nodes |
| --- | --- | ---: | ---: |
| Starting position | `e2e4` | 2410 | 2410 |
| King's knight opening | `b8c6` | 2217 | 2217 |
| King's Gambit | `e5f4` | 5116 | 5129 |
| Knight repetition | `e2e4` | 2410 | 2410 |
| Castling rights | `e2a6` | 4809 | 4809 |
| Queen recapture | `d1e1` | 4783 | 4783 |
| En passant | `e5d6` | 947 | 947 |
| Promotion | `c7c8r` | 105 | 105 |
| Check evasion | `b5e8` | 989 | 989 |
| Queen mate in two | `e6f7` | 427 | 427 |
| Pawn ending | `a1a2` | 2268 | 2268 |
| Fifty-move boundary | `a1a2` | 8 | 8 |

In the King's Gambit, after **1.e4 e5 2.f4**, both engines give Black
+80 cp and the line `e5f4 g1f3 d7d5 e4d5 g8f6 d1e2 f8e7`. The first
difference in moves searched comes on a side line after **2…a6 3.Nc3**.
The engines play the same first 3894 moves during the search. At node
3895 the reference tries **3…Bc5**, while C has already returned to the
root and tries **2…b6**.

Why does the bishop get a turn? At this node the move picker sorts quiet
moves whose ordering score reaches **−12000**. Its main history entry
for `f8c5` is −91 in the reference and −92 in C. One unit of main history
is worth 128 ordering points. The bishop scores **−11904** in the
reference and **−12032** in C. It enters the sorted part of the reference
list and becomes candidate eight. C considers `h7h6` eighth and reaches
the quiet-move limit before it gets to the bishop. This explains the first
different visit. Finding which earlier history update produced that one
unit is the next question.

To repeat the comparison, use the build directory from the instructions
below. This PowerShell command compiles a separate test executable from a
copy of the source in memory. The public executable accepts depths 1–7.

```powershell
$env:Path = 'C:\msys64\ucrt64\bin;' + $env:Path
$source = Get-Content -Raw main.c
$source.Replace('MAX_SEARCH_DEPTH = 7', 'MAX_SEARCH_DEPTH = 8') |
    gcc -std=c11 -Wall -Wextra -Wpedantic -O0 -g -x c - -o build\lesson138-depth8.exe -lm
.\.venv\Scripts\python.exe -B tests\compare_fixed_depth.py build\lesson138-depth8.exe --max-depth 8 --strict
```

The expected result for this lesson is **95 of 96** exact comparisons.
The King's Gambit shows `N` at depth eight, and strict mode returns exit
code 1. The standard depth-seven comparison passes all 84 cases.

## Lesson 139 — Which evaluation teaches the move history?

In the King's Gambit, both engines reached the bishop move `f8c5` at
node 3376 with its main history entry at **−109**. They had made the same
updates to that entry up to this point. The first difference came when
they rewarded the bishop for the change in evaluation after its move.
To see where that difference came from, follow an earlier search of
White's `b1c3`.

The table supplied a corrected static evaluation of **−183** for White.
The engine then searched the alternatives to `b1c3` on the same board, at
the same ply. That search used a different table key and left **−177** as
the evaluation at this ply. When the original search finished at node
3267, both engines returned **−164** with eight plies of depth. They
disagreed about how much to teach correction history.

| Step | Before this lesson | Reference and revised C |
| --- | ---: | ---: |
| Static evaluation used at node 3267 | −183 | −177 |
| Correction bonus for the result −164 | +19 | +13 |
| White's corrected evaluation after Black plays `f8c5` at node 3376 | +38 | +37 |
| Bonus applied to the bishop's main history | +992 | +1008 |
| Bishop's history immediately after that update | −78 | −77 |

The correction bonus is the difference between the result and the static
evaluation, multiplied by depth and divided by eight. Later, after the
bishop move, White's raw evaluation is **41** in both engines. The two
learned corrections turn it into 38 or 37. Black's evaluation before the
move was −100, so the reference rewards Black with
`−16 × (−100 + 37) = 1008`. By the time the move picker orders the
bishop in Lesson 138, the one-unit history difference determines whether
it reaches the quiet-move sorting threshold.

The C search now reads the evaluation left at the shared ply when
verification returns. Later pruning and correction history use that value.
The original table probe still owns its raw evaluation, and the decision
about whether the position was improving was already made on entry.
The focused rook-ending test gives the two probes different evaluations
and checks both the correction learned and the raw value saved.

The depth-eight King's Gambit searches now visit the same **5129 moves
in the same order**, choose `e5f4`, and report **+80 cp**. All 12 positions
match at depth eight in the test build, bringing the total through depth
eight to **96 of 96**. The public UCI limit is seven.

## Lesson 140 — What does the eighth iteration change?

The regular UCI engine now accepts depths one through eight. Start a
fresh game and ask for eight plies from the opening position.

```text
ucinewgame
position startpos
go depth 8
```

Watch White's second move in the last two reports.

```text
info depth 7 seldepth 7 score cp 43 nodes 1439 pv e2e4 d7d5 e4d5 d8d5 d2d4 g8f6
info depth 8 seldepth 8 score cp 32 nodes 2410 pv e2e4 d7d5 e4e5 c8f5 d2d4 e7e6 h2h4 g8e7
bestmove e2e4
```

Both iterations choose **1.e4** and expect **1…d5**. At depth seven,
White's line continues with **2.exd5**, capturing the pawn. At depth
eight, White advances past it with **2.e5**. The score falls from +43
to +32 centipawns. The eighth iteration adds **971 nodes** to the 1439
already visited.

The standard regression now compares all 12 positions at each of the
eight public depths. Each comparison starts both engines fresh. All
**96 of 96** agree on the best move, score type and value, full principal
variation, and cumulative node count. The UCI test also checks all eight
starting-position reports in order, including each selective depth.

## Lesson 141 — Which move goes first on a root retry?

In the Advance Caro-Kann after **1.e4 c6 2.d4 d5 3.e5 Bf5**, White can
develop the bishop with **4.Be2** or challenge the center with **4.c4**.
Try the position with a fresh search history.

```text
ucinewgame
position startpos moves e2e4 c7c6 d2d4 d7d5 e4e5 c8f5
go depth 2
```

The first iteration finishes at node 80. Its leading moves are `f1e2`
at 327, `c2c4` at 314, and `c2c3` at 307 in internal score units.
The bishop starts the next iteration. Watch what happens to the pawn
moves when the search stops early.

| Depth-two attempt | Window | First move | Returned score | Cumulative nodes |
| --- | --- | --- | ---: | ---: |
| Initial search | 197 to 239 | `f1e2` | 295 | 83 |
| First retry | 197 to 316 | `c2c4` | 327 | 95 |
| Second retry | 197 to 355 | `f1e2` | 327 | 135 |

The bishop's 295 reaches beta, so the first attempt ends. White updates
the bishop's score to 295. Neither pawn was searched in that attempt, so
their scores stay at 314 and 307. That puts **c4 first at node 84**.
The retry later reaches Be2 and gives it 327, bringing it back to the
front. Both engines finish with `bestmove f1e2` at **+157 cp**.

The engine now keeps one record per legal root move. After each attempt
it ranks the moves by their current scores. If two scores tie, the score
from the previous completed depth breaks the tie. If both tie, the moves
keep their order. The first move of an attempt always receives its search
score. A later move earns a ranking score by improving alpha. If it fails
to improve alpha, it receives the lowest ranking score. A move the attempt
never reached keeps its entry. The leading move's running average sets
the window at the start of the next depth.

The old retry started with Be2 again and finished in 127 nodes. The trace
test now compares all **135** searched moves in order, including the ply
of each visit. The Advance Caro-Kann also joins the standard comparison
set at every public depth.

## Lesson 142 — What does the search remember after a pass?

In the Sicilian Najdorf, Black's fifth move, **5…a6**, leaves White
several ways to develop. Try this position with a fresh search history.

```text
ucinewgame
position startpos moves e2e4 c7c5 g1f3 d7d6 d2d4 c5d4 f3d4 g8f6 b1c3 a7a6
go depth 8
```

At depth seven, both engines chose **6.Be2** at +90 cp in 1,953
nodes. Two search decisions explain why their eighth iterations used to
disagree.

The first comes after Black tries a hypothetical pass. White considers
moving the rook from a1 to d1. To decide whether a quiet move is worth
searching, the engine looks up how well it has worked after the moves
one, two, and four plies back. The pass contributes the default value
of −1. The two older moves contribute 13 and 0. Their sum is 12, so
White tries the rook move at node 4,006. The old code treated all three
rows as missing and skipped the move.

The second decision comes after a search extension. Black has one
especially strong move, `d6d5`, and searching it brings White to a
**cut node** with eight plies left. Here the search expects one move
to reach beta, the score that would let it stop. The transposition table
has no move to try first. After testing promising captures with ProbCut,
the engine reduces the remaining depth from eight to seven. A node in
check keeps its depth.

| Depth-eight search | Best move | Score | Nodes |
| --- | --- | ---: | ---: |
| Before this lesson | `c1e3` | +61 cp | 4,979 |
| With the older history after a pass | `f1e2` | +50 cp | 8,759 |
| With both rules, matching the reference | `f1e2` | +50 cp | 8,230 |

The middle search already had the reference's entire principal variation.
The node count revealed the second difference. With both rules, the engines
play the same 8,230 moves in the same order and at the same ply. The
Najdorf joins the standard comparison at each depth from one through eight.

For a preview of depth nine, we raised only `MAX_SEARCH_DEPTH` in a
test build. All 14 positions matched on best move, score, full principal
variation, and node count. The starting position took 5,771 nodes and
the Najdorf took 16,829. The public engine accepts depths one through eight.

## Lesson 143 — What does White learn at depth nine?

The public engine now accepts `go depth 9`. Try it from the starting position.

```text
ucinewgame
position startpos
go depth 9
```

| Iteration | White's expected continuation | Score | Cumulative nodes |
| --- | --- | ---: | ---: |
| 8 | 1.e4 d5 2.e5 Bf5 3.d4 e6 4.h4 Ne7 | +32 cp | 2,410 |
| 9 | 1.e4 d5 2.exd5 Qxd5 3.Nc3 | +79 cp | 5,771 |

White still chooses **1.e4**. The change comes after **1…d5**. At depth
eight White advances the e-pawn. At depth nine White captures, then
develops a knight with an attack on the black queen. The ninth iteration
adds 3,361 nodes to the search.

The last UCI report contains three different lengths. `depth 9` names
the completed iteration. `seldepth 11` records how far the search reached
at a principal-variation node. The printed `pv` contains the five moves
the engine saved as its best continuation.

The regular comparison now runs each of the 14 positions at all nine
depths. Each pair starts from a fresh game and compares the best move,
score type and value, full principal variation, and cumulative node count.
The UCI test also checks every starting-position report in order, including
its selective depth.

## Lesson 144 — Which rules does depth ten exercise?

```text
ucinewgame
position startpos
go depth 10
```

White still plays **1.e4**, but the tenth iteration now expects **1…e5**.
Both engines report **+45 cp** and **11,413 nodes**. The line continues
**2.d4 d5 3.dxe5 dxe4 4.Qxd8+ Kxd8**.

The requested depth starts the iteration. Each call also has a local
depth, the number of plies it plans to search from its own position.
An extension gives a move more plies and a reduction gives it fewer.
Two branches in the reference show how the local depth affects play.

* At an unchecked cut node with at least eight plies left and no move
  in the transposition table, search one ply less. From the starting
  position the reference took this branch three times during iteration
  nine and fourteen times during iteration ten.
* A checking move can earn an extra ply when the local depth exceeds
  eight. From the starting position this branch ran twice in iteration
  nine and zero times in iteration ten. From the castling-rights fixture
  it ran 31 times in iteration ten.

The deepest local depth on entry to a search call in the tenth iteration
was 12 across the 14 test positions, reached in the King's Gambit. A
remaining difference to study is null-move verification. At local depth
14 or greater the reference can follow a successful hypothetical pass
with a second search from the original position to verify the cutoff.
The C engine currently tries the pass only below 14.

The existing search rules reproduced all 14 depth-ten results in a test
build. The public engine now accepts depths one through ten, and the
regular comparison runs every position at each of those depths.

## Lesson 145 — Can a legal move confirm a pass?

A null move gives the opponent a turn on the same board. If our score
still reaches beta, a scout search can often stop there. At a local
depth of 14 or more, the reference asks a second question before taking
that cutoff. Can the original side reach beta with the move still theirs?

Both searches use the same reduced depth. After the pass, the opponent
searches with the window from `-beta` to `1 - beta`. We undo the pass,
so verification starts at the original ply, with the original side to
move and the window from `beta - 1` to `beta`. If verification reaches
beta, we keep the pass score, subject to the usual cap on mate-like
scores. If it falls short, we continue the original search at full depth.

The focused test gives White a king on a1 and a knight on b1 against
a black king on c2 and a rook on h1. The rook pins the knight, and
**Ka2 is White's only legal move**. We give the pass and Ka2 known
scores in the transposition table so we can change one answer at a
time. These are internal search scores. Beta is 745 and the pass scores
800 throughout.

| Local depth | Score after Ka2 | Returned score | Times White tries Ka2 |
| ---: | ---: | ---: | ---: |
| 13 | 744 | 800 | 0 |
| 14 | 745 | 800 | 1 |
| 14 | 744 | 744 | 2 |

In the last row, Ka2 is tried once during verification and again during
the full search. The reference and C engine agree on all three rows,
including the number of visits.

Why doesn't verification immediately try the same pass? The search
remembers the earliest ply at which another pass is allowed. In this
test verification starts at ply 2 with six plies left. The earliest
allowed ply is `2 + (3 * 6) / 4`, which is 6 with C integer division.
At ply 6 a descendant can pass again. While the outer verification is
active, a successful pass there can cut off directly. Returning from
verification clears the restriction for the next branch.

## Lesson 146 — When does e1c1 mean two different moves?

A GUI sends a move together with a position. On one board, `e1c1`
can mean White castles queenside. On another, it can mean a rook slides
from e1 to c1. The board tells the engine how to play the move. A
remembered reply can come from a different board, so matching it by
squares alone can send the wrong candidate to the front of the search.

The castling-rights position exposed this at depth eleven.

```text
ucinewgame
position fen r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1
go depth 11
```

Both engines chose `e2a6` at −119 cp and reported the same 14-move
principal variation. The C engine visited 50,455 nodes and the reference
visited 50,452. The first difference came on a side line. White had
castled kingside, putting the rook on f1, and later moved it to e1.
After Black's `a8e8`, the C engine looked up its remembered reply and
found a queenside castle. The legal list contained the rook slide
`e1c1`. Matching the squares gave that slide the castle's priority.
At node 29,251 the reference tried the knight move `e5c6`.

The move structure already records which rook moves during castling and
which pawn square is emptied during en passant. `same_move` now checks
those fields along with the starting square, destination, and promotion
piece. The focused test remembers a castle, sets up a board where a rook
can play `e1c1`, and checks that the remembered reply leaves the rook in
its usual place in the move list.

With this change all 50,452 visits agree in order and ply. The public
engine now accepts depths one through eleven. Across the 14 positions,
the largest local depth on entry to a reference search call in the
eleventh iteration was 13. Lesson 145's depth-14 null-move verification
is covered by its focused test.

## Lesson 147 — When can a pawn ending verify a pass?

The public engine now accepts `go depth 12`. The pawn ending gives us a
small board on which to watch Lesson 145's null-move verification.

```text
position fen 8/7p/8/8/8/8/2k5/K7 w - - 0 1
go depth 12
```

White has just one legal move, **Ka2**. Black starts with a king and a
pawn, so the search rule requiring a piece other than a king or pawn
prevents Black from trying a pass. Follow the pawn down the h-file in
this side line.

```text
1.Ka2 h5 2.Ka3 h4 3.Ka4 h3 4.Ka5 h2 5.Ka4 h1=Q
```

The new queen makes Black eligible to pass. After either **6.Ka5** or
**6.Kb5**, the search reaches Black at ply 11 with a local depth of 14.
The ply counts moves already played from the root. The local depth is
the remaining depth after extensions and reductions. Here Black tries
a pass and then verifies it with five plies from the original board.

| White's sixth move | Cutoff score (beta) | Pass score | Verification score | Score returned |
| --- | ---: | ---: | ---: | ---: |
| Ka5 | 2,232 | 2,237 | 2,506 | 2,237 |
| Kb5 | 2,232 | 2,237 | 2,488 | 2,237 |

These scores use the engine's internal units and are from Black's point
of view. Each verification reaches beta, so the search keeps the pass
score. The completed UCI report is from White's point of view and gives
`bestmove a1a2` at **−1,100 cp** after **10,520 nodes**.

To see the two checks, run this from the project root in PowerShell
with the build directory and compiler set up as below.

```powershell
gcc -std=c11 -O0 -DTRACE_SEARCH_MOVES main.c -o build\lesson147-trace.exe -lm
@('position fen 8/7p/8/8/8/8/2k5/K7 w - - 0 1', 'go depth 12', 'quit') |
    .\build\lesson147-trace.exe 2> build\lesson147-trace.txt
Select-String -Path build\lesson147-trace.txt -Pattern 'null-verify'
```

Across the 14 positions, both engines verified eight passes during the
twelfth iteration. Six came from the castling-rights position and two
from the pawn ending. All eight confirmed the cutoff. The focused test
from Lesson 145 also covers a verification that falls short.

## Lesson 148 — What if the pass score equals beta?

The public engine now accepts `go depth 13`. Across our 14 positions,
both engines ran 15 null-move verifications during the thirteenth
iteration. Fourteen occurred in the castling-rights position and one
in the pawn ending. All 15 confirmed the cutoff.

The pawn ending shows why equality matters. On one side line, White's
king has reached a7, Black's king is on c2, and Black's promoted queen
is on h1. Black has the move. The trace gives the scores in Black's
internal search units.

```text
null-verify ply 11 depth 14 to 5 beta 2298 pass 2298 verified 2409 iteration 13
```

The scout asks whether Black can score **at least 2,298**. The pass
scores exactly 2,298, which qualifies for verification at local depth
14. Searching the original board with five plies left gives 2,409.
That confirms the cutoff, and the caller receives the pass score of
2,298. A verification score below 2,298 would have sent the caller
back to the full search.

To reproduce the line, start with the original pawn ending so the search reaches this
board with the same history and table entries. Filtering by iteration
separates this visit from the two verifications at depth twelve.

```powershell
gcc -std=c11 -O0 -DTRACE_SEARCH_MOVES main.c -o build\lesson148-trace.exe -lm
@('position fen 8/7p/8/8/8/8/2k5/K7 w - - 0 1', 'go depth 13', 'quit') |
    .\build\lesson148-trace.exe 2> build\lesson148-trace.txt
Select-String -Path build\lesson148-trace.txt -Pattern 'null-verify .* iteration 13$'
```

The completed search chooses `a1a2` at **−1,104 cp** from White's
perspective after **14,143 nodes**. From the ordinary starting position,
both engines choose `e2e4` at **+70 cp** after **46,307 nodes**.

## Lesson 149 — When is passing better than moving?

White's bishop on h1 is boxed in by its own pawn on g2. A black pawn
on g3 blocks that pawn, and the pawns on d4 and d5 block each other.
Only the kings can move. Each king attacks the opposing d-pawn and
guards its own. Every legal king move gives up that protection.

```text
ucinewgame
position fen 8/8/8/3pK3/2kP4/6p1/6P1/7B w - - 0 1
go depth 13
ucinewgame
position fen 8/8/8/3pK3/2kP4/6p1/6P1/7B b - - 0 1
go depth 13
```

Changing the side to move shows which d-pawn falls first. Both engines
give these results. UCI reports the score from the side to move.

| Side to move | First two plies of the principal variation | Score | Nodes |
| --- | --- | ---: | ---: |
| White | Kf5 Kxd4 | +299 cp | 14,016 |
| Black | Kd3 Kxd5 | −1,058 cp | 55,082 |

We can ask a more precise question inside the search. With White to
move, can White reach **500 internal score units**? The focused test
starts a scout at ply one with local depth 14, an empty transposition
table, and the ordinary NNUE evaluator. We choose the window 499 to
500 so that the cutoff decision is reproducible.

| Search | Returned score | Decision |
| --- | ---: | --- |
| Give Black the move | 671 | Verify the apparent cutoff |
| Give White the move, with six plies left | 481 | Reject the cutoff and resume the original search |
| Finish the original search | 493 | Return an upper bound below 500 |

The C engine and the reference agree on all three scores and count
**599 nodes** for the whole scout. The two UCI searches above show the
effect of the side to move. The focused test supplies the depth and
window that expose this particular rejection.

To repeat the scout and see the verification in PowerShell, use the
compiler and build directory from the instructions below.

```powershell
gcc -std=c11 -O0 -DTRACE_SEARCH_MOVES tests\test_blocked_bishop.c -o build\test-blocked-bishop.exe -lm
.\build\test-blocked-bishop.exe 2> build\lesson149-scout.txt
Select-String -Path build\lesson149-scout.txt -Pattern '^null-verify ply 1 '
```

Both sides to move now appear in the regular comparison at depths one
through thirteen.

## Lesson 150 — How far does the search match in a single run?

When a GUI sends `go depth 24`, the engine searches depth one first and
works its way up. Each completed iteration reports a score, the line of
moves the engine expects (the principal variation), and the total nodes
visited since the search began. Reading those reports lets us find the
first visible difference with just one search per engine per position.

The ordinary build accepts depths through 13. To run this experiment,
compile a second executable with a higher limit and compare it with the
native reference. From the project root in PowerShell, run

```powershell
New-Item -ItemType Directory -Force build | Out-Null
$env:Path = 'C:\msys64\ucrt64\bin;' + $env:Path
gcc -std=c11 -O2 -DMAX_SEARCH_DEPTH=24 main.c -o build\lesson150-depth24.exe -lm
.\.venv\Scripts\python.exe -B tests\compare_fixed_depth.py build\lesson150-depth24.exe --sweep --max-depth 24 --strict
```

The sweep checks the score and its bound, selective depth, the full
principal variation, and cumulative nodes at every depth. At the requested
depth it also checks the final `bestmove`. Elapsed time, nodes per second,
and the optional ponder move are outside this comparison.

**356 of 384 iterations matched.** All 16 positions agreed through depth
16. Eight agreed at every depth through 24, including their final move:
Sicilian Najdorf, en passant, promotion, queen mate in two, pawn ending,
blocked bishop with either side to move, and the fifty-move boundary.
Here is where the other eight first differed.

| First depth | Position | Fields that differed at that depth |
| ---: | --- | --- |
| 17 | Starting position | Nodes (322,516 learning engine, 328,540 reference) |
| 20 | Advance Caro-Kann | Score, selective depth, principal variation, nodes |
| 21 | Knight repetition | Nodes (715,847 learning engine, 707,639 reference) |
| 22 | Castling rights | Score, principal variation, nodes |
| 22 | Check evasion | Principal variation (both give the same eight moves, then only the learning engine continues) |
| 23 | King's Gambit | Score, principal variation, nodes |
| 23 | Queen recapture | Score, principal variation, nodes |
| 24 | King's knight opening | Score, principal variation, nodes |

To reproduce the earliest difference, add `--position "Starting position"`
and set `--max-depth 17`. Both engines score the position at +40 centipawns
and report the same line. The difference of 6,024 nodes gives us a specific
search to investigate. With `--strict`, this difference produces exit code 1.

## Lesson 151 — Which starting move accounts for the extra nodes?

At depth 17 the starting position produced the same principal variation
and a difference of 6,024 nodes. To locate the difference, read the node
counter just before searching each root move and again after its last
re-search. Subtracting the two counts gives all the work spent on that
visit. Let both engines play the entire iteration so each sibling inherits
the table entries and move history left by the moves before it.

The engines agree on every root visit through depth 16 and both enter
depth 17 with **173,604 nodes**. Their first attempt uses a narrow score
window. They try all 20 moves in the same order, spend the same number of
nodes on each, and finish at **201,378 nodes**. Their best score is 89,
exactly the lower edge of the window. This calls for another attempt with
more room below it. The first move in that retry is `e2e4` again.

| Work at depth 17 | Learning engine nodes | Native reference nodes | Extra reference nodes |
| --- | ---: | ---: | ---: |
| First attempt, all 20 moves | 27,774 | 27,774 | 0 |
| Second attempt, first move (`e2e4`) | 119,756 | 125,157 | 5,401 |
| Second attempt, remaining 19 moves | 1,382 | 2,005 | 623 |
| Whole iteration | 148,912 | 154,936 | 6,024 |

Both engines return **85 internal score units** for the second `e2e4`
visit and publish **+40 centipawns** at the end. The trace identifies the
first branch with a different node count. The search decision responsible
for that difference is still open. To study it, follow Black's replies to
`e2e4` on this second visit, starting at node 201,378.

To repeat the comparison, build a traced learning engine and a traced
copy of the native reference. From the project root in PowerShell, run
the copy and patch commands once with a fresh `build\lesson151-native`
directory as the destination.

```powershell
New-Item -ItemType Directory -Force build | Out-Null
$env:Path = 'C:\msys64\ucrt64\bin;C:\msys64\usr\bin;' + $env:Path
gcc -std=c11 -O2 -DMAX_SEARCH_DEPTH=17 -DTRACE_ROOT_MOVES main.c -o build\lesson151-root.exe -lm
Copy-Item -Recurse minifish-reference-2026-11-05\minifish build\lesson151-native
git apply --directory=build/lesson151-native tests/native_root_moves.patch
& C:\msys64\usr\bin\make.exe -s -C build/lesson151-native build ARCH=x86-64 ATTACKS=magic COMP=mingw -j4
.\.venv\Scripts\python.exe -B tests\compare_root_moves.py build\lesson151-root.exe build\lesson151-native\minifish.exe
```

The table shows visits in search order, with move numbers starting at one
on each retry. Each engine has its own move column because ordering can
change after the first difference. The comparison also sums the visits
at every depth and checks them against that engine's cumulative UCI count.

## Lesson 152 — Why does Black search the Sicilian reply twice?

On the second depth-17 visit to `e2e4`, playing White's move takes the
counter from 201,378 to 201,379. Black tries all 20 replies in the same
order in both engines. The first five agree on the move, score, and
number of nodes. That includes 90,185 nodes for `e7e5` alone.

| Replies in search order | Learning engine nodes | Native reference nodes |
| --- | ---: | ---: |
| First five (`e7e5`, `d7d5`, `g8f6`, `b8c6`, `d7d6`) | 100,358 | 100,358 |
| Sixth (`c7c5`) | 12,598 | 13,200 |
| Seventh (`e7e6`) | 6,408 | 11,392 |
| Last thirteen | 391 | 206 |

The seventh reply has the largest gap. The sixth is the one to study
first because both engines reach it at exactly **301,737 nodes**.
At that point Black needs to improve on −108 internal score units. A
one-point scout window tests whether `c7c5` can beat that score. The
scout returns −106 from Black's side, enough to justify a wider search
for the principal variation. Both passes use depth 14 after Black's move.

| Work spent on `c7c5` | Learning engine nodes | Native reference nodes | Returned score for Black |
| --- | ---: | ---: | ---: |
| Play the move | 1 | 1 | |
| Scout | 2,272 | 2,272 | −106 |
| Wider principal-variation search | 10,325 | 10,927 | −85 |

All **602 extra nodes** for this reply occur in the wider search. Both
engines enter it at node **304,010**, with White to move and a window of
70 to 108 from White's side. Both return 85. This gives us a position,
window, and search depth at which to compare White's next decision.

To reproduce the reply table, repeat the Lesson 151 build commands with
a fresh reference copy, using `lesson152-native` and `lesson152-root.exe`
as the build names. Run the comparison with the new option.

```powershell
.\.venv\Scripts\python.exe -B tests\compare_root_moves.py build\lesson152-root.exe build\lesson152-native\minifish.exe --replies
```

The tool shows Black's replies inside the first differing root visit. It
prints the nodes spent before and during the wider search of the first
differing reply. For `c7c5`, the 2,273 nodes before that search include
the move itself. The separate `1 / 1` outside all completed replies is
White's `e2e4`.

## Lesson 153 — Can a table entry change before White plays its move?

After `1.e4 c5`, both engines start the wider depth-14 search at node
304,010. White first tries `g1f3`. Both engines spend 4,579 nodes on it
and return 85. The first branch with a different count was White's second
choice, `d2d4`. Our engine spent 5,192 nodes there and the reference spent
5,695. Both still returned 85.

The line is `1.e4 c5 2.d4 cxd4 3.Nf3 d6 4.Bb5+ Bd7`. White reaches ply
eight with seven plies left. A transposition-table lookup suggests
`b5d7` (Bxd7+), with a lower bound of
221 from a depth-four search. Before White plays it, ProbCut tries a few
captures. Those searches write to the same table as their parent. Here
one of them puts a different position in the slot that held Bxd7.

| Node counter | What the parent sees |
| ---: | --- |
| 311,031 | The original slot holds the move Bxd7, score 221, and depth 4. |
| 311,065 | The parent still remembers Bxd7 and 221. The slot now holds a different key, score 192, and depth −6. |

White must now decide whether Bxd7 might deserve a *singular extension*.
The engine tests that by temporarily excluding Bxd7 and searching its
alternatives. At depth seven, this test requires a table depth of at least
four. Our old code used the saved four and tried `f3d4` as an alternative.
The reference read the current −6, skipped the test, and played Bxd7 at
node **311,066**.

`singular_search_target` now uses the two parts of `TableProbe` for
different questions. The live slot supplies the depth, bound, and PV flag
that decide whether to run the test. If it qualifies, the score saved
with the original move sets the target for its alternatives. The focused
C test changes the slot after a probe and checks both decisions.

With this change, all **10,927** counted moves in the wider search after
`1.e4 c5` agree in order and ply. The starting position finishes depth 17
at **328,540 nodes** and agrees at every iteration through depth 24.
To repeat the starting-position check from PowerShell, use the project
root, build directory, and GCC setup from Lesson 150.

```powershell
gcc -std=c11 -O2 -DMAX_SEARCH_DEPTH=24 main.c -o build\lesson153-deep.exe -lm
.\.venv\Scripts\python.exe -B tests\compare_fixed_depth.py build\lesson153-deep.exe --position "Starting position" --sweep --max-depth 24 --strict
```

Across all 16 positions, **366 of 384 iterations match**, up from 356.
The starting position and queen recapture now both match through depth
24, bringing the total to **10 of 16 positions**. All 16 agree through
depth 19. The first remaining difference is the Advance Caro-Kann at
depth 20, where the learning engine counts 1,929,065 nodes and the
reference counts 1,585,192.

## Lesson 154 — What can a search learn from a move it cannot play?

At depth 20 in the Advance Caro-Kann, our engine used 1,929,065 nodes and
scored the position at +43 centipawns. The reference used 1,585,192 nodes
and scored it at +37. The first difference came in a line where White
could recapture a bishop on f3 with either the queen or the g-pawn.

Two boards in this search have different 64-bit keys but share table
group 7549 and the 16-bit tag `d29d`. Those are the two parts the
transposition table uses to recognize a position.

| Node counter | Board | What happens in the shared slot |
| ---: | --- | --- |
| 1,133,182 | Black queen on b6, White queen on d4 | A quiescence search saves `b6d4` (Qxd4). The existing depth-ten upper bound survives the shallow write. |
| 1,190,683 | White to move, b6 empty, White pawn on d4 | White reads `b6d4` as the suggested move. It cannot appear in White's legal move list. |

The move picker and the depth calculation ask different questions. The
picker requires a legal move. The depth calculation asks whether the
stored move looks like a capture or promotion on the current board.
For an ordinary move it checks whether the destination is occupied.
The White pawn on d4 answers that question even though b6 is empty.

Both engines tried `d1f3` first and `g2f3` second. Our engine had
discarded the hint before calculating the late-move reduction, so it
searched `g2f3` at depth four. The reference counted the capture hint
and searched it at depth three. At node 1,190,688 our engine was still
inside the recapture, playing `g8h6`. The reference had finished that
branch and returned to White's next candidate, `b1c3`.

The C search now keeps the stored hint for depth decisions and checks
the generated moves before using a hint for move ordering or ProbCut.
The focused test uses the two actual boards to reproduce the collision.
The fixed Caro-Kann search gives **+37 centipawns and 1,585,192 nodes**
at depth 20 and matches every iteration through depth 24.

To repeat the comparison using the compiler setup from Lesson 150, run

```powershell
gcc -std=c11 -O2 -DMAX_SEARCH_DEPTH=24 main.c -o build\lesson154-deep.exe -lm
.\.venv\Scripts\python.exe -B tests\compare_fixed_depth.py build\lesson154-deep.exe --position "Advance Caro-Kann" --sweep --max-depth 24 --strict
```

Across all 16 positions, **379 of 384 iterations match**. Fourteen
positions now match through depth 24. All 16 agree through depth 21.
The remaining differences are the check-evasion line at depth 22, where
only the principal variation differs, and the King's Gambit at depth 23.

## Lesson 155 — When does a principal variation stop early?

At depth 22 in the Check evasion position, both engines searched the
same **212,240 nodes**, reached the same selective depth of 22, and
scored the position at **0 centipawns**. Yet our engine printed a
19-ply principal variation starting `b5e8 h8g7 e8a4 g7h7 a4c2 h7g8
c2b3 g8g7 e1d2 ...`, while the reference stopped after eight plies at
`g8g7`. The same truncation happened at depths 23 and 24.

Follow the first eight plies: `1.Bxe8 Kg7 2.Ba4 Kh7 3.Bc2 Kg8 4.Bb3 Kg7`.
White reaches ply eight at node **188,201** with window `[-7, 31]`.
From here `5.Ba4` (`b3a4`) immediately repeats the board after `2.Ba4`.
Because `alpha` is negative, `has_upcoming_repetition` raises `alpha`
to the draw estimate for odd node 188,201, which is **+1**. That
narrows White's window to `[1, 31]`.

| Node counter | Ply | What happens |
| ---: | ---: | --- |
| 188,201 | 8 | Upcoming repetition (`b3a4`) raises `alpha` from −7 to +1. |
| 191,536 | 8 | `e1d2` returns +1. That beats −∞, so it becomes the best score, but it does not beat `alpha` (+1). |
| 192,005 | 8 | All 14 White moves score at most +1. None beats `alpha`, so ply eight fails low and returns +1. |
| 192,005 | 7 | Black's `g8g7` scores −1, beating its own `alpha` (−31), and appends whatever line ply eight returned. |

Our old `search_window` copied a move and its reply whenever
`score > result->score`. When `e1d2` raised `result->score` from −∞ to
+1, our engine saved `e1d2` and its 11-ply continuation even though
`e1d2` failed low against `alpha`. The reference updates a non-root
line only when a move strictly beats `alpha`, and appends a child line
only after a full PV search of that child rather than a scout search.
At ply eight, no move beat `alpha`, so the reference returned an empty
line and `g8g7` became the last move of the PV.

`search_window` now tracks whether a child ran a full PV search and
records a line only when `score > alpha` (or for the first move of a
root PV search). Seven earlier focused tests in `tests/test_search.c`
that inspected lines after fail-low or scout searches were updated to
match, and `test_pv_line_updates` checks fail-low PV nodes, the root
exception, and the odd/even repetition boundary.

With this change, Check evasion matches at every iteration through
depth 24. To repeat the comparison using the compiler setup from
Lesson 150, run:

```powershell
gcc -std=c11 -O2 -DMAX_SEARCH_DEPTH=24 main.c -o build\lesson155-deep.exe -lm
.\.venv\Scripts\python.exe -B tests\compare_fixed_depth.py build\lesson155-deep.exe --position "Check evasion" --sweep --max-depth 24 --strict
```

Across all 16 positions, **382 of 384 iterations match**. Fifteen of
16 positions now match through depth 24, and all 16 agree through
depth 22. The only remaining difference is the King's Gambit at depth
23, where the learning engine scores +72 centipawns in 3,516,199 nodes
and the reference scores +77 in 3,919,183 nodes.

## Lesson 156 — Can a null-move search change ProbCut's table slot?

At depth 23 in the King's Gambit (`1.e4 e5 2.f4`), both engines agreed
through depth 22 at **2,936,639 nodes**. At depth 23, our engine scored
+72 centipawns in 3,516,199 nodes while the reference scored +77 in
3,919,183. The first differing node was inside the opening root move
`2...exf4` and its first reply `3.Nc3`.

Along `2...exf4 3.Nc3 Nc6 4.d4 Qh4+ 5.Ke2 g5 6.Nf3 Qh5 7.Ke1 d6 8.h4 h6
9.Bd3`, Black reaches ply 14 at depth nine with window `[72, 73]`. A
table lookup finds this board in group **3161** (tag `8704`) with a
depth-six lower bound of 158. Before ProbCut can run, Black tries a
null-move pass. Inside that search (`d4d5`, `c6e5`, `f3e5`, `d6e5`,
`d1h5`), a ply-20 quiescence visit hashes into the same table group
(tag `34c9`) and overwrites ply 14's slot.

| Node counter | What the parent sees in group 3161 |
| ---: | --- |
| 3,001,384 | Tag `8704`, score 158, lower bound, depth 6. Black starts a null-move search. |
| 3,001,400 | Tag `34c9`, score −1864, upper bound, depth −1. The null-move search fails low and returns to ply 14. |

Ply 14 now reaches ProbCut with target 160 and required table depth
`depth - 3` (six). A table entry with depth at least six and score
below 160 normally lets the engine skip ProbCut. Our old code checked
the saved depth of six from node 3,001,384, skipped ProbCut, and
played `e8d8` at node **3,001,401**. The reference read the live
slot's depth (−1), saw that it was too shallow to suppress ProbCut,
and tried the ProbCut capture `g5h4` at node **3,001,401** before
playing `e8d8` at **3,001,402**.

`probcut_skipped_by_table` now splits the two parts of `TableProbe`
the same way `singular_search_target` did in Lesson 153: the live slot
supplies the current depth, while the saved copy supplies the initial
lookup's bound and score. `test_probcut_live_slot` reproduces the
group-3161 replacement with the two actual boards and checks both
halves of that decision.

With this change, the King's Gambit finishes depth 23 at **+77
centipawns and 3,919,183 nodes** and matches every iteration through
depth 24. To repeat the comparison using the compiler setup from
Lesson 150, run:

```powershell
gcc -std=c11 -O2 -DMAX_SEARCH_DEPTH=24 main.c -o build\lesson156-deep.exe -lm
.\.venv\Scripts\python.exe -B tests\compare_fixed_depth.py build\lesson156-deep.exe --position "King's Gambit" --sweep --max-depth 24 --strict
```

Across all 16 positions, **384 of 384 iterations match**. Every
position in the suite now matches the native reference through depth
24 in score, bound, selective depth, principal variation, node count,
and best move.

## Build and try it

From the project root in PowerShell, using MSYS2 UCRT64 GCC:

```powershell
New-Item -ItemType Directory -Force build | Out-Null
$env:PATH = 'C:\msys64\ucrt64\bin;' + $env:PATH
& C:\msys64\ucrt64\bin\gcc.exe -std=c11 -Wall -Wextra -Wpedantic -O0 -g main.c -o build\learning-chess.exe
.\build\learning-chess.exe
```

Enter `uci`, `isready`, and `quit`, each on its own line. The replies should be:

```text
id name Learning Chess
id author Learning Chess contributors
uciok
readyok
```

The C source uses only the standard library. On a system with GCC available as
`gcc`, the equivalent build command is:

```sh
mkdir -p build
gcc -std=c11 -Wall -Wextra -Wpedantic -O0 -g main.c -o build/learning-chess -lm
```

## Test

The tests use Python's standard library; no packages need to be installed.
After compiling, run:

```powershell
.\.venv\Scripts\python.exe tests\test_uci.py build\learning-chess.exe
```

The standard comparison starts fresh engines at each of 13 depths for
each of 16 positions. It checks the final best move, score, principal
variation, and node count. The runner uses the native executable in
`build/minifish-reference` (with `.exe` on Windows). On Windows it
also looks for the bundled `minifish-reference-2026-11-05/bin/minifish.exe`.
Use `--reference PATH` to select another executable or a Python entry point.

```powershell
.\.venv\Scripts\python.exe -B tests\compare_fixed_depth.py build\learning-chess.exe --strict
```

On other systems, use `python3 tests/test_uci.py build/learning-chess`.
Also build and run the focused search checks with the same compiler:

```powershell
& C:\msys64\ucrt64\bin\gcc.exe -std=c11 -Wall -Wextra -Wpedantic -O0 -g tests\test_search.c -o build\test-search.exe
.\build\test-search.exe
```

On other systems, use:

```sh
gcc -std=c11 -Wall -Wextra -Wpedantic -O0 -g tests/test_search.c -o build/test-search -lm
./build/test-search
```

The C test file includes `main.c`, temporarily renaming its `main` function
so the tests can supply their own entry point and call the internal search.
It uses standard C assertions; compile it without `NDEBUG` so checks run.

The Python tests talk to a running process through pipes, checking that replies arrive
before input closes. They also check whitespace, unknown commands, oversized
lines, `quit`, and end of input. The board test checks every displayed rank,
piece, and coordinate label, then repeats the display to check that inspection
leaves the position unchanged. FEN tests cover every position field, resetting
the position, en passant without a capturer, counter limits, and rejection of
malformed input without changing the current state.
Attack tests check every target square for isolated pieces of both colors,
central and edge positions, blockers in all eight sliding directions, knight
jumps, pinned pieces, and command validation. Some fixtures intentionally omit
kings to isolate a single piece's geometry; they are not complete legal games.
Check tests cover both colors, each attacking piece, blockers, pinned attackers,
adjacent kings, missing or duplicate kings, and inspection without changing
the position.
Move-generation tests cover both sides, ordinary piece patterns, captures,
pins, check evasions, king safety after captures, and inspection without
changing any position fields. They also check missing kings. Pawn tests cover
both colors, blocked advances, starting
ranks, captures, board edges, pins, and check evasions. Promotion tests cover
every choice for both colors, forward and
capture promotions, blockers, king safety, move suffixes, and preservation of
the original position. The starting-position test continues to expect 20 moves.
En passant tests cover both colors, both capture directions, edge files,
inconsistent FEN targets, discovered rook and bishop attacks, check evasions,
and preservation of the original position.
Castling tests cover both sides and colors, individual rights, home-piece
placement, every intervening square, attacks along the king's path, attacked
rooks, and preservation of the position.
Move-application tests cover opening sequences, both colors of every special
move, captures, castling-right loss, en passant expiry, clock updates, counter
limits, and rollback when a move in a sequence fails.
Perft tests cover the reference fixtures, depths 0 through 4 at the starting
position, terminal positions, counter independence, input validation, and
preservation of board state and en passant rights. Individual perft replies
have a longer test timeout than ordinary command replies.
Material tests cover balance, both score perspectives, captures, all promotion
choices, en passant, unchanged material after castling, and inspection without
changing the position. They also check that piece placement and unrelated
metadata do not affect this deliberately limited evaluator.
Search tests cover deterministic ties and node counts, both colors, captures,
a recapture visible only at depth two, promotions, en passant, mate at the
horizon, mate distance, terminal roots, validation, and position preservation.
