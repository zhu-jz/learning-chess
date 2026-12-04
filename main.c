#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nnue_weights.h"

enum Piece {
    EMPTY,
    WHITE_PAWN, WHITE_KNIGHT, WHITE_BISHOP, WHITE_ROOK, WHITE_QUEEN, WHITE_KING,
    BLACK_PAWN, BLACK_KNIGHT, BLACK_BISHOP, BLACK_ROOK, BLACK_QUEEN, BLACK_KING,
    PIECE_COUNT
};

enum Color { WHITE, BLACK };
enum CastlingRight { WHITE_KINGSIDE, WHITE_QUEENSIDE, BLACK_KINGSIDE, BLACK_QUEENSIDE };

/* Symbols follow the order of enum Piece. Uppercase pieces are White. */
static const char piece_symbols[] = ".PNBRQKpnbrqk";
static const char castling_symbols[] = "KQkq";

struct Position {
    /* Files run from a to h; ranks run from 1 to 8.
       Square = rank * 8 + file, with both rank and file counted from zero. */
    int board[64];
    int side_to_move;
    int castling[4];             /* One flag for each enum CastlingRight. */
    int en_passant_square;       /* -1 means there is no target square. */
    int halfmove_clock;          /* Plies since the last pawn move or capture. */
    int repetition_plies;        /* Known reversible plies since a pawn move, capture, or null move. */
    int fullmove_number;         /* Starts at 1; increases after Black moves. */
};

struct Move {
    int from;
    int to;
    int promotion;              /* Colored piece to place, or EMPTY for none. */
    int en_passant_capture_square; /* Captured pawn's square, or -1. */
    int rook_from;              /* Rook squares for castling, or -1. */
    int rook_to;
};

static const struct Move empty_move = { -1, -1, EMPTY, -1, -1, -1 };

/* Each pair of squares can produce at most four promotion choices. The
   generous bound also accommodates study positions with unusual piece counts. */
enum { MAX_MOVES = 64 * 64 * 4 };

/* Static NNUE scores stop at 31743. Leave room above them for mate distances. */
enum { MATE_SCORE = 32000, INFINITE_SCORE = 32001 };
/* A diagnostic build can search deeper than the public UCI limit. */
#ifndef MAX_SEARCH_DEPTH
#define MAX_SEARCH_DEPTH 13
#endif
/* Quiescence can follow checks beyond the requested depth. Bound recursion
   even when a long sequence does not repeat a position. */
enum { MAX_SEARCH_PLY = 128 };
/* The reference reserves two score bands near mate using this same limit. */
enum { TABLEBASE_LOSS = -MATE_SCORE + 2 * MAX_SEARCH_PLY, TABLE_MATE = MATE_SCORE - MAX_SEARCH_PLY };
enum { KNOWN_WIN = 10000 };

/* 100 game positions cover the reversible history before a fifty-move draw.
   Search appends at most MAX_SEARCH_PLY more positions to this same array. */
enum { GAME_HISTORY_SIZE = 100 };
struct PositionHistory {
    int count;
    struct Position positions[GAME_HISTORY_SIZE + MAX_SEARCH_PLY];
    int can_repeat[GAME_HISTORY_SIZE + MAX_SEARCH_PLY]; /* Eligible earlier matches. */
};

struct SearchResult {
    int score;
    int selective_depth; /* UCI depth saved with the selected root move. */
    int pv_length;
    /* Principal variation: the chosen move followed by the best replies. */
    struct Move pv[MAX_SEARCH_PLY];
};

/* The reference budgets 56 bytes for the table header and 44 per entry.
   Match its 1 MiB group count while keeping our C fields unpacked. */
enum {
    ENTRIES_PER_GROUP = 3,
    TABLE_GROUPS = (1024 * 1024 - 56) / (ENTRIES_PER_GROUP * 44)
};
enum { TABLE_GENERATIONS = 32 };
enum ScoreBound { BOUND_NONE, BOUND_UPPER, BOUND_LOWER, BOUND_EXACT };

enum { NO_STATIC_EVAL = MATE_SCORE + 2, EVAL_ONLY_DEPTH = -6 };

struct TranspositionEntry {
    int occupied;
    uint16_t key_tag;        /* Low 16 bits of the search key. */
    int generation;          /* Search that last saved or found this entry. */
    struct Move move;        /* from == -1 until a move raises alpha. */
    int static_eval;         /* Before history correction, or NO_STATIC_EVAL. */
    int score;               /* Side-to-move score, with mate distance from this board. */
    int depth;               /* Remaining depth at this visit. */
    int pv;                  /* This position was marked as part of a principal variation. */
    enum ScoreBound bound;   /* BOUND_NONE until there is a searched score. */
};

struct TableGroup {
    struct TranspositionEntry entries[ENTRIES_PER_GROUP];
};

struct SearchTable {
    struct TableGroup groups[TABLE_GROUPS];
    int generation;
};

struct TableProbe {
    struct TranspositionEntry *slot;  /* Selected table slot, shared with later probes. */
    struct TranspositionEntry saved;  /* Copy of the hit, empty on a miss. */
    uint16_t key_tag;
    int generation;
};

struct CorrectionHistory {
    signed char pawn[16384];
    short minor[16384];
    short non_pawn[2][8192]; /* Color of the pieces, then their squares. */
};

struct CorrectionIndex {
    int pawn;
    int minor;
    int non_pawn[2];
};

struct RootMove {
    struct Move move;
    int score;           /* Most recent attempt that searched this move. */
    int previous_score;  /* Snapshot taken at the start of this depth. */
    int average;         /* Centers the next iteration's window. */
};

struct SearchStats {
    unsigned long long nodes; /* Moves played by search during this go command. */
    int deepest_pv_ply;       /* Deepest positive-depth PV node this iteration. */
    struct SearchTable *table;
    struct CorrectionHistory *corrections; /* One history for each side to move. */
    int pv_at_ply[MAX_SEARCH_PLY + 1];
    int multiple_extensions_at_ply[MAX_SEARCH_PLY + 1];
    int table_hit_at_ply[MAX_SEARCH_PLY]; /* Most recent probe, including same-ply verification. */
    const struct Move *excluded_at_ply[MAX_SEARCH_PLY]; /* A verification search skips this move here. */
    int move_stat_at_ply[MAX_SEARCH_PLY]; /* History score of the move played here. */
    int move_number_at_ply[MAX_SEARCH_PLY];
    int in_check_at_ply[MAX_SEARCH_PLY];
    int cutoffs_at_ply[MAX_SEARCH_PLY + 2];
    int root_depth;  /* Requested iteration depth, including during a shallower retry. */
    int min_null_ply; /* Earliest ply allowed to pass during verification. Zero outside verification. */
    int root_window; /* Width at the start of this aspiration attempt. */
    int root_optimism;        /* Opposite sides use opposite signs. */
    int static_eval_at_ply[MAX_SEARCH_PLY]; /* Evaluations on the current path. */
    struct RootMove *root_moves;
    int root_count;
};

/* One row answers: after this particular move, which replies worked? */
struct ReplyHistory {
    signed char score[PIECE_COUNT][64]; /* Reply piece and destination. */
};

struct MoveHints {
    struct ReplyHistory continuation[PIECE_COUNT][64]; /* Previous mover and destination. */
    struct ReplyHistory *replies_at_ply[MAX_SEARCH_PLY + 1];
    struct Move killers[MAX_SEARCH_PLY][2]; /* Most recent quiet best moves at this ply. */
    struct Move countermove[PIECE_COUNT][64]; /* Previous piece and destination. */
    signed char quiet_history[2][64][64]; /* Color, starting square, destination. */
    signed char *noncapture_history[MAX_SEARCH_PLY]; /* Entry for the move played at this ply. */
    int penalize_if_refuted[MAX_SEARCH_PLY];
    int capture_history[PIECE_COUNT][64][WHITE_KING + 1]; /* Mover, destination, victim type. */
};

static void remember_position(struct PositionHistory *history, const struct Position *position)
{
    /* No earlier position can recur after a pawn move or capture. */
    if (position->halfmove_clock == 0)
        history->count = 0;
    if (history->count == GAME_HISTORY_SIZE) {
        for (int i = 1; i < history->count; i++)
            history->positions[i - 1] = history->positions[i];
        history->count--;
    }
    history->positions[history->count] = *position;
    /* Search prepares these flags anew; game input only records positions. */
    history->can_repeat[history->count] = 0;
    history->count++;
}

static void set_start_position(struct Position *position)
{
    const int white_back_rank[8] = {
        WHITE_ROOK, WHITE_KNIGHT, WHITE_BISHOP, WHITE_QUEEN,
        WHITE_KING, WHITE_BISHOP, WHITE_KNIGHT, WHITE_ROOK
    };
    const int black_back_rank[8] = {
        BLACK_ROOK, BLACK_KNIGHT, BLACK_BISHOP, BLACK_QUEEN,
        BLACK_KING, BLACK_BISHOP, BLACK_KNIGHT, BLACK_ROOK
    };

    for (int square = 0; square < 64; square++)
        position->board[square] = EMPTY;

    for (int file = 0; file < 8; file++) {
        position->board[0 * 8 + file] = white_back_rank[file];
        position->board[1 * 8 + file] = WHITE_PAWN;
        position->board[6 * 8 + file] = BLACK_PAWN;
        position->board[7 * 8 + file] = black_back_rank[file];
    }

    position->side_to_move = WHITE;
    for (int right = 0; right < 4; right++)
        position->castling[right] = 1;
    position->en_passant_square = -1;
    position->halfmove_clock = 0;
    position->repetition_plies = 0;
    position->fullmove_number = 1;
}

static int read_pieces(struct Position *position, const char *text)
{
    int rank = 7;
    int file = 0;

    for (int square = 0; square < 64; square++)
        position->board[square] = EMPTY;

    for (int i = 0; text[i] != '\0'; i++) {
        char symbol = text[i];

        if (symbol == '/') {
            if (file != 8 || rank == 0)
                return 0;
            rank--;
            file = 0;
        } else if (symbol >= '1' && symbol <= '8') {
            if (i > 0 && text[i - 1] >= '1' && text[i - 1] <= '8')
                return 0;
            file += symbol - '0';
            if (file > 8)
                return 0;
        } else {
            int piece;
            for (piece = WHITE_PAWN; piece <= BLACK_KING; piece++) {
                if (piece_symbols[piece] == symbol)
                    break;
            }
            if (piece > BLACK_KING || file >= 8)
                return 0;
            position->board[rank * 8 + file] = piece;
            file++;
        }
    }

    return rank == 0 && file == 8;
}

static int read_number(const char *text, int *result)
{
    int number = 0;

    if (text[0] == '\0')
        return 0;
    for (int i = 0; text[i] != '\0'; i++) {
        if (text[i] < '0' || text[i] > '9')
            return 0;
        int digit = text[i] - '0';
        /* Check before multiplying: overflowing a signed int is not safe C. */
        if (number > (INT_MAX - digit) / 10)
            return 0;
        number = number * 10 + digit;
    }
    *result = number;
    return 1;
}

/* The caller supplies all six fields and a temporary position to fill. */
static int read_fen(struct Position *position, char *fields[6])
{
    if (!read_pieces(position, fields[0]))
        return 0;

    if (strcmp(fields[1], "w") == 0)
        position->side_to_move = WHITE;
    else if (strcmp(fields[1], "b") == 0)
        position->side_to_move = BLACK;
    else
        return 0;

    for (int right = 0; right < 4; right++)
        position->castling[right] = 0;
    if (strcmp(fields[2], "-") != 0) {
        int right = 0;
        for (int i = 0; fields[2][i] != '\0'; i++) {
            /* Advancing only forwards enforces KQkq order and no duplicates. */
            while (right < 4 && castling_symbols[right] != fields[2][i])
                right++;
            if (right == 4)
                return 0;
            position->castling[right] = 1;
            right++;
        }
    }

    position->en_passant_square = -1;
    if (strcmp(fields[3], "-") != 0) {
        const char *square = fields[3];
        if (strlen(square) != 2 || square[0] < 'a' || square[0] > 'h')
            return 0;
        if (position->side_to_move == WHITE && square[1] != '6')
            return 0;
        if (position->side_to_move == BLACK && square[1] != '3')
            return 0;
        position->en_passant_square = (square[1] - '1') * 8 + square[0] - 'a';
    }

    if (!read_number(fields[4], &position->halfmove_clock))
        return 0;
    if (!read_number(fields[5], &position->fullmove_number))
        return 0;
    position->repetition_plies = 0; /* A FEN supplies no earlier boards. */
    return position->fullmove_number >= 1;
}

/* Defined after the move generator, which supplies the legal choices. */
static int play_uci_move(struct Position *position, const char *text);

/* Continue tokenizing the line after the main loop has read "position". */
static void read_position_command(struct Position *position, struct PositionHistory *history)
{
    struct Position next;
    struct PositionHistory next_history;
    next_history.count = 0;
    char *kind = strtok(NULL, " \t\r");

    if (kind == NULL) {
        puts("info string Invalid position command");
        return;
    }
    if (strcmp(kind, "startpos") == 0) {
        set_start_position(&next);
    } else if (strcmp(kind, "fen") == 0) {
        char *fields[6];
        for (int i = 0; i < 6; i++) {
            fields[i] = strtok(NULL, " \t\r");
            if (fields[i] == NULL) {
                puts("info string Invalid position command");
                return;
            }
        }
        if (!read_fen(&next, fields)) {
            puts("info string Invalid position command");
            return;
        }
    } else {
        puts("info string Invalid position command");
        return;
    }

    remember_position(&next_history, &next);
    char *extra = strtok(NULL, " \t\r");
    if (extra != NULL) {
        if (strcmp(extra, "moves") != 0) {
            puts("info string Invalid position command");
            return;
        }
        char *text;
        while ((text = strtok(NULL, " \t\r")) != NULL) {
            if (!play_uci_move(&next, text)) {
                printf("info string Cannot play move %s\n", text);
                return;
            }
            remember_position(&next_history, &next);
        }
    }

    /* Replace both position and history only after the whole command succeeds. */
    *position = next;
    *history = next_history;
}

/* Empty squares have no color. */
static int piece_color(int piece)
{
    if (piece == EMPTY)
        return -1;
    if (piece <= WHITE_KING)
        return WHITE;
    return BLACK;
}

/* Use the white piece codes as color-independent types; EMPTY stays zero. */
static int piece_type(int piece)
{
    if (piece >= BLACK_PAWN)
        return piece - (BLACK_PAWN - WHITE_PAWN);
    return piece;
}

/* Teaching values in centipawns: one pawn is worth 100. Kings do not have a
   material price; search will handle checkmate separately from evaluation. */
static int piece_value(int piece)
{
    if (piece == WHITE_PAWN || piece == BLACK_PAWN)
        return 100;
    if (piece == WHITE_KNIGHT || piece == BLACK_KNIGHT)
        return 300;
    if (piece == WHITE_BISHOP || piece == BLACK_BISHOP)
        return 300;
    if (piece == WHITE_ROOK || piece == BLACK_ROOK)
        return 500;
    if (piece == WHITE_QUEEN || piece == BLACK_QUEEN)
        return 900;
    return 0;
}

/* Positive means a material advantage for the side whose turn it is. */
static int material_score(const struct Position *position)
{
    int score = 0;
    for (int square = 0; square < 64; square++) {
        int piece = position->board[square];
        if (piece_color(piece) == WHITE)
            score += piece_value(piece);
        else if (piece_color(piece) == BLACK)
            score -= piece_value(piece);
    }
    if (position->side_to_move == BLACK)
        score = -score;
    return score;
}

/* Each occupied square selects one of 768 rows of NNUE weights.
   Orient the board using the king of the player whose view we are building. */
static int nnue_input_index(int piece, int square, int perspective, int king_square)
{
    int rank = square / 8;
    int file = square % 8;
    if (perspective == BLACK)
        rank = 7 - rank;
    if (king_square % 8 >= 4)
        file = 7 - file;

    /* Six groups for our pieces, then six for the opponent's pieces.
       Within each color they run from pawn through king. */
    int group = piece_type(piece) - WHITE_PAWN;
    if (piece_color(piece) != perspective)
        group += 6;
    return group * 64 + rank * 8 + file;
}

/* Each column starts with its bias. Every piece contributes one weight
   to that column, using the row selected for this player's view. */
static void build_nnue_accumulator(const struct Position *position, int perspective,
                                   int king_square, int values[NNUE_WIDTH])
{
    for (int column = 0; column < NNUE_WIDTH; column++)
        values[column] = nnue_biases[column];

    for (int square = 0; square < 64; square++) {
        int piece = position->board[square];
        if (piece == EMPTY)
            continue;
        int row = nnue_input_index(piece, square, perspective, king_square);
        for (int column = 0; column < NNUE_WIDTH; column++)
            values[column] += nnue_input_weights[row][column];
    }
}

/* Each entry contributes its clipped value squared, times its output weight. */
static long long nnue_weighted_sum(const int values[], const short weights[])
{
    long long sum = 0;
    for (int column = 0; column < NNUE_WIDTH; column++) {
        long long value = values[column];
        if (value < 0)
            value = 0;
        if (value > NNUE_QA)
            value = NNUE_QA;
        sum += value * value * weights[column];
    }
    return sum;
}

static int nnue_raw_score(const int to_move[], const int opponent[])
{
    long long sum = nnue_weighted_sum(to_move, nnue_to_move_weights)
                  + nnue_weighted_sum(opponent, nnue_opponent_weights);
    /* Both integer divisions truncate toward zero. Keep the first division
       before the bias and the final rescaling to match the trained network. */
    long long biased = sum / NNUE_QA + nnue_output_bias;
    return (int)(biased * NNUE_SCORE_SCALE / (NNUE_QA * NNUE_QB));
}

static int exchange_price(int piece)
{
    /* Reference units. A king is tried last but has no material price. */
    static const int prices[] = { 0, 208, 781, 825, 1276, 2538, 0 };
    return prices[piece_type(piece)];
}

/* The scale depends on the material still on the board for both sides. */
static int nnue_material(const struct Position *position)
{
    int pawns = 0;
    int non_pawn[2] = { 0, 0 };
    for (int square = 0; square < 64; square++) {
        int piece = position->board[square];
        if (piece_type(piece) == WHITE_PAWN)
            pawns++;
        else if (piece != EMPTY)
            non_pawn[piece_color(piece)] += exchange_price(piece);
    }
    /* The reference stores White's total in the low 16 bits. Only an
       artificial FEN can carry a unit into Black's total. */
    int white = non_pawn[WHITE] % 65536;
    int black = non_pawn[BLACK] + non_pawn[WHITE] / 65536;
    return 592 * pawns + white + black;
}

static int clamp_score(long long value, int low, int high)
{
    if (value < low)
        return low;
    if (value > high)
        return high;
    return (int)value;
}

static int adjusted_nnue_score(const struct Position *position, int raw, int optimism)
{
    int material = nnue_material(position);
    long long score = ((long long)raw * (77045 + material)
                     + (long long)optimism * (7446 + material)) / 88903;
    /* Round the deduction toward zero before subtracting it. */
    score -= score * position->halfmove_clock / 256;
    /* The reference reserves higher magnitudes for tablebase and mate scores. */
    const int limit = -TABLEBASE_LOSS - 1;
    return clamp_score(score, -limit, limit);
}

/* Test the piece's attack pattern, without considering its own king's safety.
   Both squares must be valid board indices. The target may be occupied by
   either color: a piece also defends a square occupied by a friendly piece. */
static int piece_attacks_square(const struct Position *position, int from, int to)
{
    int piece = position->board[from];
    int file_difference = to % 8 - from % 8;
    int rank_difference = to / 8 - from / 8;
    int file_distance = abs(file_difference);
    int rank_distance = abs(rank_difference);

    if (piece == EMPTY || from == to)
        return 0;

    /* Pawns attack diagonally, even when the target square is empty. */
    if (piece == WHITE_PAWN)
        return file_distance == 1 && rank_difference == 1;
    if (piece == BLACK_PAWN)
        return file_distance == 1 && rank_difference == -1;

    if (piece == WHITE_KNIGHT || piece == BLACK_KNIGHT)
        return (file_distance == 1 && rank_distance == 2)
            || (file_distance == 2 && rank_distance == 1);

    if (piece == WHITE_KING || piece == BLACK_KING)
        return file_distance <= 1 && rank_distance <= 1;

    if (piece == WHITE_BISHOP || piece == BLACK_BISHOP) {
        if (file_distance != rank_distance)
            return 0;
    } else if (piece == WHITE_ROOK || piece == BLACK_ROOK) {
        if (file_difference != 0 && rank_difference != 0)
            return 0;
    } else if (piece == WHITE_QUEEN || piece == BLACK_QUEEN) {
        if (file_difference != 0 && rank_difference != 0
            && file_distance != rank_distance)
            return 0;
    } else {
        return 0;
    }

    /* The target is on a sliding piece's line. Walk towards it, stopping
       before the target: only intervening pieces block the attack. */
    int file_step = 0;
    int rank_step = 0;
    if (file_difference > 0)
        file_step = 1;
    if (file_difference < 0)
        file_step = -1;
    if (rank_difference > 0)
        rank_step = 1;
    if (rank_difference < 0)
        rank_step = -1;

    int file = from % 8 + file_step;
    int rank = from / 8 + rank_step;
    while (rank * 8 + file != to) {
        if (position->board[rank * 8 + file] != EMPTY)
            return 0;
        file += file_step;
        rank += rank_step;
    }
    return 1;
}

static int is_square_attacked(const struct Position *position, int square, int by_color)
{
    for (int from = 0; from < 64; from++) {
        if (piece_color(position->board[from]) == by_color
            && piece_attacks_square(position, from, square))
            return 1;
    }
    return 0;
}

/* Return -1 unless there is exactly one king of the requested color. */
static int find_king(const struct Position *position, int color)
{
    int king;
    if (color == WHITE)
        king = WHITE_KING;
    else
        king = BLACK_KING;

    int king_square = -1;
    for (int square = 0; square < 64; square++) {
        if (position->board[square] == king) {
            if (king_square != -1)
                return -1;
            king_square = square;
        }
    }
    return king_square;
}

static int position_raw_score(const struct Position *position)
{
    int side = position->side_to_move;
    int ours[NNUE_WIDTH], theirs[NNUE_WIDTH];
    build_nnue_accumulator(position, side, find_king(position, side), ours);
    build_nnue_accumulator(position, 1 - side, find_king(position, 1 - side), theirs);
    return nnue_raw_score(ours, theirs);
}

static int search_leaf_score(const struct Position *position, int optimism)
{
#ifdef TEST_MATERIAL_LEAVES
    /* The focused search tests use predictable scores to exercise cutoffs. */
    (void)optimism;
    return material_score(position);
#else
    return adjusted_nnue_score(position, position_raw_score(position), optimism);
#endif
}

static void read_eval_command(const struct Position *position)
{
    char *argument = strtok(NULL, " \t\r");
    if (argument == NULL) {
        printf("info string eval material cp %d\n", material_score(position));
        return;
    }
    int show_inputs = strcmp(argument, "inputs") == 0;
    int show_accumulators = strcmp(argument, "accumulators") == 0;
    int show_static = strcmp(argument, "static") == 0;
    if (!show_inputs && !show_accumulators && !show_static && strcmp(argument, "raw") != 0) {
        puts("info string Invalid eval command");
        return;
    }
    int optimism = 0;
    char *number = strtok(NULL, " \t\r");
    if (number != NULL) {
        char *end;
        long n = strtol(number, &end, 10);
        /* Search's optimism formula always has magnitude below 137. */
        if (!show_static || end == number || *end != '\0' || n <= -137 || n >= 137
            || strtok(NULL, " \t\r") != NULL) {
            puts("info string Invalid eval command");
            return;
        }
        optimism = (int)n;
    }

    int white_king = find_king(position, WHITE);
    int black_king = find_king(position, BLACK);
    if (white_king == -1 || black_king == -1) {
        puts("info string Cannot map NNUE inputs: expected exactly one king of each color");
        return;
    }
    if (show_inputs) {
        for (int square = 0; square < 64; square++) {
            int piece = position->board[square];
            if (piece != EMPTY) {
                printf("info string input %c%c %c white %d black %d\n",
                       'a' + square % 8, '1' + square / 8, piece_symbols[piece],
                       nnue_input_index(piece, square, WHITE, white_king),
                       nnue_input_index(piece, square, BLACK, black_king));
            }
        }
        return;
    }

    if (show_accumulators) {
        int values[2][NNUE_WIDTH];
        build_nnue_accumulator(position, WHITE, white_king, values[WHITE]);
        build_nnue_accumulator(position, BLACK, black_king, values[BLACK]);
        for (int view = WHITE; view <= BLACK; view++) {
            printf("info string accumulator %s", view == WHITE ? "white" : "black");
            for (int column = 0; column < NNUE_WIDTH; column++)
                printf(" %d", values[view][column]);
            putchar('\n');
        }
        return;
    }
    int score = position_raw_score(position);
    if (show_static)
        score = adjusted_nnue_score(position, score, optimism);
    printf("info string eval %s %d\n", argument, score);
}

/* Return 1 for check, 0 for no check, or -1 for a missing or duplicate king.
   The caller must handle -1 separately rather than treating it as true. */
static int is_in_check(const struct Position *position, int color)
{
    int king_square = find_king(position, color);
    if (king_square == -1)
        return -1;

    int opponent;
    if (color == WHITE)
        opponent = BLACK;
    else
        opponent = WHITE;
    return is_square_attacked(position, king_square, opponent);
}

/* Change only piece placement. Move must come from the generator. */
static void move_pieces(struct Position *position, struct Move move)
{
    position->board[move.to] = position->board[move.from];
    position->board[move.from] = EMPTY;
    if (move.en_passant_capture_square != -1)
        position->board[move.en_passant_capture_square] = EMPTY;
    if (move.promotion != EMPTY)
        position->board[move.to] = move.promotion;
    if (move.rook_from != -1) {
        position->board[move.rook_to] = position->board[move.rook_from];
        position->board[move.rook_from] = EMPTY;
    }
}

/* Only piece placement matters here; turn and other metadata stay unchanged. */
static int move_keeps_king_safe(const struct Position *position, struct Move move)
{
    if (move.rook_from >= 0) {
        /* The king crosses the rook's destination before the rook moves. */
        struct Position crossing = *position;
        crossing.board[move.from] = EMPTY;
        crossing.board[move.rook_to] = position->board[move.from];
        if (is_square_attacked(&crossing, move.rook_to, 1 - position->side_to_move))
            return 0;
    }
    struct Position next = *position;
    move_pieces(&next, move);
    return is_in_check(&next, position->side_to_move) == 0;
}

static void remove_rook_castling_right(struct Position *position, int piece, int square)
{
    if (piece == WHITE_ROOK) {
        if (square == 0)
            position->castling[WHITE_QUEENSIDE] = 0;
        if (square == 7)
            position->castling[WHITE_KINGSIDE] = 0;
    } else if (piece == BLACK_ROOK) {
        if (square == 56)
            position->castling[BLACK_QUEENSIDE] = 0;
        if (square == 63)
            position->castling[BLACK_KINGSIDE] = 0;
    }
}

/* Apply a generated legal move. Refuse an overflowing counter before changing
   anything; the FEN reader permits counters all the way up to INT_MAX. */
static int apply_move(struct Position *position, struct Move move)
{
    int piece = position->board[move.from];
    int captured = position->board[move.to];
    int pawn_move = piece == WHITE_PAWN || piece == BLACK_PAWN;
    int capture = captured != EMPTY || move.en_passant_capture_square != -1;
    if (!pawn_move && !capture && position->halfmove_clock == INT_MAX)
        return 0;
    if (position->side_to_move == BLACK && position->fullmove_number == INT_MAX)
        return 0;

    if (piece == WHITE_KING) {
        position->castling[WHITE_KINGSIDE] = 0;
        position->castling[WHITE_QUEENSIDE] = 0;
    } else if (piece == BLACK_KING) {
        position->castling[BLACK_KINGSIDE] = 0;
        position->castling[BLACK_QUEENSIDE] = 0;
    }
    remove_rook_castling_right(position, piece, move.from);
    remove_rook_castling_right(position, captured, move.to);

    move_pieces(position, move);
    position->en_passant_square = -1;
    if (pawn_move && abs(move.to - move.from) == 16)
        position->en_passant_square = (move.from + move.to) / 2;

    if (pawn_move || capture) {
        position->halfmove_clock = 0;
        position->repetition_plies = 0;
    } else {
        position->halfmove_clock++;
        /* At 100 plies the fifty-move rule already settles a search draw. */
        if (position->repetition_plies < GAME_HISTORY_SIZE)
            position->repetition_plies++;
    }

    if (position->side_to_move == WHITE) {
        position->side_to_move = BLACK;
    } else {
        position->fullmove_number++;
        position->side_to_move = WHITE;
    }
    return 1;
}

/* The caller has already excluded friendly targets and king captures.
   Unlike attacks, pawn moves include forward advances into empty squares. */
static int pawn_can_move(const struct Position *position, int from, int to)
{
    int from_rank = from / 8;
    int to_rank = to / 8;
    int direction;
    int starting_rank;
    if (position->board[from] == WHITE_PAWN) {
        direction = 1;
        starting_rank = 1;
    } else {
        direction = -1;
        starting_rank = 6;
    }

    /* A pawn already on an end rank is an invalid study-position piece. */
    if (from_rank == 0 || from_rank == 7)
        return 0;

    int target = position->board[to];
    if (from % 8 != to % 8)
        return target != EMPTY && piece_attacks_square(position, from, to);

    if (target != EMPTY)
        return 0;
    if (to_rank - from_rank == direction)
        return 1;
    if (from_rank == starting_rank && to_rank - from_rank == 2 * direction)
        return position->board[from + direction * 8] == EMPTY;
    return 0;
}

/* Return the captured pawn's square, or -1 if this is not an en passant move.
   The FEN target alone is not enough: the board must support the capture. */
static int find_en_passant_capture(const struct Position *position, int from, int to)
{
    if (to != position->en_passant_square || position->board[to] != EMPTY)
        return -1;

    int piece = position->board[from];
    int captured_square;
    int captured_pawn;
    if (piece == WHITE_PAWN) {
        if (from / 8 != 4 || to / 8 != 5)
            return -1;
        captured_square = to - 8;
        captured_pawn = BLACK_PAWN;
    } else if (piece == BLACK_PAWN) {
        if (from / 8 != 3 || to / 8 != 2)
            return -1;
        captured_square = to + 8;
        captured_pawn = WHITE_PAWN;
    } else {
        return -1;
    }

    if (!piece_attacks_square(position, from, to))
        return -1;
    if (position->board[captured_square] != captured_pawn)
        return -1;
    return captured_square;
}

/* Prepare castling when the path is empty and the king starts out of check.
   The legality test checks the crossing square and the final board. */
static int prepare_castling_move(const struct Position *position, struct Move *move)
{
    int home_rank;
    int rook;
    int kingside_right;
    int queenside_right;
    int king = position->board[move->from];
    if (king == WHITE_KING) {
        home_rank = 0;
        rook = WHITE_ROOK;
        kingside_right = WHITE_KINGSIDE;
        queenside_right = WHITE_QUEENSIDE;
    } else if (king == BLACK_KING) {
        home_rank = 7;
        rook = BLACK_ROOK;
        kingside_right = BLACK_KINGSIDE;
        queenside_right = BLACK_QUEENSIDE;
    } else {
        return 0;
    }

    int home = home_rank * 8;
    if (move->from != home + 4)
        return 0;

    int right;
    int rook_from;
    int rook_to;
    int step;
    if (move->to == home + 6) {
        right = kingside_right;
        rook_from = home + 7;
        rook_to = home + 5;
        step = 1;
    } else if (move->to == home + 2) {
        right = queenside_right;
        rook_from = home;
        rook_to = home + 3;
        step = -1;
    } else {
        return 0;
    }

    if (!position->castling[right] || position->board[rook_from] != rook)
        return 0;
    /* Queenside also requires b1/b8 to be empty, though the king skips it. */
    for (int square = move->from + step; square != rook_from; square += step) {
        if (position->board[square] != EMPTY)
            return 0;
    }
    if (is_in_check(position, position->side_to_move) != 0)
        return 0;

    move->rook_from = rook_from;
    move->rook_to = rook_to;
    return 1;
}

/* The caller supplies room for MAX_MOVES entries. Return -1 if either color
   lacks exactly one king. This generator supports standard chess, not Chess960. */
static int collect_moves(const struct Position *position, struct Move moves[], int test_king_safety)
{
    const int white_promotions[4] = { WHITE_KNIGHT, WHITE_BISHOP, WHITE_ROOK, WHITE_QUEEN };
    const int black_promotions[4] = { BLACK_KNIGHT, BLACK_BISHOP, BLACK_ROOK, BLACK_QUEEN };

    if (find_king(position, WHITE) == -1 || find_king(position, BLACK) == -1)
        return -1;

    int count = 0;
    for (int from = 0; from < 64; from++) {
        int piece = position->board[from];
        if (piece_color(piece) != position->side_to_move)
            continue;
        for (int to = 0; to < 64; to++) {
            int target = position->board[to];
            if (piece_color(target) == position->side_to_move)
                continue;
            /* Kings are never captured; checkmate is determined from legal moves. */
            if (target == WHITE_KING || target == BLACK_KING)
                continue;
            struct Move move;
            move.from = from;
            move.to = to;
            move.promotion = EMPTY;
            move.en_passant_capture_square = -1;
            move.rook_from = -1;
            move.rook_to = -1;

            if (piece == WHITE_PAWN || piece == BLACK_PAWN) {
                move.en_passant_capture_square = find_en_passant_capture(position, from, to);
                if (!pawn_can_move(position, from, to) && move.en_passant_capture_square == -1)
                    continue;
            } else {
                if (!piece_attacks_square(position, from, to)) {
                    if (!prepare_castling_move(position, &move))
                        continue;
                }
            }

            if ((piece == WHITE_PAWN && to / 8 == 7)
                || (piece == BLACK_PAWN && to / 8 == 0)) {
                for (int choice = 0; choice < 4; choice++) {
                    if (piece == WHITE_PAWN)
                        move.promotion = white_promotions[choice];
                    else
                        move.promotion = black_promotions[choice];
                    if (!test_king_safety || move_keeps_king_safe(position, move)) {
                        moves[count] = move;
                        count++;
                    }
                }
                /* There is no fifth choice that leaves the piece a pawn. */
                continue;
            }

            if (!test_king_safety || move_keeps_king_safe(position, move)) {
                moves[count] = move;
                count++;
            }
        }
    }
    return count;
}

static int generate_moves(const struct Position *position, struct Move moves[])
{
    return collect_moves(position, moves, 1);
}

/* Six bytes hold four coordinate characters, an optional suffix, and NUL. */
static void move_to_string(struct Move move, char text[6])
{
    text[0] = 'a' + move.from % 8;
    text[1] = '1' + move.from / 8;
    text[2] = 'a' + move.to % 8;
    text[3] = '1' + move.to / 8;
    text[4] = '\0';
    if (move.promotion != EMPTY) {
        text[4] = (char)tolower(piece_symbols[move.promotion]);
        text[5] = '\0';
    }
}

/* Matching against generated moves also supplies promotion, rook, and en
   passant details, so the text parser does not need to reconstruct them. */
static int find_legal_move(const struct Position *position, const char *text, struct Move *move)
{
    if (strlen(text) != 4 && strlen(text) != 5)
        return 0;
    struct Move moves[MAX_MOVES];
    int count = generate_moves(position, moves);
    for (int i = 0; i < count; i++) {
        char candidate[6];
        move_to_string(moves[i], candidate);
        if (strcmp(text, candidate) == 0) {
            *move = moves[i];
            return 1;
        }
    }
    return 0;
}

static int play_uci_move(struct Position *position, const char *text)
{
    struct Move move;
    return find_legal_move(position, text, &move) && apply_move(position, move);
}

static void read_moves_command(const struct Position *position)
{
    if (strtok(NULL, " \t\r") != NULL) {
        puts("info string Invalid moves command");
        return;
    }

    struct Move moves[MAX_MOVES];
    int count = generate_moves(position, moves);
    if (count == -1) {
        puts("info string Cannot generate moves: expected exactly one king of each color");
        return;
    }

    printf("info string moves legal");
    for (int i = 0; i < count; i++) {
        char text[6];
        move_to_string(moves[i], text);
        printf(" %s", text);
    }
    putchar('\n');
}

/* Count sequences of exactly depth moves. Return zero on failure, without
   publishing a partial count. Every child starts as a copy of its parent. */
static int perft(const struct Position *position, int depth, unsigned long long *nodes)
{
    if (depth == 0) {
        *nodes = 1;
        return 1;
    }

    /* A large local array at every recursive level would exhaust the stack. */
    struct Move *moves = malloc(MAX_MOVES * sizeof(struct Move));
    if (moves == NULL)
        return 0;
    int count = generate_moves(position, moves);
    if (count == -1) {
        free(moves);
        return 0;
    }

    unsigned long long total = 0;
    for (int i = 0; i < count; i++) {
        struct Position child = *position;
        unsigned long long child_nodes;
        if (!apply_move(&child, moves[i]) || !perft(&child, depth - 1, &child_nodes)) {
            free(moves);
            return 0;
        }
        if (ULLONG_MAX - total < child_nodes) {
            free(moves);
            return 0;
        }
        total += child_nodes;
    }
    free(moves);
    *nodes = total;
    return 1;
}

static void read_perft_command(const struct Position *position)
{
    char *text = strtok(NULL, " \t\r");
    char *extra = strtok(NULL, " \t\r");
    int depth;
    if (text == NULL || extra != NULL || !read_number(text, &depth) || depth > 6) {
        puts("info string Invalid perft command");
        return;
    }
    if (find_king(position, WHITE) == -1 || find_king(position, BLACK) == -1) {
        puts("info string Cannot run perft: expected exactly one king of each color");
        return;
    }

    /* Perft ignores draw counters. Reset them on the copy so even a FEN with
       maximum counters can be traversed without overflowing apply_move. */
    struct Position root = *position;
    root.halfmove_clock = 0;
    root.fullmove_number = 1;
    unsigned long long nodes;
    if (!perft(&root, depth, &nodes)) {
        puts("info string Cannot complete perft");
        return;
    }
    printf("info string perft depth %d nodes %llu\n", depth, nodes);
}

/* Match the reference's en passant key: an attacking pawn is enough,
   including a pinned pawn. A target with no attacking pawn is ignored. */
static int repetition_ep_file(const struct Position *position)
{
    if (position->en_passant_square == -1)
        return -1;
    int pawn = position->side_to_move == WHITE ? WHITE_PAWN : BLACK_PAWN;
    for (int square = 0; square < 64; square++) {
        if (position->board[square] == pawn
            && piece_attacks_square(position, square, position->en_passant_square))
            return position->en_passant_square % 8;
    }
    return -1;
}

static uint64_t piece_square_key[PIECE_COUNT][64];
static uint64_t castling_key[16];
static uint64_t en_passant_key[8];
static uint64_t black_to_move_key;
static uint64_t no_pawns_key;

/* The shifts advance the generator. The product supplies the table value.
   Unsigned 64-bit arithmetic keeps the low 64 bits at each step. */
static uint64_t next_zobrist_key(uint64_t *state)
{
    uint64_t value = *state;
    value ^= value >> 12;
    value ^= value << 25;
    value ^= value >> 27;
    *state = value;
    return value * 2685821657736338717ULL;
}

static void init_position_keys(void)
{
    uint64_t state = 1070372;
    /* Our piece codes already run from White pawn to king, then Black
       pawn to king. The reference draws the numbers in this order. */
    for (int piece = WHITE_PAWN; piece <= BLACK_KING; piece++) {
        for (int square = 0; square < 64; square++)
            piece_square_key[piece][square] = next_zobrist_key(&state);
    }
    for (int file = 0; file < 8; file++)
        en_passant_key[file] = next_zobrist_key(&state);
    for (int rights = 0; rights < 16; rights++)
        castling_key[rights] = next_zobrist_key(&state);
    black_to_move_key = next_zobrist_key(&state);
    no_pawns_key = next_zobrist_key(&state);
}

static uint64_t position_key(const struct Position *position)
{
    /* K, Q, k and q have weights 1, 2, 4 and 8. Even no rights (index
       zero) contributes a generated number to the position key. */
    int rights = 0;
    for (int right = 0; right < 4; right++) {
        if (position->castling[right])
            rights += 1 << right;
    }
    uint64_t key = castling_key[rights];
    for (int square = 0; square < 64; square++) {
        int piece = position->board[square];
        if (piece != EMPTY)
            key ^= piece_square_key[piece][square];
    }
    if (position->side_to_move == BLACK)
        key ^= black_to_move_key;
    int file = repetition_ep_file(position);
    if (file >= 0)
        key ^= en_passant_key[file];
    return key;
}

static int same_repetition_rights(const struct Position *a, const struct Position *b)
{
    for (int right = 0; right < 4; right++) {
        if (a->castling[right] != b->castling[right])
            return 0;
    }
    /* Clocks do not change the position's repetition identity. */
    return repetition_ep_file(a) == repetition_ep_file(b);
}

static int same_repetition_position(const struct Position *a, const struct Position *b)
{
    if (a->side_to_move != b->side_to_move)
        return 0;
    for (int square = 0; square < 64; square++) {
        if (a->board[square] != b->board[square])
            return 0;
    }
    return same_repetition_rights(a, b);
}

static void prepare_repetition_history(struct PositionHistory *history)
{
    /* A game position, including the root, becomes eligible only if it
       already occurred earlier. This follows the reference's root setup. */
    for (int i = 0; i < history->count; i++) {
        history->can_repeat[i] = 0;
        for (int j = i - 4; j >= 0; j -= 2) {
            if (same_repetition_position(&history->positions[i], &history->positions[j])) {
                history->can_repeat[i] = 1;
                break;
            }
        }
    }
}

static int is_repetition(const struct Position *position, const struct PositionHistory *history)
{
    if (history == NULL)
        return 0;
    int current = history->count - 1;
    /* Four plies is the shortest return; step by two to keep the same side.
       A pawn move, capture, or search pass starts a new sequence. */
    for (int i = current - 4; i >= 0 && current - i <= position->repetition_plies; i -= 2) {
        if (history->can_repeat[i]
            && same_repetition_position(position, &history->positions[i]))
            return 1;
    }
    return 0;
}

/* Which piece could slide, step, or jump back to its earlier square?
   A reversible move leaves every other piece and both players' rights alone. */
static int cycle_piece(const struct Position *now, const struct Position *earlier)
{
    if (now->side_to_move == earlier->side_to_move || !same_repetition_rights(now, earlier))
        return EMPTY;
    int from = -1;
    int to = -1;
    for (int square = 0; square < 64; square++) {
        if (now->board[square] == earlier->board[square])
            continue;
        if (earlier->board[square] == EMPTY && from == -1)
            from = square;
        else if (now->board[square] == EMPTY && to == -1)
            to = square;
        else
            return EMPTY;
    }
    if (from == -1 || to == -1)
        return EMPTY;
    int piece = now->board[from];
    if (piece != earlier->board[to] || piece_type(piece) == WHITE_PAWN)
        return EMPTY;
    return piece_attacks_square(now, from, to) ? piece : EMPTY;
}

static int has_upcoming_repetition(const struct Position *position,
                                   const struct PositionHistory *history, int ply)
{
    if (history == NULL)
        return 0;
    int current = history->count - 1;
    for (int distance = 3; distance <= current && distance <= position->repetition_plies; distance += 2) {
        int earlier = current - distance;
        if (!history->can_repeat[earlier])
            continue;
        int piece = cycle_piece(position, &history->positions[earlier]);
        /* Within the search line either color signals a cycle. At or
           before the root, the side to move must own the returning piece. */
        if (piece != EMPTY && (distance < ply || piece_color(piece) == position->side_to_move))
            return 1;
    }
    return 0;
}

/* Immediate material gain is a guess about which moves to search first.
   It does not account for recaptures and never replaces the search score. */
static int move_priority(const struct Position *position, struct Move move)
{
    int captured = position->board[move.to];
    if (move.en_passant_capture_square != -1)
        captured = position->board[move.en_passant_capture_square];
    int priority = piece_value(captured);
    if (move.promotion != EMPTY)
        priority += piece_value(move.promotion) - piece_value(position->board[move.from]);
    return priority;
}

/* A king has no material price, but comes last when we
   choose between attackers. */
static int attacker_value(int piece)
{
    if (piece == WHITE_KING || piece == BLACK_KING)
        return INFINITE_SCORE;
    return piece_value(piece);
}

/* Look again after each capture: moving a piece can uncover a rook or
   bishop behind it. Scan order settles ties between equal-value attackers. */
static int cheapest_recapture(const struct Position *position, int target, struct Move *reply)
{
    int found = 0;
    int cheapest = 0;
    for (int from = 0; from < 64; from++) {
        int piece = position->board[from];
        if (piece_color(piece) != position->side_to_move)
            continue;
        int value = attacker_value(piece);
        if (found && value >= cheapest)
            continue;
        if (!piece_attacks_square(position, from, target))
            continue;

        struct Move move = { from, target, EMPTY, -1, -1, -1 };
        if (piece == WHITE_PAWN && target / 8 == 7)
            move.promotion = WHITE_QUEEN;
        if (piece == BLACK_PAWN && target / 8 == 0)
            move.promotion = BLACK_QUEEN;
        if (move_keeps_king_safe(position, move)) {
            *reply = move;
            cheapest = value;
            found = 1;
        }
    }
    return found;
}

/* The caller commits to this legal capture. The opponent may decline
   the reply. Every recursive call removes one more piece from the board. */
static int static_exchange(const struct Position *position, struct Move move)
{
    int gain = move_priority(position, move);
    struct Position next = *position;
    move_pieces(&next, move);
    next.side_to_move = 1 - position->side_to_move;

    struct Move reply;
    if (cheapest_recapture(&next, move.to, &reply)) {
        int reply_gain = static_exchange(&next, reply);
        if (reply_gain > 0)
            gain -= reply_gain;
    }
    return gain;
}

static void read_see_command(const struct Position *position)
{
    char *text = strtok(NULL, " \t\r");
    struct Move move;
    if (text == NULL || strtok(NULL, " \t\r") != NULL
        || !find_legal_move(position, text, &move)
        || (position->board[move.to] == EMPTY && move.en_passant_capture_square == -1)) {
        puts("info string Expected see followed by one legal capture");
        return;
    }
    printf("info string see cp %d\n", static_exchange(position, move));
}

struct ExchangePins {
    int pinned[64];
    int pinner[64];
};

/* The reference remembers pins from the starting board. Along a ray,
   enemy sliding pieces aimed at the king are potential pinners. Look
   through them: two rooks can pin the same piece from the same file. */
static void find_exchange_pins(const struct Position *position, int side,
                               struct ExchangePins *pins)
{
    int king = find_king(position, side);
    for (int dx = -1; dx <= 1; dx++) {
        for (int dy = -1; dy <= 1; dy++) {
            if (dx == 0 && dy == 0)
                continue;
            int blocker = -1;
            int x = king % 8 + dx;
            int y = king / 8 + dy;
            while (x >= 0 && x < 8 && y >= 0 && y < 8) {
                int square = y * 8 + x;
                int piece = position->board[square];
                int straight = dx == 0 || dy == 0;
                int slider = piece == WHITE_QUEEN || piece == BLACK_QUEEN
                    || (straight && (piece == WHITE_ROOK || piece == BLACK_ROOK))
                    || (!straight && (piece == WHITE_BISHOP || piece == BLACK_BISHOP));
                if (piece_color(piece) == 1 - side && slider) {
                    if (blocker != -1) {
                        pins->pinned[blocker] = 1;
                        pins->pinner[square] = 1;
                    }
                } else if (piece != EMPTY) {
                    if (piece_color(piece) != side || blocker != -1)
                        break;
                    blocker = square;
                }
                x += dx;
                y += dy;
            }
        }
    }
}

static int exchange_reply(const struct Position *remaining, const struct ExchangePins *pins,
                          int target, int side)
{
    /* While any original enemy pinner remains, the reference excludes
       all originally pinned attackers of this side. */
    int has_pinner = 0;
    for (int s = 0; s < 64; s++) {
        if (pins->pinner[s] && piece_color(remaining->board[s]) == 1 - side)
            has_pinner = 1;
    }
    int best = -1;
    for (int s = 0; s < 64; s++) {
        int piece = remaining->board[s];
        if (piece_color(piece) != side || (has_pinner && pins->pinned[s]))
            continue;
        /* Same-color piece codes already sort from pawn through king. */
        if ((best == -1 || piece < remaining->board[best])
            && piece_attacks_square(remaining, s, target))
            best = s;
    }
    if (best != -1 && (remaining->board[best] == WHITE_KING || remaining->board[best] == BLACK_KING)
        && is_square_attacked(remaining, target, 1 - side))
        return -1;
    return best;
}

/* Assume the first move is played. On an empty destination its gain starts
   at zero. The opponent can then take the moving piece if the exchange pays. */
static int exchange_reaches(const struct Position *position, struct Move move, int threshold)
{
    if (move.promotion != EMPTY || move.en_passant_capture_square != -1 || move.rook_from != -1)
        return threshold <= 0;
    int gain = exchange_price(position->board[move.to]);
    int price = exchange_price(position->board[move.from]);
    if (gain < threshold)
        return 0;
    if (gain - price >= threshold)
        return 1;

    struct ExchangePins pins = { { 0 }, { 0 } };
    find_exchange_pins(position, WHITE, &pins);
    find_exchange_pins(position, BLACK, &pins);
    struct Position remaining = *position;
    remaining.board[move.from] = EMPTY;
    remaining.board[move.to] = EMPTY;
    int side = 1 - position->side_to_move;
    int needed = gain - threshold + 1;
    for (;;) {
        int from = exchange_reply(&remaining, &pins, move.to, side);
        if (from == -1)
            return side != position->side_to_move;
        gain = price;
        price = exchange_price(remaining.board[from]);
        if (gain - price >= needed)
            return side == position->side_to_move;
        /* This side can meet its goal unless the other side takes back
           at least one more than the margin. Reveal any attacker behind it. */
        needed = gain - needed + 1;
        remaining.board[from] = EMPTY;
        side = 1 - side;
    }
}

static int read_exchange_threshold(const char *text, int *threshold)
{
    if (text == NULL)
        return 0;
    char *end;
    errno = 0;
    long number = strtol(text, &end, 10);
    if (end == text || *end != '\0' || errno == ERANGE || number < INT_MIN || number > INT_MAX)
        return 0;
    *threshold = (int)number;
    return 1;
}

static void read_see_test_command(const struct Position *position)
{
    char *text = strtok(NULL, " \t\r");
    char *number = strtok(NULL, " \t\r");
    struct Move move;
    int threshold;
    if (read_exchange_threshold(number, &threshold) && strtok(NULL, " \t\r") == NULL
        && find_legal_move(position, text, &move)
        && (position->board[move.to] != EMPTY || move.en_passant_capture_square != -1)) {
        printf("info string see_test %s\n", exchange_reaches(position, move, threshold) ? "yes" : "no");
        return;
    }
    puts("info string Expected see_test followed by a legal capture and an integer threshold");
}

/* Read the destination before playing the move. For en passant and a
   non-capturing promotion the reference indexes the EMPTY victim entry. */
static int capture_history_value(const struct Position *position, struct Move move,
                                 const struct MoveHints *hints)
{
    if (hints == NULL)
        return 0;
    int victim = position->board[move.to];
    int mover = position->board[move.from];
    return hints->capture_history[mover][move.to][piece_type(victim)];
}

static int capture_score(const struct Position *position, struct Move move,
                         const struct MoveHints *hints)
{
    int victim = position->board[move.to];
    return (7 * exchange_price(victim) + capture_history_value(position, move, hints)) / 16;
}

/* Outside check the picker generates queen promotions with captures.
   Rook, bishop and knight promotions join the quiet stage, even on a capture. */
static int in_capture_stage(const struct Position *position, struct Move move)
{
    if (move.promotion != EMPTY)
        return piece_type(move.promotion) == WHITE_QUEEN;
    return position->board[move.to] != EMPTY || move.en_passant_capture_square != -1;
}

static int same_move(struct Move a, struct Move b)
{
    /* Across boards, e1c1 can be a rook move or queenside castling. */
    return a.from == b.from && a.to == b.to && a.promotion == b.promotion
        && a.rook_from == b.rook_from && a.en_passant_capture_square == b.en_passant_capture_square;
}

static struct RootMove *find_root_move(struct SearchStats *stats, struct Move move)
{
    for (int i = 0; i < stats->root_count; i++)
        if (same_move(stats->root_moves[i].move, move))
            return &stats->root_moves[i];
    return NULL;
}

/* The reference encodes castling with the rook's starting square as the
   destination. History lookups and recapture tests use that square. */
static int history_destination(struct Move move)
{
    if (move.rook_from != -1)
        return move.rook_from;
    return move.to;
}

static int quiet_history_value(const struct Position *position, struct Move move,
                               const struct MoveHints *hints)
{
    if (hints == NULL)
        return 0;
    return hints->quiet_history[position->side_to_move][move.from][history_destination(move)];
}

/* In check the reference scores a capture by the price on the destination
   minus the attacker's type (pawn 1 through king 6). Even en passant,
   whose destination is empty, must rank above the largest quiet score. */
static int evasion_score(const struct Position *position, struct Move move,
                         const struct MoveHints *hints, const struct ReplyHistory *replies)
{
    int victim = position->board[move.to];
    if (victim != EMPTY || move.en_passant_capture_square != -1) {
        int capture_base = 127 + 2 * 127 + WHITE_KING + 1;
        return capture_base + exchange_price(victim) - piece_type(position->board[move.from]);
    }
    int score = quiet_history_value(position, move, hints);
    if (replies != NULL)
        score += 2 * replies->score[position->board[move.from]][history_destination(move)];
    return score;
}

static int is_quiet_move(const struct Position *position, struct Move move)
{
    if (move.rook_from >= 0)
        return 1;
    return position->board[move.to] == EMPTY
        && move.en_passant_capture_square == -1 && move.promotion == EMPTY;
}

static int has_non_pawn_material(const struct Position *position)
{
    for (int square = 0; square < 64; square++) {
        int piece = position->board[square];
        int type = piece_type(piece);
        if (piece_color(piece) == position->side_to_move && type >= WHITE_KNIGHT && type <= WHITE_QUEEN)
            return 1;
    }
    return 0;
}

/* The picker offers preferred moves, killers and the countermove before
   ordinary quiets. Use the replies remembered when this node began. */
static int first_ordinary_quiet(const struct Position *position, const struct Move moves[], int count,
                                const struct Move *preferred, const struct Move killers[2],
                                const struct Move *countermove)
{
    for (int i = 0; i < count; i++) {
        if (in_capture_stage(position, moves[i]))
            continue;
        if (preferred != NULL && same_move(moves[i], *preferred))
            continue;
        if (countermove != NULL && same_move(moves[i], *countermove))
            continue;
        if (same_move(moves[i], killers[0]) || same_move(moves[i], killers[1]))
            continue;
        return i;
    }
    return count;
}

/* Keep every move through the current candidate. Later hints and deferred
   capture-stage moves still get their turn in the original order. */
static int skip_later_quiets(const struct Position *position, struct Move moves[], int count,
                             int current, int ordinary_start)
{
    int keep = current + 1;
    for (int i = keep; i < count; i++) {
        if (i < ordinary_start || in_capture_stage(position, moves[i]))
            moves[keep++] = moves[i];
    }
    return keep;
}

/* Insert each early move just before the deferred captures seen so far.
   Both groups keep their order, and no move is removed from the list. */
static void defer_losing_captures(const struct Position *position, struct Move moves[], int count,
                                  const struct MoveHints *hints)
{
    int early_count = 0;
    for (int i = 0; i < count; i++) {
        struct Move move = moves[i];
        if (in_capture_stage(position, move)) {
            int allowance = capture_score(position, move, hints);
            if (!exchange_reaches(position, move, -allowance))
                continue;
        }
        if (early_count != i) {
            for (int j = i; j > early_count; j--)
                moves[j] = moves[j - 1];
            moves[early_count] = move;
        }
        early_count++;
    }
}

static void clear_move_hints(struct MoveHints *hints)
{
    memset(hints->continuation, 0, sizeof(hints->continuation));
    for (int ply = 0; ply <= MAX_SEARCH_PLY; ply++)
        hints->replies_at_ply[ply] = NULL;
    for (int ply = 0; ply < MAX_SEARCH_PLY; ply++) {
        hints->noncapture_history[ply] = NULL;
        hints->penalize_if_refuted[ply] = 0;
        hints->killers[ply][0] = empty_move;
        hints->killers[ply][1] = empty_move;
    }
    for (int piece = 0; piece < PIECE_COUNT; piece++) {
        for (int to = 0; to < 64; to++) {
            hints->countermove[piece][to] = empty_move;
            for (int victim = EMPTY; victim <= WHITE_KING; victim++)
                hints->capture_history[piece][to][victim] = 0;
        }
    }
    for (int color = 0; color < 2; color++) {
        for (int from = 0; from < 64; from++) {
            for (int to = 0; to < 64; to++)
                hints->quiet_history[color][from][to] = 0;
        }
    }
}

/* Both evaluation feedback and completed searches use 64 units per point. */
static void update_quiet_history(signed char *entry, int change)
{
    int scaled = 64 * *entry;
    int decay = scaled * abs(change) / 7183;
    *entry = (signed char)clamp_score((scaled + change - decay) / 64, -128, 127);
}

static void learn_from_evaluation(signed char *entry, int before, int after)
{
    /* After the move the opponent is evaluating, so the mover sees -after. */
    int bonus = clamp_score(16 * (-after - before), -2000, 2000);
    update_quiet_history(entry, bonus);
}

static void update_capture_history(struct MoveHints *hints, const struct Position *position,
                                   struct Move move, int change)
{
    int mover = position->board[move.from];
    int victim = piece_type(position->board[move.to]);
    int old = hints->capture_history[mover][move.to][victim];
    hints->capture_history[mover][move.to][victim] = old + change - old * abs(change) / 10692;
}

static int history_bonus(int depth)
{
    return depth >= 7 ? 2121 : 388 * depth - 421;
}

static int history_penalty(int depth)
{
    return depth >= 5 ? 1580 : 416 * depth - 284;
}

static void record_capture_results(struct MoveHints *hints, const struct Position *position,
                                   int depth, struct Move best, struct Move failed[], int count)
{
    if (!is_quiet_move(position, best)) {
        int bonus = history_bonus(depth) * 839 / 1024;
        update_capture_history(hints, position, best, bonus);
    }
    int penalty = history_penalty(depth) * 1040 / 1024;
    for (int i = 0; i < count; i++) {
        if (!is_quiet_move(position, failed[i]))
            update_capture_history(hints, position, failed[i], -penalty);
    }
}

static void update_reply_history(struct ReplyHistory *replies, int piece, int to, int change)
{
    int scaled = 128 * replies->score[piece][to];
    int value = (scaled + change - scaled * abs(change) / 50000) / 128;
    if (value < -128)
        value = -128;
    if (value > 127)
        value = 127;
    replies->score[piece][to] = (signed char)value;
}

/* A missing earlier move uses the reference's pre-root value of -1.
   A real move has its own row, whose entries start at zero. */
static int reply_value(const struct ReplyHistory *row, int piece, int to)
{
    if (row == NULL)
        return -1;
    return row->score[piece][to];
}

/* The row at ply belongs to the last move. In check, only the two
   most recent moves take part. A null move has no row of its own. */
static void update_earlier_replies(struct MoveHints *hints, int piece, int to,
                                   int ply, int in_check, int bonus)
{
    const int weights[] = { 949, 1003, 596, 1001, 122, 977 };
    int rows = in_check ? 2 : 6;
    for (int back = 0; back < rows && back <= ply; back++) {
        struct ReplyHistory *row = hints->replies_at_ply[ply - back];
        if (row != NULL)
            update_reply_history(row, piece, to, bonus * weights[back] / 1024);
    }
}

static void record_quiet_results(struct MoveHints *hints, const struct Position *position,
                                 int ply, int in_check, int depth, struct Move best,
                                 struct Move failed[], int count)
{
    int color = position->side_to_move;
    int bonus = history_bonus(depth) * 873 / 1024;
    int best_to = history_destination(best);
    update_quiet_history(&hints->quiet_history[color][best.from][best_to], bonus);
    update_earlier_replies(hints, position->board[best.from], best_to, ply, in_check, bonus);

    int penalty = history_penalty(depth);
    for (int i = 0; i < count; i++) {
        struct Move move = failed[i];
        if (!is_quiet_move(position, move))
            continue;
        int to = history_destination(move);
        update_quiet_history(&hints->quiet_history[color][move.from][to], -penalty * 1185 / 1024);
        update_earlier_replies(hints, position->board[move.from], to, ply, in_check,
                               -penalty * 1189 / 1024);
    }
}

static void remember_killer(struct MoveHints *hints, int ply, struct Move move)
{
    if (same_move(move, hints->killers[ply][0]))
        return;
    hints->killers[ply][1] = hints->killers[ply][0];
    hints->killers[ply][0] = move;
}

static int move_index(const struct Move moves[], int count, const struct Move *hint)
{
    if (hint != NULL) {
        for (int i = 0; i < count; i++)
            if (same_move(moves[i], *hint))
                return i;
    }
    return -1;
}

/* Move a matching hint to the front, keeping all other moves in their
   existing order. The freshly generated move supplies the special-move fields. */
static void search_move_first(struct Move moves[], int count, const struct Move *preferred)
{
    int i = move_index(moves, count, preferred);
    if (i <= 0)
        return;
    struct Move move = moves[i];
    for (int j = i; j > 0; j--)
        moves[j] = moves[j - 1];
    moves[0] = move;
}

/* A pawn attack takes precedence over a minor-piece attack, which takes
   precedence over a rook attack. Queens and kings do not enter this rule. */
enum { NO_THREAT, ROOK_THREAT, MINOR_THREAT, PAWN_THREAT };

static void find_enemy_threats(const struct Position *position, int threats[64])
{
    for (int to = 0; to < 64; to++)
        threats[to] = NO_THREAT;
    for (int from = 0; from < 64; from++) {
        int piece = position->board[from];
        if (piece_color(piece) != 1 - position->side_to_move)
            continue;
        int type = piece_type(piece);
        int threat;
        if (type == WHITE_PAWN)
            threat = PAWN_THREAT;
        else if (type == WHITE_KNIGHT || type == WHITE_BISHOP)
            threat = MINOR_THREAT;
        else if (type == WHITE_ROOK)
            threat = ROOK_THREAT;
        else
            continue;
        for (int to = 0; to < 64; to++) {
            if (threat > threats[to] && piece_attacks_square(position, from, to))
                threats[to] = threat;
        }
    }
}

static int escape_bonus(int piece, int from_threat, int to_threat)
{
    int type = piece_type(piece);
    int threatened = (type == WHITE_QUEEN && from_threat >= ROOK_THREAT)
                  || (type == WHITE_ROOK && from_threat >= MINOR_THREAT)
                  || ((type == WHITE_KNIGHT || type == WHITE_BISHOP) && from_threat == PAWN_THREAT);
    if (!threatened)
        return 0;
    if (type == WHITE_QUEEN && to_threat == NO_THREAT)
        return 51700;
    if (type == WHITE_ROOK && to_threat < MINOR_THREAT)
        return 25600;
    /* The smaller bonus requires only that no enemy pawn attacks the destination. */
    if (to_threat != PAWN_THREAT)
        return 14450;
    return 0;
}

static int ordinary_quiet_score(const struct Position *position, struct Move move,
                                const struct MoveHints *hints, int ply, const int threats[64])
{
    int piece = position->board[move.from];
    int to = history_destination(move);
    int history = quiet_history_value(position, move, hints);
    const int distance[] = { 1, 2, 4, 6 };
    const int weight[] = { 2, 1, 1, 1 };
    for (int i = 0; i < 4; i++) {
        const struct ReplyHistory *row = NULL;
        /* The move played at ply zero leaves its reply row at index one. */
        if (hints != NULL && ply >= distance[i])
            row = hints->replies_at_ply[ply - distance[i] + 1];
        history += weight[i] * reply_value(row, piece, to);
    }
    return 128 * history + escape_bonus(piece, threats[move.from], threats[move.to]);
}

static int earlier_generated_move(const struct Position *position, struct Move a, struct Move b);

static void order_by_generation(const struct Position *position, struct Move moves[], int count)
{
    for (int i = 1; i < count; i++) {
        struct Move move = moves[i];
        int j = i;
        while (j > 0 && earlier_generated_move(position, move, moves[j - 1])) {
            moves[j] = moves[j - 1];
            j--;
        }
        moves[j] = move;
    }
}

/* Score the quiet stage, including underpromotions, on the current board. */
static void order_quiet_moves(const struct Position *position, struct Move moves[], int count,
                              const struct MoveHints *hints, int ply, int depth)
{
    int first_quiet = 0;
    while (first_quiet < count && in_capture_stage(position, moves[first_quiet]))
        first_quiet++;
    if (count - first_quiet < 2)
        return;
    order_by_generation(position, moves + first_quiet, count - first_quiet);
    int threats[64];
    find_enemy_threats(position, threats);
    /* Start the sorted prefix with the first generated quiet, whatever its score. */
    int sorted_end = first_quiet;
    int limit = -3000 * depth;
    for (int i = first_quiet + 1; i < count; i++) {
        struct Move move = moves[i];
        int score = ordinary_quiet_score(position, move, hints, ply, threats);
        if (score < limit)
            continue;
        /* Fill the candidate's old slot with the move displaced by the prefix. */
        sorted_end++;
        moves[i] = moves[sorted_end];
        int j = sorted_end;
        while (j > first_quiet) {
            struct Move before = moves[j - 1];
            int before_score = ordinary_quiet_score(position, before, hints, ply, threats);
            if (before_score >= score)
                break;
            moves[j] = before;
            j--;
        }
        moves[j] = move;
    }
}

/* Look for remembered replies among the legal moves in the quiet stage. */
static void order_quiet_replies(const struct Position *position, struct Move moves[], int count,
                                const struct Move killers[2], const struct Move *countermove)
{
    int first_quiet = 0;
    while (first_quiet < count && in_capture_stage(position, moves[first_quiet]))
        first_quiet++;
    if (first_quiet == count)
        return;
    /* Moving each hint to the front leaves both killers ahead of the countermove. */
    search_move_first(&moves[first_quiet], count - first_quiet, countermove);
    search_move_first(&moves[first_quiet], count - first_quiet, &killers[1]);
    search_move_first(&moves[first_quiet], count - first_quiet, &killers[0]);
}

enum { RECAPTURES_ONLY = -5 };

/* Both kinds of scout use a one-point window. A cut node is the side
   expected to find a move that reaches beta. */
enum { SCOUT_NODE, PV_NODE, CUT_NODE };

/* When every reply fails low, use the search result to judge the move
   that brought us here. Each static evaluation belongs to its side to move. */
static int fail_low_weight(const struct SearchStats *stats, int ply, int depth,
                           int node_type, int score)
{
    int parent = ply - 1;
    int weight = 0;
    if (depth > 5)
        weight += 117;
    if (node_type == PV_NODE || node_type == CUT_NODE)
        weight += 39;
    if (stats->move_number_at_ply[parent] > 8)
        weight += 168;
    if (!stats->in_check_at_ply[ply] && score <= stats->static_eval_at_ply[ply] - 108)
        weight += 115;
    if (!stats->in_check_at_ply[parent] && score <= -stats->static_eval_at_ply[parent] - 83)
        weight += 119;
    int history_weight = -stats->move_stat_at_ply[parent] / 113;
    if (history_weight > 300)
        history_weight = 300;
    weight += history_weight;
    return weight > 0 ? weight : 0;
}

static int opposite_scout(int node_type)
{
    return node_type == CUT_NODE ? SCOUT_NODE : CUT_NODE;
}

/* A reduction is measured in 1024ths of a ply. Round the two logarithms
   separately, as in the reference's table indexed by depth and move number. */
static int base_move_reduction(int depth, int move_number, int improving, int window, int root_window)
{
    int depth_weight = (int)(21.14 * log(depth));
    int move_weight = (int)(21.14 * log(move_number));
    int scale = depth_weight * move_weight;
    int reduction = scale + 1239 - window * 795 / root_window;
    if (!improving && scale > 1341)
        reduction += 1135;
    return reduction;
}

static int late_scout_depth(int depth, int child_depth, int move_number, int improving, int window,
                            int root_window, int adjustment, int move_stat)
{
    int reduction = base_move_reduction(depth, move_number, improving, window, root_window);
    reduction += adjustment;
    int divisor = depth > 7 && depth < 19 ? 15000 : 10500;
    reduction -= (move_stat / divisor) * 1024;
    return clamp_score(child_depth - reduction / 1024, 1, child_depth + 1);
}

/* A large improvement earns an extra ply. A small one can make the
   first scout deep enough already. Equality keeps the planned depth. */
static int late_retry_depth(int child_depth, int score, int best_score)
{
    if (score > best_score + 42 + 2 * child_depth)
        return child_depth + 1;
    if (score < best_score + child_depth)
        return child_depth - 1;
    return child_depth;
}
/* Real moves have destinations 0..63. The root uses -1 for no move. */
enum { NULL_MOVE_TO = -2 };

static void clear_search_table(struct SearchTable *table)
{
    memset(table->groups, 0, sizeof(table->groups));
}

static void begin_table_search(struct SearchTable *table)
{
    table->generation = (table->generation + 1) % TABLE_GENERATIONS;
}

static uint64_t key_from_seed(uint64_t seed)
{
    return seed * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
}

/* The reference uses the plain board key for clocks 0 through 13.
   From 14 onward, each group of eight plies gets its own key. */
static uint64_t search_table_key(const struct Position *position)
{
    uint64_t key = position_key(position);
    if (position->halfmove_clock >= 14) {
        uint64_t clock_group = (position->halfmove_clock - 14) / 8;
        key ^= key_from_seed(clock_group);
    }
    return key;
}

/* Use the reference's move number only to identify this set of alternatives.
   The low twelve bits hold the two squares. Castling names the rook square. */
static uint64_t excluded_move_key(struct Move move)
{
    int number = 64 * move.from + history_destination(move);
    if (move.promotion != EMPTY)
        number += (1 << 14) + ((piece_type(move.promotion) - WHITE_KNIGHT) << 12);
    else if (move.en_passant_capture_square != -1)
        number += 2 << 14;
    else if (move.rook_from != -1)
        number += 3 << 14;
    return key_from_seed(number);
}

static int table_group_index(uint64_t key)
{
    /* Divide the full range of keys evenly among the groups. The group
       number is the high 64 bits of key * TABLE_GROUPS. Multiply the two
       halves separately so each product fits in an ordinary uint64_t. */
    uint64_t low_product = (key & UINT32_MAX) * TABLE_GROUPS;
    uint64_t high_product = (key >> 32) * TABLE_GROUPS + (low_product >> 32);
    return (int)(high_product >> 32);
}

static int replacement_value(const struct TranspositionEntry *entry, int generation)
{
    /* One search older costs eight plies. Adding 32 before the remainder
       also gives the right age when the generation wraps from 31 to 0. */
    int age = (generation - entry->generation + TABLE_GENERATIONS) % TABLE_GENERATIONS;
    return entry->depth - 8 * age;
}

static struct TableProbe probe_search_table(struct SearchTable *table, const struct Position *position,
                                            const struct Move *excluded)
{
    struct TableProbe probe = { 0 };
    if (table == NULL)
        return probe;
    uint64_t key = search_table_key(position);
    if (excluded != NULL)
        key ^= excluded_move_key(*excluded);
    struct TableGroup *group = &table->groups[table_group_index(key)];
    probe.key_tag = (uint16_t)key;
    probe.generation = table->generation;
    for (int i = 0; i < ENTRIES_PER_GROUP; i++) {
        struct TranspositionEntry *entry = &group->entries[i];
        if (!entry->occupied) {
            probe.slot = entry;
            return probe;
        }
        if (entry->key_tag == probe.key_tag) {
            entry->generation = table->generation;
            probe.saved = *entry;
            probe.slot = entry;
            return probe;
        }
    }
    /* All three slots belong to other positions. Remember which one to
       replace, leaving its contents available until this visit saves. */
    probe.slot = &group->entries[0];
    for (int i = 1; i < ENTRIES_PER_GROUP; i++) {
        struct TranspositionEntry *entry = &group->entries[i];
        if (replacement_value(entry, table->generation)
            < replacement_value(probe.slot, table->generation))
            probe.slot = entry;
    }
    return probe;
}

/* Search counts the distance to mate from the root. The table counts from
   the saved position so the same board can be reached at another ply. */
static int score_to_table(int score, int ply)
{
    if (score >= -TABLEBASE_LOSS)
        return score + ply;
    if (score <= TABLEBASE_LOSS)
        return score - ply;
    return score;
}

static int score_from_table(int score, int ply, int halfmove_clock)
{
    /* A mate beyond the remaining reversible plies loses its mate status. */
    if (score >= TABLE_MATE && MATE_SCORE - score > 99 - halfmove_clock)
        return TABLE_MATE - 1;
    if (score <= -TABLE_MATE && MATE_SCORE + score > 99 - halfmove_clock)
        return -TABLE_MATE + 1;
    if (score >= -TABLEBASE_LOSS)
        return score - ply;
    if (score <= TABLEBASE_LOSS)
        return score + ply;
    return score;
}

/* Main search and quiescence can use a previous search to refine their
   estimate of this position before playing a move. */
static int score_with_table_bound(const struct TranspositionEntry *entry,
                                  const struct Position *position, int ply, int static_eval)
{
    if (entry == NULL || entry->bound == BOUND_NONE)
        return static_eval;

    int score = score_from_table(entry->score, ply, position->halfmove_clock);
    if (entry->bound == BOUND_EXACT)
        return score;
    if (entry->bound == BOUND_LOWER && score > static_eval)
        return score;
    if (entry->bound == BOUND_UPPER && score < static_eval)
        return score;
    return static_eval;
}

static int draw_estimate(unsigned long long nodes)
{
    return nodes % 2 == 0 ? -1 : 1;
}

/* Early pruning decisions use the same table-adjusted estimate. */
static int pruning_estimate(const struct TranspositionEntry *entry, const struct Position *position,
                            int ply, int static_eval, unsigned long long nodes)
{
    /* A zero on a table hit uses the reference's alternating draw estimate. */
    if (entry != NULL && static_eval == 0)
        static_eval = draw_estimate(nodes);
    return score_with_table_bound(entry, position, ply, static_eval);
}

static int reverse_futility_margin(int depth, int improving, int opponent_worsening,
                                   int previous_move_stat, int correction)
{
    int margin = 180 * depth;
    if (improving)
        margin -= 90;
    if (opponent_worsening)
        margin -= 60;
    return margin + previous_move_stat / 256 + abs(correction);
}

/* A horizon visit in check needs a bound that covers evasions. A depth-zero
   visit can also try quiet checks. Deeper in quiescence, depth -1 suffices. */
static int quiescence_table_depth(int in_check, int depth)
{
    return in_check || depth == 0 ? 0 : -1;
}

/* A scout asks whether this position can reach beta. */
static int scout_table_bound(const struct TranspositionEntry *entry, const struct Position *position,
                             int depth, int ply, int beta, int *score)
{
    if (entry == NULL || entry->bound == BOUND_NONE || entry->depth < depth)
        return 0;
    int value = score_from_table(entry->score, ply, position->halfmove_clock);
    /* In main search, a value strictly above beta needs one extra ply. */
    if (depth > 0 && value > beta && entry->depth == depth)
        return 0;
    if (value >= beta && entry->bound == BOUND_UPPER)
        return 0;
    if (value < beta && entry->bound == BOUND_LOWER)
        return 0;
    *score = value;
    return 1;
}

static void learn_from_table_move(const struct Position *position, struct Move move,
                                  int depth, int ply, int previous_to, struct MoveHints *hints,
                                  const struct SearchStats *stats)
{
    if (is_quiet_move(position, move)) {
        int bonus = history_bonus(depth) * 1124 / 1024;
        int to = history_destination(move);
        remember_killer(hints, ply, move);
        if (previous_to >= 0)
            hints->countermove[position->board[previous_to]][previous_to] = move;
        update_quiet_history(&hints->quiet_history[position->side_to_move][move.from][to], bonus);
        update_earlier_replies(hints, position->board[move.from], to, ply,
                               stats->in_check_at_ply[ply], bonus);
    }
    /* Even a saved capture can refute one of the parent's first two moves. */
    if (previous_to >= 0 && stats->move_number_at_ply[ply - 1] <= 2
        && hints->noncapture_history[ply - 1] != NULL) {
        int penalty = history_penalty(depth) * 1840 / 1024;
        update_earlier_replies(hints, position->board[previous_to], previous_to,
                               ply - 1, stats->in_check_at_ply[ply - 1], -penalty);
    }
}

static void save_search_result(const struct TableProbe *probe,
                               int static_eval, int score, int depth, int ply, enum ScoreBound bound,
                               int pv, const struct Move *best_move)
{
    /* A child may have written here. Use the current occupant when deciding
       whether to keep its move or its deeper score. */
    struct TranspositionEntry *entry = probe->slot;
    int same_key = entry->occupied && entry->key_tag == probe->key_tag;
    /* The next visit can try this move first even if it keeps the old score. */
    if (best_move != NULL)
        entry->move = *best_move;
    else if (!same_key)
        entry->move = empty_move;

    /* A bound can replace a search up to three plies deeper. A result
       marked as a principal variation gets two more plies of credit. */
    int depth_credit = pv ? 2 : 0;
    if (same_key && bound != BOUND_EXACT && depth + depth_credit <= entry->depth - 4)
        return;

    entry->occupied = 1;
    entry->key_tag = probe->key_tag;
    entry->generation = probe->generation;
    entry->static_eval = static_eval;
    entry->score = score_to_table(score, ply);
    entry->depth = depth;
    entry->bound = bound;
    entry->pv = pv;
}

/* Rebuild the four history indices from the pieces on the board. */
static struct CorrectionIndex correction_index(const struct Position *position)
{
    struct CorrectionIndex index = { 0 };
    index.pawn = no_pawns_key % 16384;
    for (int square = 0; square < 64; square++) {
        int piece = position->board[square];
        if (piece == EMPTY)
            continue;
        int type = piece_type(piece);
        int color = piece_color(piece);
        int key = piece_square_key[piece][square] % 16384;
        if (type == WHITE_PAWN)
            index.pawn ^= key;
        else {
            index.non_pawn[color] ^= key % 8192;
            if (type == WHITE_KNIGHT || type == WHITE_BISHOP)
                index.minor ^= key;
        }
    }
    return index;
}

static int evaluation_correction(const struct CorrectionHistory *history, struct CorrectionIndex index)
{
    int pawn = 8 * history->pawn[index.pawn];
    int minor = history->minor[index.minor];
    int white = history->non_pawn[WHITE][index.non_pawn[WHITE]];
    int black = history->non_pawn[BLACK][index.non_pawn[BLACK]];
    return (10 * pawn + 7 * minor + 8 * (white + black)) / 128;
}

static int corrected_static_eval(int uncorrected, int correction)
{
    return clamp_score(uncorrected + correction, TABLEBASE_LOSS + 1, -TABLEBASE_LOSS - 1);
}

static int correction_bonus(int static_eval, int score, int depth, int beta, int has_best_move)
{
    /* A lower bound can teach an increase and a fail-low can teach a
       decrease. Each needs to prove the evaluation wrong in that direction. */
    if (score >= beta && score <= static_eval)
        return 0;
    if (!has_best_move && score >= static_eval)
        return 0;
    return clamp_score((score - static_eval) * depth / 8, -256, 256);
}

static void update_corrections(struct CorrectionHistory *history, struct CorrectionIndex index,
                               int bonus)
{
    int pawn = 8 * history->pawn[index.pawn];
    pawn += bonus - pawn * abs(bonus) / 1024;
    history->pawn[index.pawn] = (signed char)clamp_score(pawn / 8, -128, 127);

    int minor = history->minor[index.minor];
    int change = bonus * 150 / 128;
    history->minor[index.minor] = (short)(minor + change - minor * abs(change) / 1024);

    for (int color = WHITE; color <= BLACK; color++) {
        int slot = index.non_pawn[color];
        int current = history->non_pawn[color][slot];
        history->non_pawn[color][slot] = (short)(current + bonus - current * abs(bonus) / 1024);
    }
}

static int search_static_eval(const struct Position *position, int optimism,
                              const struct TranspositionEntry *entry, unsigned long long nodes)
{
    if (entry != NULL && entry->static_eval != NO_STATIC_EVAL) {
#ifdef TRACE_SEARCH_MOVES
        char name[6] = "none";
        if (entry->move.from != -1)
            move_to_string(entry->move, name);
        fprintf(stderr, "cached-static %d optimism %d nodes %llu\n",
                entry->static_eval, optimism, nodes);
        fprintf(stderr, "cached-move %s nodes %llu\n", name, nodes);
#else
        (void)nodes;
#endif
        return entry->static_eval;
    }
    return search_leaf_score(position, optimism);
}

static void append_search_position(struct PositionHistory *history, const struct Position *child)
{
    if (history != NULL) {
        history->positions[history->count] = *child;
        history->can_repeat[history->count] = 1;
        history->count++;
    }
}

/* Passing is a search experiment. Use a board copy and one history slot.
   The caller pops that slot when it returns to the parent. */
static int enter_null_child(const struct Position *parent, struct Position *child,
                            struct PositionHistory *history)
{
    if (parent->halfmove_clock == INT_MAX || is_in_check(parent, parent->side_to_move) != 0)
        return 0;
    *child = *parent;
    child->side_to_move = 1 - parent->side_to_move;
    child->en_passant_square = -1;
    child->halfmove_clock++;
    child->repetition_plies = 0;
    append_search_position(history, child);
    return 1;
}

/* Both searches count a move when they commit to searching its child.
   The caller removes the history entry when the child returns. */
static int enter_search_child(const struct Position *position, struct Move move,
                              const struct Position *child, int ply,
                              struct PositionHistory *history, struct MoveHints *hints,
                              struct SearchStats *stats)
{
    if (stats->nodes == ULLONG_MAX)
        return 0;
    stats->nodes++;
#ifdef TRACE_SEARCH_MOVES
    char text[6];
    move_to_string(move, text);
    fprintf(stderr, "play %llu ply %d %s\n", stats->nodes, ply, text);
#endif
    append_search_position(history, child);
    if (hints != NULL) {
        int mover = position->board[move.from];
        hints->replies_at_ply[ply + 1] = &hints->continuation[mover][history_destination(move)];
    }
    return 1;
}

static void copy_move_line(struct SearchResult *result, struct Move move,
                           const struct SearchResult *reply)
{
    result->pv[0] = move;
    for (int i = 0; i < reply->pv_length; i++)
        result->pv[i + 1] = reply->pv[i];
    result->pv_length = 1 + reply->pv_length;
}

static int negamax(const struct Position *position, int depth, int ply, int node_type,
                   int alpha, int beta,
                   int previous_to, const struct Move *preferred,
                   struct PositionHistory *history,
                   struct MoveHints *hints,
                   struct SearchStats *stats, struct SearchResult *result);

/* Search from the opponent's side after passing. At depth 14 or more,
   check a possible cutoff again with the original side to move. */
static int search_after_pass(const struct Position *position, int depth, int ply, int node_type, int beta,
                             int estimate, int previous_to, struct PositionHistory *history,
                             struct MoveHints *hints, struct SearchStats *stats, int *score)
{
    struct Position child;
    if (!enter_null_child(position, &child, history))
        return 0;
    int reduction = 4 + depth / 3 + clamp_score((estimate - beta) / 189, 0, 6);
    int child_depth = depth > reduction ? depth - reduction : 0;
#ifdef TRACE_SEARCH_MOVES
    fprintf(stderr, "null-search ply %d depth %d to %d beta %d estimate %d nodes %llu\n",
            ply, depth, child_depth, beta, estimate, stats->nodes);
#endif
    struct SearchResult reply;
    int success = negamax(&child, child_depth, ply + 1, opposite_scout(node_type), -beta, 1 - beta,
                          NULL_MOVE_TO, NULL, history, hints, stats, &reply);
    if (history != NULL)
        history->count--;
    if (!success)
        return 0;
    *score = -reply.score;
#ifdef TRACE_SEARCH_MOVES
    fprintf(stderr, "null-result ply %d score %d nodes %llu\n", ply, *score, stats->nodes);
#endif
    if (*score < beta || depth < 14 || stats->min_null_ply != 0)
        return 1;

    /* Verify at the same ply and reduced depth. Block another pass for
       the first three quarters of this search, then allow passes again. */
    stats->min_null_ply = ply + 3 * child_depth / 4;
    success = negamax(position, child_depth, ply, SCOUT_NODE, beta - 1, beta,
                      previous_to, NULL, history, hints, stats, &reply);
    stats->min_null_ply = 0;
    if (!success)
        return 0;
#ifdef TRACE_SEARCH_MOVES
    fprintf(stderr, "null-verify ply %d depth %d to %d beta %d pass %d verified %d iteration %d\n",
            ply, depth, child_depth, beta, *score, reply.score, stats->root_depth);
#endif
    /* A confirmation keeps the pass score. A refutation tells the caller
       to continue at the original depth. */
    if (reply.score < beta)
        *score = reply.score;
    return 1;
}

/* The reference's quiet-check stage includes direct and discovered checks.
   A king uncovering a slider must also leave every queen line to the enemy king. */
static int quiet_check(const struct Position *position, struct Move move, int enemy_king)
{
    if (move.rook_from >= 0)
        return 0;
    if (piece_type(position->board[move.from]) == WHITE_KING) {
        int files = abs(move.to % 8 - enemy_king % 8);
        int ranks = abs(move.to / 8 - enemy_king / 8);
        if (files == 0 || ranks == 0 || files == ranks)
            return 0;
    }
    struct Position child = *position;
    move_pieces(&child, move);
    return is_square_attacked(&child, enemy_king, position->side_to_move);
}

static void swap_moves(struct Move moves[], int a, int b)
{
    struct Move saved = moves[a];
    moves[a] = moves[b];
    moves[b] = saved;
}

/* Before testing pins, the reference generates only captures of a checker
   and interpositions when in single check. Mark those destination squares. */
static int mark_check_targets(const struct Position *position, int target[64])
{
    int king = find_king(position, position->side_to_move);
    int checks = 0;
    for (int from = 0; from < 64; from++) {
        if (piece_color(position->board[from]) != 1 - position->side_to_move
            || !piece_attacks_square(position, from, king))
            continue;
        checks++;
        target[from] = 1;
        int type = piece_type(position->board[from]);
        if (type == WHITE_BISHOP || type == WHITE_ROOK || type == WHITE_QUEEN) {
            int files = abs(from % 8 - king % 8);
            int ranks = abs(from / 8 - king / 8);
            int distance = files > ranks ? files : ranks;
            int step = (from - king) / distance;
            for (int to = king + step; to != from; to += step)
                target[to] = 1;
        }
    }
    return checks;
}

static int collect_search_candidates(const struct Position *position, struct Move moves[])
{
    int count = collect_moves(position, moves, 0);
    if (count <= 0)
        return count;
    int target[64] = { 0 };
    int checks = mark_check_targets(position, target);
    if (checks == 0)
        return count;
    int candidates = 0;
    for (int i = 0; i < count; i++) {
        struct Move move = moves[i];
        if (piece_type(position->board[move.from]) != WHITE_KING) {
            if (checks > 1)
                continue;
            if (move.en_passant_capture_square >= 0) {
                /* If the last pawn push uncovered the check on its starting
                   square, capturing it en passant leaves that square open. */
                int forward = position->side_to_move == WHITE ? 8 : -8;
                if (target[move.to + forward])
                    continue;
            } else if (!target[move.to]) {
                continue;
            }
        }
        moves[candidates++] = move;
    }
    return candidates;
}

/* Select the first highest score still in the list. The move displaced by
   the swap can fall behind another move with the same score. */
static void pick_tactical_move(const struct Position *position, struct Move moves[], int first,
                               int count, int in_check, const struct MoveHints *hints,
                               const struct ReplyHistory *replies)
{
    int best = first;
    int best_score = INT_MIN;
    for (int i = first; i < count; i++) {
        int score;
        if (in_check)
            score = evasion_score(position, moves[i], hints, replies);
        else
            score = capture_score(position, moves[i], hints);
        if (score > best_score) {
            best = i;
            best_score = score;
        }
    }
    swap_moves(moves, first, best);
}

/* An unsafe king step still occupies a slot while the picker ranks
   replies to check. Test its legality only after making the swap. */
static int generate_ordered_evasions(const struct Position *position, struct Move moves[],
                                     const struct MoveHints *hints, const struct ReplyHistory *replies,
                                     const struct Move *preferred)
{
    int count = collect_search_candidates(position, moves);
    order_by_generation(position, moves, count);
    int kept = 0;
    for (int first = 0; first < count; first++) {
        pick_tactical_move(position, moves, first, count, 1, hints, replies);
        if (move_keeps_king_safe(position, moves[first]))
            moves[kept++] = moves[first];
    }
    /* The saved reply took part in the swaps. Put it back in slot zero,
       which the search has already visited. */
    search_move_first(moves, kept, preferred);
    return kept;
}

/* Rank all capture-stage candidates while pinned pieces still occupy
   their generation slots. Leave the quiet candidates in the suffix. */
static int order_captures_first(const struct Position *position, struct Move moves[],
                                int count, const struct MoveHints *hints)
{
    int captures = 0;
    for (int i = 0; i < count; i++) {
        struct Move move = moves[i];
        if (!in_capture_stage(position, move))
            continue;
        swap_moves(moves, captures, i);
        captures++;
    }
    order_by_generation(position, moves, captures);

    for (int i = 0; i < captures; i++)
        pick_tactical_move(position, moves, i, captures, 0, hints, NULL);
    return captures;
}

/* The caller has checked the saved move against the legal moves on this
   board. To go first in ProbCut it must take a piece and pass SEE. */
static int probcut_table_capture(const struct Position *position, const struct Move *saved, int threshold)
{
    return saved != NULL
        && (position->board[saved->to] != EMPTY || saved->en_passant_capture_square >= 0)
        && exchange_reaches(position, *saved, threshold);
}

/* Generate the rest after the table move has had its turn. ProbCut runs
   outside check. All capture-stage moves participate in the ordering,
   including those that will fail the threshold or expose their king. */
static int generate_probcut_captures(const struct Position *position, struct Move moves[], int threshold,
                                     const struct Move *saved, const struct MoveHints *hints)
{
    int count = collect_moves(position, moves, 0);
    if (count < 0)
        return count;
    int captures = order_captures_first(position, moves, count, hints);
    int kept = 0;
    for (int i = 0; i < captures; i++) {
        struct Move move = moves[i];
        if (saved != NULL && same_move(move, *saved))
            continue;
        if (exchange_reaches(position, move, threshold) && move_keeps_king_safe(position, move))
            moves[kept++] = move;
    }
    return kept;
}

/* Both questions use the same child board and one-point window. Count
   the candidate once, and pop its history entry even if verification fails. */
static int search_probcut_capture(const struct Position *position, struct Move move,
                                  int depth, int ply, int node_type, int target,
                                  struct PositionHistory *history, struct MoveHints *hints,
                                  struct SearchStats *stats, int *score)
{
    struct Position child = *position;
    if (!apply_move(&child, move)
        || !enter_search_child(position, move, &child, ply, history, hints, stats))
        return 0;
    int to = history_destination(move);
    if (hints != NULL) {
        hints->noncapture_history[ply] = NULL;
        hints->penalize_if_refuted[ply] = 0;
        if (position->board[move.to] == EMPTY && move.en_passant_capture_square < 0) {
            /* A forward queen promotion can also enter this picker. */
            hints->noncapture_history[ply] = &hints->quiet_history[position->side_to_move][move.from][to];
            hints->penalize_if_refuted[ply] = same_move(move, hints->killers[ply][0]);
        }
    }
    struct SearchResult reply;
    int success = negamax(&child, 0, ply + 1, SCOUT_NODE, -target, 1 - target,
                          to, NULL, history, hints, stats, &reply);
    if (success && -reply.score >= target)
        success = negamax(&child, depth - 4, ply + 1, opposite_scout(node_type),
                          -target, 1 - target, to, NULL, history, hints, stats, &reply);
    if (history != NULL)
        history->count--;
    if (success)
        *score = -reply.score;
    return success;
}

static int probcut_skipped_by_table(const struct TableProbe *probe, const struct Position *position,
                                    int depth, int ply, int target)
{
    if (!probe->saved.occupied || probe->saved.bound == BOUND_NONE)
        return 0;
    /* A null-move search can replace this slot before ProbCut runs. Read
       the slot's live depth, but keep the score from the initial lookup. */
    return probe->slot->depth >= depth - 3
        && score_from_table(probe->saved.score, ply, position->halfmove_clock) < target;
}

/* Try the saved capture first. If every trial falls short, best_move
   stays empty and the caller continues its ordinary move loop. */
static int search_probcut(const struct Position *position, int depth, int ply, int node_type,
                          int target, const struct Move *saved, struct PositionHistory *history,
                          struct MoveHints *hints, struct SearchStats *stats,
                          struct Move *best_move, int *score)
{
    int threshold = target - stats->static_eval_at_ply[ply];
    const struct Move *excluded = stats->excluded_at_ply[ply];
    struct Move *moves = malloc(MAX_MOVES * sizeof(*moves));
    if (moves == NULL)
        return 0;
    *best_move = empty_move;
    for (int stage = 0; stage < 2; stage++) {
        int count;
        if (stage == 0) {
            if (!probcut_table_capture(position, saved, threshold))
                continue;
            moves[0] = *saved;
            count = 1;
        } else {
            /* The table move's search may have changed capture history. */
            count = generate_probcut_captures(position, moves, threshold, saved, hints);
            if (count < 0) {
                free(moves);
                return 0;
            }
        }
        for (int i = 0; i < count; i++) {
            struct Move move = moves[i];
            if (excluded != NULL && same_move(move, *excluded))
                continue;
            if (!search_probcut_capture(position, move, depth, ply, node_type, target,
                                        history, hints, stats, score)) {
                free(moves);
                return 0;
            }
            if (*score >= target) {
                *best_move = move;
#ifdef TRACE_SEARCH_MOVES
                char text[6];
                move_to_string(move, text);
                fprintf(stderr, "probcut %s ply %d depth %d target %d score %d nodes %llu\n",
                        text, ply, depth, target, *score, stats->nodes);
#endif
                free(moves);
                return 1;
            }
        }
    }
    free(moves);
    return 1;
}

/* Inspect the picker on the current board with an optional table move and
   zero capture history. Use the search's internal exchange-score units. */
static void read_probcut_command(const struct Position *position)
{
    char *number = strtok(NULL, " \t\r");
    char *name = strtok(NULL, " \t\r");
    int threshold;
    struct Move table_move;
    const struct Move *saved = NULL;
    if (!read_exchange_threshold(number, &threshold) || strtok(NULL, " \t\r") != NULL
        || (name != NULL && !find_legal_move(position, name, &table_move))) {
        puts("info string Expected probcut followed by a threshold and an optional legal move");
        return;
    }
    if (name != NULL)
        saved = &table_move;
    if (find_king(position, WHITE) < 0 || find_king(position, BLACK) < 0) {
        puts("info string Cannot generate moves: expected exactly one king of each color");
        return;
    }
    printf("info string probcut");
    if (!is_in_check(position, position->side_to_move)) {
        if (probcut_table_capture(position, saved, threshold))
            printf(" %s", name);
        struct Move moves[MAX_MOVES];
        int count = generate_probcut_captures(position, moves, threshold, saved, NULL);
        for (int i = 0; i < count; i++) {
            char text[6];
            move_to_string(moves[i], text);
            printf(" %s", text);
        }
    }
    putchar('\n');
}

/* Keep the complete quiet list for scoring after the early moves return.
   Illegal and remembered moves still take part in the partial sort. */
struct QuietStage {
    struct Move *candidates;
    int count;
    int depth;
};

static int generate_main_moves(const struct Position *position, struct Move moves[],
                               const struct MoveHints *hints, int depth, struct QuietStage *quiets)
{
    int count = collect_moves(position, moves, 0);
    int captures = order_captures_first(position, moves, count, hints);
    quiets->depth = depth;
    quiets->count = count - captures;
    quiets->candidates = NULL;
    if (quiets->count > 0) {
        quiets->candidates = malloc(quiets->count * sizeof(struct Move));
        if (quiets->candidates == NULL)
            return -1;
        for (int i = 0; i < quiets->count; i++)
            quiets->candidates[i] = moves[captures + i];
    }
    int kept = 0;
    for (int i = 0; i < count; i++) {
        if (move_keeps_king_safe(position, moves[i]))
            moves[kept++] = moves[i];
    }
    return kept;
}

static void begin_quiet_stage(const struct Position *position, struct QuietStage *quiets,
                              const struct MoveHints *hints, int ply, struct Move moves[], int first)
{
    order_quiet_moves(position, quiets->candidates, quiets->count, hints, ply, quiets->depth);
    int next = first;
    for (int i = 0; i < quiets->count; i++) {
        struct Move move = quiets->candidates[i];
        /* A quiet table move, killer or countermove already had its turn. */
        if (move_index(moves, first, &move) < 0 && move_keeps_king_safe(position, move))
            moves[next++] = move;
    }
}

/* The reference scores all captures before it checks pins or the recapture
   square. Even a move that will be skipped can displace another in a swap. */
static int generate_quiescence_moves(const struct Position *position, struct Move moves[],
                                     int depth, int previous_to, const struct Move *preferred,
                                     const struct MoveHints *hints)
{
    int count = collect_moves(position, moves, 0);
    int captures = order_captures_first(position, moves, count, hints);
    int kept = 0;
    for (int i = 0; i < captures; i++) {
        struct Move move = moves[i];
        if (depth <= RECAPTURES_ONLY && move.to != previous_to
            && (preferred == NULL || !same_move(move, *preferred)))
            continue;
        if (move_keeps_king_safe(position, move))
            moves[kept++] = move;
    }

    int first_quiet = kept;
    int enemy_king = find_king(position, 1 - position->side_to_move);
    for (int i = captures; i < count; i++) {
        struct Move move = moves[i];
        if (preferred == NULL || !same_move(move, *preferred)) {
            if (depth != 0 || !is_quiet_move(position, move) || !quiet_check(position, move, enemy_king))
                continue;
        }
        if (move_keeps_king_safe(position, move))
            moves[kept++] = move;
    }
    order_by_generation(position, moves + first_quiet, kept - first_quiet);
    search_move_first(moves, kept, preferred);
    return kept;
}

/* The common node entry has already checked for draws, the ply limit and table cutoffs.
   Reuse its move buffer to order candidates before testing king safety. */
static int quiescence(const struct Position *position, struct Move moves[], int count,
                      int depth, int ply, int node_type, int alpha, int beta, int in_check,
                      const struct TableProbe *probe, int uncorrected_eval, int previous_to,
                      const struct Move *preferred,
                      struct PositionHistory *history, struct MoveHints *hints,
                      struct SearchStats *stats, struct SearchResult *result)
{
    /* Quiescence can reuse a saved bound. When it finds mate itself,
       it returns the score without writing a new table entry. */
    if (in_check && count == 0) {
        result->score = -MATE_SCORE + ply;
        return 1;
    }
    const struct TranspositionEntry *entry = probe->saved.occupied ? &probe->saved : NULL;
    int saved_pv = entry != NULL && entry->pv;
    result->score = -INFINITE_SCORE;
    if (!in_check) {
        result->score = score_with_table_bound(entry, position, ply, stats->static_eval_at_ply[ply]);
#ifdef TRACE_SEARCH_MOVES
        /* Trace the horizon after a root move and its reply. */
        if (ply == 2)
            fprintf(stderr, "reply-stand-pat %d window %d %d nodes %llu\n",
                    result->score, alpha, beta, stats->nodes);
#endif
        if (result->score >= beta) {
            /* A first visit records what standing pat proved. On a hit
               the earlier search keeps its entry. */
            if (entry == NULL && stats->table != NULL)
                save_search_result(probe, uncorrected_eval, result->score,
                                   EVAL_ONLY_DEPTH, ply, BOUND_LOWER, 0, NULL);
            return 1;
        }
        if (result->score > alpha)
            alpha = result->score;
    }

    struct ReplyHistory *replies = NULL;
    if (hints != NULL) {
        if (previous_to < 0)
            hints->replies_at_ply[ply] = NULL;
        replies = hints->replies_at_ply[ply];
    }
    if (in_check) {
        search_move_first(moves, count, preferred);
    } else {
        count = generate_quiescence_moves(position, moves, depth, previous_to, preferred, hints);
    }
    const struct Move *best_move = NULL;
    /* Stand pat can use a table bound. The capture margin always starts
       from the corrected static evaluation of this board. */
    int futility_base = stats->static_eval_at_ply[ply] + 139;
    int evasion_start = preferred != NULL ? 1 : 0;
    for (int i = 0; i < count; i++) {
        if (in_check && i == evasion_start)
            count = generate_ordered_evasions(position, moves, hints, replies, preferred);
        struct Move move = moves[i];
        struct Position child = *position;
        if (!apply_move(&child, move))
            return 0;
        int to = history_destination(move);
        if (!in_check && result->score > TABLEBASE_LOSS && futility_base > -KNOWN_WIN
            && to != previous_to && move.promotion == EMPTY
            && !is_in_check(&child, child.side_to_move)) {
            /* The move list is already legal. Count even candidates skipped
               earlier in the loop. Only the first two get a material test. */
            if (i >= 2)
                continue;
            int estimate = futility_base + exchange_price(position->board[to]);
            /* If the victim's price takes us above alpha, check whether
               the exchange can actually gain even one point. */
            if (estimate > alpha && futility_base <= alpha && !exchange_reaches(position, move, 1))
                estimate = futility_base;
            if (estimate <= alpha) {
                if (estimate > result->score) {
                    result->score = estimate;
                    result->pv_length = 0;
                }
                continue;
            }
        }
        /* In check there is no stand-pat score. Search the first evasion
           before asking whether later alternatives lose too much material. */
        if (result->score > TABLEBASE_LOSS) {
            if (is_quiet_move(position, move)) {
                int piece = position->board[move.from];
                const struct ReplyHistory *older = NULL;
                if (hints != NULL && ply >= 2)
                    older = hints->replies_at_ply[ply - 1];
                if (reply_value(replies, piece, to) < 0 && reply_value(older, piece, to) < 0)
                    continue;
            }
            if (!exchange_reaches(position, move, -83))
                continue;
        }
        if (!enter_search_child(position, move, &child, ply, history, hints, stats))
            return 0;
        struct SearchResult reply;
        /* A PV reply inherits the whole remaining window. A scout only
           asks whether this move can reach beta. Both change sides. */
        int child_beta = node_type == PV_NODE ? -alpha : 1 - beta;
        int success = negamax(&child, depth - 1, ply + 1, node_type, -beta, child_beta,
                              to, NULL, history, hints, stats, &reply);
        if (history != NULL)
            history->count--;
        if (!success)
            return 0;
        int score = -reply.score;
#ifdef TRACE_SEARCH_MOVES
        if (ply == 0) {
            char text[6];
            move_to_string(move, text);
            fprintf(stderr, "root-score %s %d\n", text, score);
        }
#endif
        if (score <= result->score)
            continue;
        result->score = score;
        if (score <= alpha)
            continue;
        best_move = &moves[i];
        if (node_type == PV_NODE)
            copy_move_line(result, move, &reply);
        if (score >= beta)
            break;
        alpha = score;
    }
    if (stats->table != NULL) {
        /* Like the reference, quiescence records a lower bound at beta
           and an upper bound after exhausting its tactical moves. */
        enum ScoreBound bound = result->score >= beta ? BOUND_LOWER : BOUND_UPPER;
        save_search_result(probe, uncorrected_eval,
                           result->score, quiescence_table_depth(in_check, depth), ply, bound, saved_pv, best_move);
    }
    return 1;
}

/* A lower bound says the saved move can reach at least this score.
   Give its alternatives a slightly easier target before extending it. */
static int singular_search_target(const struct TableProbe *probe, const struct Position *position,
                                  int depth, int ply, int node_type, const struct SearchStats *stats, int *target)
{
    if (ply == 0 || ply >= 2 * stats->root_depth || stats->excluded_at_ply[ply] != NULL)
        return 0;
    /* Earlier searches can replace this slot. Read its current depth,
       bound and PV flag, but keep the score paired with the original move. */
    const struct TranspositionEntry *entry = probe->slot;
    int minimum_depth = node_type == PV_NODE && entry->pv ? 8 : 6;
    if (depth < minimum_depth || entry->depth < depth - 3)
        return 0;
    if (entry->bound != BOUND_LOWER && entry->bound != BOUND_EXACT)
        return 0;
    if (probe->saved.bound == BOUND_NONE)
        return 0;
    int score = score_from_table(probe->saved.score, ply, position->halfmove_clock);
    if (abs(score) >= KNOWN_WIN)
        return 0;
    int margin = stats->pv_at_ply[ply] && node_type != PV_NODE ? 4 * depth : 3 * depth;
    *target = score - margin;
    return 1;
}

/* Count earlier moves that earned two or three plies. Each used one
   allowance, regardless of how many extra plies the move received. */
static int singular_extension(int target, int alternatives, int node_type, int earlier_extensions, int quiet)
{
    int gap = target - alternatives;
    if (gap <= 0)
        return 0;
    if (node_type == PV_NODE || earlier_extensions > 10 || gap <= 32)
        return 1;
    if (quiet && gap > 200)
        return 3;
    return 2;
}

static int alternatives_can_cut_off(int score, int target, int beta)
{
    /* Below the verification target the saved move earns an extension,
       even when an alternative reached beta. Only ordinary scores can
       justify a cutoff from this shallower search. */
    return score >= target && score >= beta
        && score > TABLEBASE_LOSS && score < -TABLEBASE_LOSS;
}

/* Scores belong to the side to move. Alpha is the threshold to improve;
   beta is the threshold where the caller can reject this branch.
   Both searches enter here for terminal checks and a fresh legal move list. */
static int search_window(const struct Position *position, int depth, int ply, int node_type,
                         int alpha, int beta, int previous_to, const struct Move *preferred,
                         struct PositionHistory *history, struct MoveHints *hints,
                         struct SearchStats *stats, struct SearchResult *result)
{
    if (depth > 0 && node_type == PV_NODE && ply > stats->deepest_pv_ply) {
        stats->deepest_pv_ply = ply;
#ifdef TRACE_SEARCH_MOVES
        fprintf(stderr, "seldepth-rise %d nodes %llu\n", ply, stats->nodes);
#endif
    }
    result->pv_length = 0;
    result->selective_depth = 0;

    int in_check = is_in_check(position, position->side_to_move);
    int optimism = stats->root_optimism;
    if (ply % 2 == 1)
        optimism = -optimism;
    /* At the last ply, return before testing possible escapes. A checked
       king gets a draw score even when every escape would fail. */
    if (ply >= MAX_SEARCH_PLY) {
        if (in_check < 0 || find_king(position, 1 - position->side_to_move) == -1)
            return 0;
        if (in_check)
            result->score = depth > 0 ? draw_estimate(stats->nodes) : 0;
        else
            result->score = search_leaf_score(position, optimism);
        return 1;
    }

    struct Move *moves = malloc(MAX_MOVES * sizeof(struct Move));
    if (moves == NULL)
        return 0;
    int count = generate_moves(position, moves);
    if (count == -1) {
        free(moves);
        return 0;
    }

    int checkmate = count == 0 && in_check;
    /* A checked side can draw by the fifty-move rule only if it has an
       escape. The root still needs to choose a move. */
    if (ply > 0 && !checkmate
        && (position->halfmove_clock >= 100 || is_repetition(position, history))) {
        /* Main search breaks ties between draws using the node count.
           At the horizon and throughout quiescence a draw scores zero. */
        result->score = depth > 0 ? draw_estimate(stats->nodes) : 0;
        free(moves);
        return 1;
    }

    if (depth > 0 && !(ply == 0 && node_type == PV_NODE)) {
        /* The worst possible mate is being mated here. The best is mating
           on our next move. Both scores use distance from the root. */
        int lowest_score = -MATE_SCORE + ply;
        int highest_score = MATE_SCORE - ply - 1;
        /* A scout only asks whether the score exceeds alpha. Its beta is
           alpha + 1, so alpha below the lowest score settles the question. */
        int below_range = node_type == PV_NODE ? beta <= lowest_score : alpha < lowest_score;
        if (below_range || alpha >= highest_score) {
            result->score = below_range ? lowest_score : alpha;
            free(moves);
            return 1;
        }
        /* A PV window can overlap either end of the possible scores. */
        if (node_type == PV_NODE) {
            if (alpha < lowest_score)
                alpha = lowest_score;
            if (beta > highest_score)
                beta = highest_score;
        }
    }

    /* A terminal UCI root has no move to report. Below the root a mated
       board follows the usual table probe and main-search result handling. */
    if (count == 0 && ply == 0 && depth > 0) {
        result->score = checkmate ? -MATE_SCORE + ply : 0;
        free(moves);
        return 1;
    }

    /* Quiescence always searches with the ordinary board key. */
    const struct Move *excluded = depth > 0 ? stats->excluded_at_ply[ply] : NULL;
    struct TableProbe probe = probe_search_table(stats->table, position, excluded);
    const struct TranspositionEntry *entry = probe.saved.occupied ? &probe.saved : NULL;
    stats->table_hit_at_ply[ply] = entry != NULL;
    int main_search = depth > 0;
    int earlier_extensions = ply > 0 ? stats->multiple_extensions_at_ply[ply - 1] : 0;
    stats->in_check_at_ply[ply] = in_check;
    if (main_search) {
        stats->multiple_extensions_at_ply[ply] = earlier_extensions;
        if (hints != NULL && previous_to < 0)
            hints->replies_at_ply[ply] = NULL;
        if (ply == 0 || stats->root_window == 0)
            stats->root_window = beta - alpha;
        /* The grandchildren of this visit share one pair of killers.
           The first grandchild starts with empty slots and a fresh count. */
        int grandchild = ply + 2;
        if (ply > 0 && grandchild < MAX_SEARCH_PLY)
            stats->move_stat_at_ply[grandchild] = 0;
        if (hints != NULL && grandchild < MAX_SEARCH_PLY) {
            hints->killers[grandchild][0] = empty_move;
            hints->killers[grandchild][1] = empty_move;
        }
        stats->cutoffs_at_ply[grandchild] = 0;
        stats->move_number_at_ply[ply] = 0;
        if (excluded == NULL)
            stats->pv_at_ply[ply] = node_type == PV_NODE || (entry != NULL && entry->pv);
        stats->pv_at_ply[ply + 1] = 0;
        int table_score;
        if (excluded == NULL && ply > 0 && node_type != PV_NODE && beta == alpha + 1
            && scout_table_bound(entry, position, depth, ply, beta, &table_score)) {
            if (hints != NULL && table_score >= beta && entry->move.from >= 0)
                learn_from_table_move(position, entry->move, depth, ply, previous_to, hints, stats);
            /* Near the fifty-move draw the bound can still teach history,
               but we search the position before returning a score. */
            if (position->halfmove_clock < 90) {
                result->score = table_score;
                free(moves);
                return 1;
            }
        }
    }

    /* The root driver chooses its own first move. Below the root a
       matching table move can guide ordering at any saved depth. */
    if (preferred != NULL && move_index(moves, count, preferred) < 0)
        preferred = NULL;
    /* Two positions can share a table tag. Search depth uses the hint
       as stored. Only a move found on this board can be played first. */
    const struct Move *depth_hint = preferred;
    const struct Move *table_move = NULL;
    if (entry != NULL && entry->move.from >= 0) {
        if (ply > 0 && preferred == NULL)
            depth_hint = &entry->move;
        if (move_index(moves, count, &entry->move) >= 0)
            table_move = &entry->move;
    }
    if (ply > 0 && preferred == NULL)
        preferred = table_move;
    /* At the root we already have a candidate. Below it, an unchecked PV
       node without a preferred move searches one ply less. At depth one
       this enters quiescence on the same board without counting a move. */
    if (depth > 0 && ply > 0 && node_type == PV_NODE && !in_check
        && depth_hint == NULL && stats->table != NULL) {
        depth--;
#ifdef TRACE_SEARCH_MOVES
        fprintf(stderr, "pv-reduction ply %d depth %d to %d nodes %llu\n",
                ply, depth + 1, depth, stats->nodes);
#endif
    }
    /* A scout can finish on a saved bound. A PV visit still searches for
       its continuation, even when the window is only one point wide. */
    if (depth <= 0 && node_type != PV_NODE
        && scout_table_bound(entry, position, quiescence_table_depth(in_check, depth), ply, beta, &result->score)) {
        free(moves);
        return 1;
    }
    /* A missing earlier turn ranks above every evaluation. When in check,
       carry the last evaluation for this side forward, as the reference does. */
    int earlier_eval = ply >= 2 ? stats->static_eval_at_ply[ply - 2] : INFINITE_SCORE;
    int static_eval = earlier_eval;
    int improving = 0;
    int uncorrected_eval = NO_STATIC_EVAL;
    struct CorrectionHistory *history_row = NULL;
    struct CorrectionIndex index;
    int correction = 0;
    if (stats->corrections != NULL && (!in_check || depth > 0)) {
        index = correction_index(position);
        correction = evaluation_correction(&stats->corrections[position->side_to_move], index);
    }
    int likely_fail_low = node_type == PV_NODE && depth_hint != NULL && entry != NULL
                          && (entry->bound == BOUND_UPPER || entry->bound == BOUND_EXACT)
                          && entry->depth >= depth;
    /* A full-depth visit can leave an evaluation for a later horizon visit. */
    if (!in_check) {
        /* At the horizon after a pass, a table miss reuses the parent's
           corrected evaluation from the other player's perspective. */
        if (!main_search && previous_to == NULL_MOVE_TO && ply > 0 && entry == NULL)
            uncorrected_eval = -stats->static_eval_at_ply[ply - 1];
        else
            uncorrected_eval = search_static_eval(position, optimism, entry, stats->nodes);
        static_eval = uncorrected_eval;
        if (stats->corrections != NULL) {
            history_row = &stats->corrections[position->side_to_move];
            static_eval = corrected_static_eval(uncorrected_eval, correction);
        }
        stats->static_eval_at_ply[ply] = static_eval;
        improving = static_eval > earlier_eval;
        /* On a main-search miss, the reference saves the raw evaluation
           together with its PV flag before any early return. */
        if (main_search && excluded == NULL && entry == NULL && stats->table != NULL)
            save_search_result(&probe, uncorrected_eval, 0,
                               EVAL_ONLY_DEPTH, ply, BOUND_NONE, stats->pv_at_ply[ply], NULL);
        if (main_search && ply > 0 && previous_to >= 0 && hints != NULL
            && !stats->in_check_at_ply[ply - 1] && hints->noncapture_history[ply - 1] != NULL)
            learn_from_evaluation(hints->noncapture_history[ply - 1],
                                  stats->static_eval_at_ply[ply - 1], static_eval);
        if (depth > 0 && node_type != PV_NODE) {
            int estimate = pruning_estimate(entry, position, ply, static_eval, stats->nodes);
            int opponent_worsening = ply > 0 && static_eval + stats->static_eval_at_ply[ply - 1] > 2;
            /* Razoring enters quiescence on this same board. We have
               already checked for a cycle on entry to this node. */
            if (estimate < alpha - 469 - 307 * depth * depth) {
                free(moves);
                return search_window(position, 0, ply, SCOUT_NODE, alpha - 1, alpha,
                                     previous_to, excluded == NULL ? preferred : NULL, history, hints, stats, result);
            }
            /* A high estimate can finish this scout without playing a move. */
            if (ply > 0 && !stats->pv_at_ply[ply] && depth < 8
                && estimate >= beta && estimate < 22266) {
                int margin = reverse_futility_margin(depth, improving, opponent_worsening,
                                                     stats->move_stat_at_ply[ply - 1], correction);
                if (estimate - margin >= beta) {
                    result->score = estimate;
                    free(moves);
                    return 1;
                }
            }
            /* If even a pass can reach beta, this scout can stop. Depths
               from 14 onward require a separate verification search. */
            if (excluded == NULL && ply > 0 && ply >= stats->min_null_ply && previous_to != NULL_MOVE_TO
                && stats->move_stat_at_ply[ply - 1] < 15075
                && estimate >= beta && estimate >= static_eval
                && static_eval >= beta - 23 * depth + 201 - 5 * improving
                && has_non_pawn_material(position)) {
                int null_score;
                if (!search_after_pass(position, depth, ply, node_type, beta, estimate, previous_to, history,
                                       hints, stats, &null_score)) {
                    free(moves);
                    return 0;
                }
                if (null_score >= beta) {
                    /* A hypothetical pass cannot establish a forced win. */
                    result->score = clamp_score(null_score, -INFINITE_SCORE, -TABLEBASE_LOSS - 1);
                    free(moves);
                    return 1;
                }
                /* Verification may have refreshed this ply's evaluation. */
                static_eval = stats->static_eval_at_ply[ply];
            }
            if (depth > 3 && abs(beta) < -TABLEBASE_LOSS) {
                int margin = 170 - 53 * improving - 30 * opponent_worsening;
                int target = beta + margin;
                if (!probcut_skipped_by_table(&probe, position, depth, ply, target)) {
                    struct Move capture;
                    int score;
                    if (!search_probcut(position, depth, ply, node_type, target, table_move,
                                        history, hints, stats, &capture, &score)) {
                        free(moves);
                        return 0;
                    }
                    if (capture.from >= 0) {
                        if (stats->table != NULL)
                            save_search_result(&probe, uncorrected_eval, score, depth - 3, ply,
                                               BOUND_LOWER, stats->pv_at_ply[ply], &capture);
                        result->score = score - margin;
                        free(moves);
                        return 1;
                    }
                }
            }
            /* At a cut node we expect one move to reach beta. If the
               table suggests no move, spend one ply less looking for it. */
            if (node_type == CUT_NODE && depth >= 8 && depth_hint == NULL)
                depth--;
        }
    } else if (main_search)
        stats->static_eval_at_ply[ply] = static_eval;
    if (depth <= 0) {
        /* A main search reduced to the horizon starts a new quiescence
           visit. Its probe can see the evaluation the main search saved. */
        if (main_search) {
            probe = probe_search_table(stats->table, position, NULL);
            stats->table_hit_at_ply[ply] = probe.saved.occupied;
        }
        int success = quiescence(position, moves, count, depth, ply, node_type, alpha, beta, in_check,
                                 &probe, uncorrected_eval, previous_to, preferred, history, hints, stats, result);
        free(moves);
        return success;
    }

    /* In check, a scout can use a shallower tactical result if it reaches
       beta + 401. Return that threshold even if the saved score is higher. */
    if (in_check && node_type != PV_NODE && entry != NULL
        && (entry->bound == BOUND_LOWER || entry->bound == BOUND_EXACT)
        && entry->depth >= depth - 4 && entry->move.from >= 0
        && !is_quiet_move(position, entry->move)) {
        int value = score_from_table(entry->score, ply, position->halfmove_clock);
        int threshold = beta + 401;
        if (abs(beta) <= KNOWN_WIN && abs(value) <= KNOWN_WIN && value >= threshold) {
            result->score = threshold;
            free(moves);
            return 1;
        }
    }

    result->score = -INFINITE_SCORE;
    int previous_move_number = ply > 0 ? stats->move_number_at_ply[ply - 1] : 0;
    /* These adjustments are shared by all moves at this node. */
    int adjustment = -4 * abs(correction);
    if (previous_move_number > 7)
        adjustment -= 1024;
    if (node_type == CUT_NODE)
        adjustment += 2048;
    if (depth_hint != NULL && !is_quiet_move(position, *depth_hint))
        adjustment += 1024;
    if (node_type == PV_NODE)
        adjustment -= 1024;
    struct Move *countermove = NULL;
    if (hints != NULL && previous_to >= 0) {
        int piece = position->board[previous_to];
        countermove = &hints->countermove[piece][previous_to];
    }
    struct ReplyHistory *replies = NULL;
    struct ReplyHistory *two_plies_back = NULL;
    struct ReplyHistory *four_plies_back = NULL;
    if (hints != NULL) {
        /* A pass leaves its own row empty. Moves played before it still
           contribute to the history of this reply. */
        replies = hints->replies_at_ply[ply];
        if (ply >= 2)
            two_plies_back = hints->replies_at_ply[ply - 1];
        if (ply >= 4)
            four_plies_back = hints->replies_at_ply[ply - 3];
    }
    /* The picker remembers these replies and its depth before searching the
       preferred move. Capture scores come from history after that search. */
    struct Move killers[2] = { empty_move, empty_move };
    struct Move remembered_counter = empty_move;
    if (hints != NULL) {
        killers[0] = hints->killers[ply][0];
        killers[1] = hints->killers[ply][1];
    }
    if (countermove != NULL)
        remembered_counter = *countermove;
    int picker_depth = depth;
    struct QuietStage quiets = { 0 };
    search_move_first(moves, count, preferred);
    int after_preferred = preferred != NULL ? 1 : 0;
    int ordinary_start = count;
    int can_prune = ply > 0 && has_non_pawn_material(position);
    int limit_quiets = can_prune && !in_check;
    int starting_alpha = alpha;
    /* Like the reference, learn from alternatives among the first 32 moves
       tried. An improving move is never added to the list of failures. */
    struct Move failed_moves[32];
    int failed_count = 0;
    int move_number = 0;
    for (int i = 0; i < count; i++) {
        if (in_check && i == after_preferred) {
            count = generate_ordered_evasions(position, moves, hints, replies, preferred);
        } else if (i == after_preferred) {
            count = generate_main_moves(position, moves, hints, picker_depth, &quiets);
            if (count < 0) {
                free(moves);
                return 0;
            }
            order_quiet_replies(position, moves, count, killers, &remembered_counter);
            defer_losing_captures(position, moves, count, hints);
            /* A saved capture can displace another move during ranking.
               Return it to slot zero so the loop tries it only once. */
            search_move_first(moves, count, preferred);
            ordinary_start = first_ordinary_quiet(position, moves, count, preferred, killers,
                                                  &remembered_counter);
        }
        if (i == ordinary_start)
            begin_quiet_stage(position, &quiets, hints, ply, moves, i);
        if (excluded != NULL && same_move(moves[i], *excluded))
            continue;
        struct RootMove *root = NULL;
        if (ply == 0 && stats->root_count > 0) {
            root = find_root_move(stats, moves[i]);
            if (root == NULL)
                continue;
        }
        move_number++;
#ifdef TRACE_ROOT_MOVES
        unsigned long long nodes_before_move = stats->nodes;
#endif
        stats->move_number_at_ply[ply] = move_number;
        /* An earlier move may have changed the depth for this sibling. */
        int move_limit = 3 + depth * depth;
        if (!improving)
            move_limit /= 2;
        if (limit_quiets && move_number >= move_limit && result->score > TABLEBASE_LOSS) {
            int keep = skip_later_quiets(position, moves, count, i, ordinary_start);
#ifdef TRACE_SEARCH_MOVES
            fprintf(stderr, "quiet-limit ply %d depth %d candidate %d skipped %d nodes %llu\n",
                    ply, depth, move_number, count - keep, stats->nodes);
#endif
            count = keep;
            ordinary_start = count;
            limit_quiets = 0;
        }
        struct Position child = *position;
        struct SearchResult reply;
        int child_depth = depth - 1;
        if (!apply_move(&child, moves[i])) {
            free(quiets.candidates);
            free(moves);
            return 0;
        }
        int piece = position->board[moves[i].from];
        int to = history_destination(moves[i]);
        int gives_check = is_in_check(&child, child.side_to_move);
        if (can_prune && result->score > TABLEBASE_LOSS) {
            int victim = position->board[moves[i].to];
            int reduction = base_move_reduction(depth, move_number, improving,
                                                beta - alpha, stats->root_window);
            int estimated_depth = child_depth - reduction / 1024;
            if (estimated_depth < 0)
                estimated_depth = 0;
            if (victim != EMPTY && !in_check && !gives_check && node_type != PV_NODE) {
                /* Estimate how much this capture could add at its likely search depth. */
                int estimate = static_eval + exchange_price(victim) + 424 + 138 * estimated_depth
                             + capture_history_value(position, moves[i], hints) / 7;
                if (estimated_depth < 7 && estimate < alpha) {
#ifdef TRACE_SEARCH_MOVES
                    char skipped[6];
                    move_to_string(moves[i], skipped);
                    fprintf(stderr, "capture-futility ply %d move %s depth %d estimate %d alpha %d nodes %llu\n",
                            ply, skipped, estimated_depth, estimate, alpha, stats->nodes);
#endif
                    continue;
                }
            }
            /* Captures and checks use the remaining search depth. */
            int threshold = -214 * depth;
            if (is_quiet_move(position, moves[i]) && !gives_check) {
                int last = reply_value(replies, piece, to);
                int two_back = reply_value(two_plies_back, piece, to);
                int four_back = reply_value(four_plies_back, piece, to);
                int history_score = 128 * (last + two_back + four_back);
                if (hints != NULL && estimated_depth < 4 && history_score < -3875 * (depth - 1)) {
#ifdef TRACE_SEARCH_MOVES
                    char skipped[6];
                    move_to_string(moves[i], skipped);
                    fprintf(stderr, "history-prune %s entries %d %d %d depth %d nodes %llu\n",
                            skipped, last, two_back, four_back, depth, stats->nodes);
#endif
                    continue;
                }
                /* Good history gives a quiet move more room. A move that has
                   already raised alpha leaves less room for its siblings. */
                history_score += 128 * quiet_history_value(position, moves[i], hints);
                estimated_depth += history_score / 16384;
                int margin = alpha > starting_alpha ? 147 : 237;
                int estimate = static_eval + margin + 125 * estimated_depth + history_score / 64;
                if (!in_check && estimated_depth < 11 && estimate <= alpha) {
#ifdef TRACE_SEARCH_MOVES
                    char skipped[6];
                    move_to_string(moves[i], skipped);
                    fprintf(stderr, "quiet-futility ply %d move %s depth %d estimate %d alpha %d nodes %llu\n",
                            ply, skipped, estimated_depth, estimate, alpha, stats->nodes);
#endif
                    continue;
                }
                /* A quiet move uses its history-adjusted depth. At zero
                   plies it must at least break even on its new square. */
                if (estimated_depth < 0)
                    estimated_depth = 0;
                threshold = clamp_score(-25LL * estimated_depth * estimated_depth, INT_MIN, 0);
            }
            if (!exchange_reaches(position, moves[i], threshold)) {
#ifdef TRACE_SEARCH_MOVES
                char skipped[6];
                move_to_string(moves[i], skipped);
                fprintf(stderr, "exchange-prune ply %d depth %d move %s threshold %d nodes %llu\n",
                        ply, depth, skipped, threshold, stats->nodes);
#endif
                continue;
            }
        }
        int extension = 0;
        int target;
        if (table_move != NULL && same_move(moves[i], *table_move)
            && singular_search_target(&probe, position, depth, ply, node_type, stats, &target)) {
            /* Stay on this board and at this ply. Each call owns its move
               list, so the outer picker resumes after the saved move. */
            int verification_depth = (depth - 1) / 2;
            int scout = node_type == CUT_NODE ? CUT_NODE : SCOUT_NODE;
            stats->excluded_at_ply[ply] = table_move;
            int success = negamax(position, verification_depth, ply, scout, target - 1, target,
                                  previous_to, NULL, history, hints, stats, &reply);
            stats->excluded_at_ply[ply] = NULL;
            if (!success) {
                free(quiets.candidates);
                free(moves);
                return 0;
            }
            /* Verification evaluates this board again at the same ply.
               Later pruning and correction history use that evaluation.
               The improving flag was decided when this visit began. */
            static_eval = stats->static_eval_at_ply[ply];
            if (alternatives_can_cut_off(reply.score, target, beta)) {
#ifdef TRACE_SEARCH_MOVES
                char name[6];
                move_to_string(*table_move, name);
                fprintf(stderr, "singular-cutoff %s ply %d target %d beta %d score %d nodes %llu\n",
                        name, ply, target, beta, reply.score, stats->nodes);
#endif
                /* Verification stayed on this board, so its score already
                   belongs to the side to move. */
                result->score = reply.score;
                free(quiets.candidates);
                free(moves);
                return 1;
            }
            extension = singular_extension(target, reply.score, node_type, earlier_extensions,
                                           is_quiet_move(position, moves[i]));
            if (extension == 0) {
                /* An alternative reached the target. Use the saved move's
                   own score to decide how deeply to search that move. */
                int saved_score = score_from_table(entry->score, ply, position->halfmove_clock);
                if (saved_score >= beta)
                    extension = -2;
                else if (saved_score <= alpha || node_type == CUT_NODE)
                    extension = -1;
            }
            child_depth += extension;
#ifdef TRACE_SEARCH_MOVES
            char name[6];
            move_to_string(*table_move, name);
            fprintf(stderr, "singular %s ply %d depth %d verify %d target %d alternatives %d extension %d child %d nodes %llu\n",
                    name, ply, depth, verification_depth, target, reply.score, extension, child_depth, stats->nodes);
#endif
            /* The saved child already has its depth. Give later moves at
               this node one more ply, including when ordering the quiets. */
            if (extension >= 2 && depth < 12) {
                depth++;
                picker_depth = depth;
            }
        } else if (gives_check && depth > 8 && ply < 2 * stats->root_depth) {
            /* Give the defender one more ply. A move that went through
               singular verification already has its child depth. */
            child_depth++;
        }
        stats->multiple_extensions_at_ply[ply] = earlier_extensions + (extension >= 2);
        /* The child needs the history score of the move that reached it.
           Missing continuation rows represent the frames before the root. */
        int last = reply_value(replies, piece, to);
        int two_back = reply_value(two_plies_back, piece, to);
        int four_back = reply_value(four_plies_back, piece, to);
        int main_history = quiet_history_value(position, moves[i], hints);
        if (hints != NULL) {
            signed char *move_history = &hints->quiet_history[position->side_to_move][moves[i].from][to];
            hints->noncapture_history[ply] = NULL;
            hints->penalize_if_refuted[ply] = 0;
            if (position->board[moves[i].to] == EMPTY && moves[i].en_passant_capture_square == -1) {
                hints->noncapture_history[ply] = move_history;
                /* A table hit at entry shifts the selected candidate from first to second,
                   even if the table supplied only an evaluation. */
                int candidate_number = stats->table_hit_at_ply[ply] ? 2 : 1;
                hints->penalize_if_refuted[ply] = stats->move_number_at_ply[ply] == candidate_number
                    || same_move(moves[i], hints->killers[ply][0]);
            }
        }
        stats->move_stat_at_ply[ply] = 128 * (2 * last + two_back + four_back) + 64 * main_history - 4123;
        if (!enter_search_child(position, moves[i], &child, ply, history, hints, stats)) {
            free(quiets.candidates);
            free(moves);
            return 0;
        }
        int success;
        /* Only a full-window search of the reply leaves a line worth
           copying. A scout's reply proves a bound, not a continuation. */
        int reply_has_line = 0;
        if (node_type == PV_NODE && move_number == 1) {
            success = negamax(&child, child_depth, ply + 1, PV_NODE, -beta, -alpha,
                              to, NULL, history, hints, stats, &reply);
            reply_has_line = 1;
        } else {
            int scout_depth = child_depth;
            int scout_type = opposite_scout(node_type);
            /* Give the first two moves near the top of a PV their usual depth.
               A capture on a marked PV is also normally exempt. */
            int first_moves = node_type == PV_NODE && ply <= 1 ? 2 : 1;
            if (depth >= 2 && move_number > first_moves
                && (!stats->pv_at_ply[ply] || is_quiet_move(position, moves[i])
                    || (node_type == CUT_NODE && previous_move_number > 1))) {
                int move_adjustment = adjustment;
                if (stats->pv_at_ply[ply] && !likely_fail_low)
                    move_adjustment -= 2048;
                if (stats->cutoffs_at_ply[ply + 1] > 3)
                    move_adjustment += 1024;
                scout_depth = late_scout_depth(depth, child_depth, move_number, improving,
                                               beta - alpha, stats->root_window, move_adjustment,
                                               stats->move_stat_at_ply[ply]);
                scout_type = CUT_NODE;
            }
            success = negamax(&child, scout_depth, ply + 1, scout_type, -alpha - 1, -alpha,
                              to, NULL, history, hints, stats, &reply);
            if (success && scout_depth < child_depth && -reply.score > alpha) {
                /* Reuse the child board. The deeper scout can overturn
                   the shallow score before we decide on a PV search. */
                child_depth = late_retry_depth(child_depth, -reply.score, result->score);
                if (child_depth > scout_depth)
                    success = negamax(&child, child_depth, ply + 1, opposite_scout(node_type),
                                      -alpha - 1, -alpha, to, NULL, history, hints, stats, &reply);
                if (success && hints != NULL) {
                    int bonus = 0;
                    if (-reply.score <= alpha)
                        bonus = -history_penalty(child_depth);
                    else if (-reply.score >= beta)
                        bonus = history_bonus(child_depth);
                    update_earlier_replies(hints, piece, to, ply, in_check, bonus);
                }
            }
            /* At the root, get the improving move's line even if the scout
               reached beta. Below the root that bound already settles the cutoff. */
            if (success && node_type == PV_NODE && -reply.score > alpha
                && (ply == 0 || -reply.score < beta)) {
#ifdef TRACE_ROOT_MOVES
                if (ply == 1 && excluded == NULL)
                    fprintf(stderr, "reply-pv %llu\n", stats->nodes);
#endif
                success = negamax(&child, child_depth, ply + 1, PV_NODE, -beta, -alpha,
                                  to, NULL, history, hints, stats, &reply);
                reply_has_line = 1;
            }
        }
        /* Pop even on failure, before a cutoff or the next sibling move. */
        if (history != NULL)
            history->count--;
        if (!success) {
            free(quiets.candidates);
            free(moves);
            return 0;
        }
        int score = -reply.score;
#ifdef TRACE_ROOT_MOVES
        /* A singular verification tries alternatives at the same ply.
           Its work is already included in the enclosing move's interval. */
        if (root != NULL || (ply == 1 && excluded == NULL)) {
            char name[6];
            move_to_string(moves[i], name);
            fprintf(stderr, "%s %d %d %s %llu %llu %d\n",
                    ply == 0 ? "root-move" : "reply-move", stats->root_depth,
                    move_number, name, nodes_before_move, stats->nodes, score);
        }
#endif
        if (root != NULL) {
            /* A scout and its re-search produce one result for this move. */
            root->average = (2 * score + root->average) / 3;
            root->score = move_number == 1 || score > alpha ? score : -INFINITE_SCORE;
#ifdef TRACE_SEARCH_MOVES
            char played[6];
            move_to_string(root->move, played);
            fprintf(stderr, "root-average %s %d\n", played, root->average);
            fprintf(stderr, "root-score %s %d\n", played, score);
#endif
        }
        /* The first root move supplies a line. Save a new depth when
           another move beats alpha. UCI counts the root as level one. */
        if (ply == 0 && (move_number == 1 || score > alpha))
            result->selective_depth = stats->deepest_pv_ply + 1;
        if (score > result->score)
            result->score = score;
        /* Only a move that beats alpha becomes the line. If none does, a PV
           visit reports no continuation. The root's first move always has one. */
        if (score > alpha || (ply == 0 && node_type == PV_NODE && move_number == 1)) {
            if (node_type == PV_NODE && reply_has_line) {
                copy_move_line(result, moves[i], &reply);
            } else {
                result->pv[0] = moves[i];
                result->pv_length = 1;
            }
        }
        if (score > alpha) {
            /* An improvement inside the window can shorten the search of
               the remaining moves. The completed child keeps its score. */
            if (score < beta && depth > 1 && beta < 12535 && score > -12535)
                depth--;
            alpha = score;
        } else if (hints != NULL && move_number <= 32)
            failed_moves[failed_count++] = moves[i];
        /* The caller already has an alternative at least this good.
           Keep the score we found, but skip the remaining moves. */
        if (alpha >= beta) {
            if (stats->cutoffs_at_ply[ply] < 254)
                stats->cutoffs_at_ply[ply] += depth_hint == NULL ? 2 : 1;
            break;
        }
    }
    free(quiets.candidates);
    /* An empty set of alternatives answers the verification question.
       Only an unrestricted search can declare mate or stalemate here. */
    if (move_number == 0) {
        if (excluded != NULL)
            result->score = alpha; /* No alternative raised the lower edge of the window. */
        else
            result->score = in_check ? -MATE_SCORE + ply : 0;
    }
    const struct Move *best_move = NULL;
    if (alpha > starting_alpha)
        best_move = &result->pv[0];
    if (history_row != NULL && (best_move == NULL || is_quiet_move(position, *best_move))) {
        int bonus = correction_bonus(static_eval, result->score, depth, beta, best_move != NULL);
        update_corrections(history_row, index, bonus);
    }
    /* A completed search can inherit the parent's PV mark. A deep
       cutoff keeps its mark only if the last child was also marked. */
    if (result->score < beta) {
        if (ply > 0 && stats->pv_at_ply[ply - 1])
            stats->pv_at_ply[ply] = 1;
    } else if (depth > 3 && !stats->pv_at_ply[ply + 1]) {
        stats->pv_at_ply[ply] = 0;
    }
    if (excluded == NULL && stats->table != NULL) {
        enum ScoreBound bound = BOUND_UPPER;
        if (result->score >= beta)
            bound = BOUND_LOWER;
        else if (node_type == PV_NODE && best_move != NULL)
            bound = BOUND_EXACT;
        save_search_result(&probe, uncorrected_eval,
                           result->score, depth, ply, bound, stats->pv_at_ply[ply], best_move);
    }
    /* A cutoff or a completed improvement supplies a best move. An upper
       bound alone does not. A failed child returned before reaching here. */
    if (hints != NULL && best_move != NULL) {
        struct Move best = *best_move;
        record_capture_results(hints, position, depth, best, failed_moves, failed_count);
        if (is_quiet_move(position, best)) {
            remember_killer(hints, ply, best);
            if (countermove != NULL)
                *countermove = best;
            int bonus_depth = depth + (result->score > beta + 140);
            record_quiet_results(hints, position, ply, in_check, bonus_depth, best,
                                 failed_moves, failed_count);
        }
        if (ply > 0 && previous_to >= 0 && hints->penalize_if_refuted[ply - 1]) {
            int penalty = history_penalty(depth) * 993 / 1024;
            update_earlier_replies(hints, position->board[previous_to], previous_to,
                                   ply - 1, stats->in_check_at_ply[ply - 1], -penalty);
        }
    } else if (move_number > 0 && hints != NULL && ply > 0 && previous_to >= 0
               && hints->noncapture_history[ply - 1] != NULL) {
        int weight = fail_low_weight(stats, ply, depth, node_type, result->score);
        int bonus = history_bonus(depth) * weight;
        update_quiet_history(hints->noncapture_history[ply - 1], bonus / 307);
        /* Read the previous destination on today's board. A promoted
           piece is already there and castling has emptied the rook square. */
        update_earlier_replies(hints, position->board[previous_to], previous_to,
                               ply - 1, stats->in_check_at_ply[ply - 1], bonus / 160);
    }
    free(moves);
    return 1;
}

static int negamax(const struct Position *position, int depth, int ply, int node_type,
                   int alpha, int beta, int previous_to, const struct Move *preferred,
                   struct PositionHistory *history, struct MoveHints *hints,
                   struct SearchStats *stats, struct SearchResult *result)
{
    if (alpha < 0 && position->repetition_plies >= 3 && !(ply == 0 && node_type == PV_NODE)
        && has_upcoming_repetition(position, history, ply)) {
        alpha = draw_estimate(stats->nodes);
        if (alpha >= beta) {
            result->score = alpha;
            result->pv_length = 0;
            result->selective_depth = 0;
            return 1;
        }
    }
    return search_window(position, depth, ply, node_type, alpha, beta,
                         previous_to, preferred, history, hints, stats, result);
}

static void print_search_info(int depth, const struct SearchResult *result,
                              const struct SearchStats *stats)
{
    int score = result->score;
    printf("info depth %d seldepth %d score ", depth, result->selective_depth);
    if (abs(score) >= TABLE_MATE) {
        int plies = MATE_SCORE - abs(score);
        int moves_to_mate = (plies + 1) / 2;
        if (score < 0)
            moves_to_mate = -moves_to_mate;
        printf("mate %d", moves_to_mate);
    } else {
        printf("cp %d", score * 100 / 208);
    }
    printf(" nodes %llu", stats->nodes);
    if (result->pv_length > 0) {
        printf(" pv");
        for (int i = 0; i < result->pv_length; i++) {
            char text[6];
            move_to_string(result->pv[i], text);
            printf(" %s", text);
        }
    }
    printf("\n");
    /* Let a GUI see this completed iteration while the next one runs. */
    fflush(stdout);
}

/* Pawn moves come in batches before knights, bishops, rooks, queens and kings.
   Within each pawn batch a fixed step puts origins and destinations in the
   same square order. En passant uses the origin to distinguish two capturers. */
static int generation_group(const struct Position *position, struct Move move)
{
    enum { SINGLE, DOUBLE, PROMOTE_RIGHT, PROMOTE_LEFT, PROMOTE_FORWARD,
           CAPTURE_RIGHT, CAPTURE_LEFT, EN_PASSANT, PIECES, CASTLE = PIECES + WHITE_KING + 1 };
    int type = piece_type(position->board[move.from]);
    if (move.rook_from >= 0)
        return CASTLE + (move.rook_from < move.from);
    if (type != WHITE_PAWN)
        return PIECES + type;
    int step = move.to - move.from;
    if (position->side_to_move == BLACK)
        step = -step;
    if (move.en_passant_capture_square >= 0)
        return EN_PASSANT;
    if (move.promotion != EMPTY) {
        if (step == 9)
            return PROMOTE_RIGHT;
        if (step == 7)
            return PROMOTE_LEFT;
        return PROMOTE_FORWARD;
    }
    if (step == 8)
        return SINGLE;
    if (step == 16)
        return DOUBLE;
    if (step == 9)
        return CAPTURE_RIGHT;
    return CAPTURE_LEFT;
}

static int earlier_generated_move(const struct Position *position, struct Move a, struct Move b)
{
    int group_a = generation_group(position, a);
    int group_b = generation_group(position, b);
    if (group_a != group_b)
        return group_a < group_b;
    if (a.from != b.from)
        return a.from < b.from;
    if (a.to != b.to)
        return a.to < b.to;
    return a.promotion > b.promotion; /* Queen, rook, bishop, knight. */
}

static int prepare_root_moves(const struct Position *position, struct RootMove roots[])
{
    struct Move moves[MAX_MOVES];
    int count = collect_search_candidates(position, moves);
    order_by_generation(position, moves, count);
    /* An illegal move leaves a hole. Fill it from the tail, then test
       the replacement before advancing to the next slot. */
    int i = 0;
    while (i < count) {
        if (!move_keeps_king_safe(position, moves[i])) {
            moves[i] = moves[--count];
            continue;
        }
        roots[i].move = moves[i];
        roots[i].score = -INFINITE_SCORE;
        roots[i].previous_score = -INFINITE_SCORE;
        roots[i].average = 0;
        i++;
    }
    return count;
}

/* Rank by the current score, then by the previous iteration's score.
   Keeping tied moves in order lets us carry the list across retries. */
static void rank_root_moves(struct RootMove roots[], int count)
{
    for (int i = 1; i < count; i++) {
        struct RootMove move = roots[i];
        int j = i;
        while (j > 0) {
            struct RootMove before = roots[j - 1];
            if (before.score > move.score ||
                (before.score == move.score && before.previous_score >= move.previous_score))
                break;
            roots[j] = before;
            j--;
        }
        roots[j] = move;
    }
}

/* Finish one depth, retrying if our starting score was a poor estimate.
   Only a result strictly inside the window supplies an exact root score. */
static int search_iteration(const struct Position *position, int depth,
                            struct PositionHistory *history,
                            struct MoveHints *hints,
                            struct SearchStats *stats, struct SearchResult *result)
{
    /* Keep the exact score in the UCI result. The preferred move's average
       estimates the next search window and its optimism. */
    int estimate = 0;
    for (int i = 0; i < stats->root_count; i++)
        stats->root_moves[i].previous_score = stats->root_moves[i].score;
    if (stats->root_count > 0)
        estimate = stats->root_moves[0].average;

    int optimism = 137 * estimate / (abs(estimate) + 185);
    stats->root_optimism = optimism;
#ifdef TRACE_SEARCH_MOVES
    fprintf(stderr, "root-estimate %d %d %d\n", depth, estimate, optimism);
#endif
    int margin = 19 + estimate * estimate / 16023;
    int alpha = estimate - margin;
    int beta = estimate + margin;
    if (alpha < -INFINITE_SCORE)
        alpha = -INFINITE_SCORE;
    if (beta > INFINITE_SCORE)
        beta = INFINITE_SCORE;

    /* Nodes include earlier depths; selective depth includes all retries
       at this depth. Neither counter is reset inside the retry loop. */
    stats->deepest_pv_ply = 0;
    stats->root_depth = depth;
    int attempt_depth = depth;
    for (;;) {
        struct SearchResult attempt;
        const struct Move *preferred = stats->root_count > 0 ? &stats->root_moves[0].move : NULL;
        if (!negamax(position, attempt_depth, 0, PV_NODE, alpha, beta, -1, preferred, history, hints, stats, &attempt))
            return 0;
        rank_root_moves(stats->root_moves, stats->root_count);
#ifdef TRACE_SEARCH_MOVES
        fprintf(stderr, "root-window %d %d %d %d nodes %llu\n",
                attempt_depth, alpha, beta, attempt.score, stats->nodes);
#endif
        if (attempt.score <= alpha) {
            attempt_depth = depth;
            /* The score is an upper bound. Keep the old midpoint as beta. */
            beta = (alpha + beta) / 2;
            alpha = attempt.score - margin;
            if (alpha < -INFINITE_SCORE)
                alpha = -INFINITE_SCORE;
        } else if (attempt.score >= beta) {
            /* Each consecutive fail-high shortens the retry by one ply.
               Keep at least one ply so the root still selects a move. */
            if (attempt_depth > 1)
                attempt_depth--;
            /* The score is a lower bound. Leave room above it. */
            beta = attempt.score + margin;
            if (beta > INFINITE_SCORE)
                beta = INFINITE_SCORE;
        } else {
            *result = attempt;
            return 1;
        }
        margin += margin / 4 + 2;
    }
}

static void read_go_command(const struct Position *position, const struct PositionHistory *history,
                            struct CorrectionHistory *corrections, struct SearchTable *table)
{
    char *limit = strtok(NULL, " \t\r");
    char *text = strtok(NULL, " \t\r");
    char *extra = strtok(NULL, " \t\r");
    int depth;
    if (limit == NULL || strcmp(limit, "depth") != 0 || text == NULL || extra != NULL
        || !read_number(text, &depth) || depth < 1 || depth > MAX_SEARCH_DEPTH) {
        printf("info string Invalid go command: expected go depth 1..%d\n", MAX_SEARCH_DEPTH);
        return;
    }
    if (find_king(position, WHITE) == -1 || find_king(position, BLACK) == -1) {
        puts("info string Cannot search: expected exactly one king of each color");
        return;
    }

    /* Keep the meaningful halfmove counter. Values above the draw threshold
       are equivalent here; cap only the copy so a root move cannot overflow.
       The fullmove number does not affect search and can start from one. */
    struct Position root = *position;
    if (root.halfmove_clock > 100)
        root.halfmove_clock = 100;
    root.fullmove_number = 1;
    struct PositionHistory search_history = *history;
    prepare_repetition_history(&search_history);
    static struct MoveHints hints; /* One worker; keep its large tables off the call stack. */
    clear_move_hints(&hints);
    /* All depths and retries in this go command share one table generation. */
    begin_table_search(table);
    struct SearchStats stats = { 0 };
    stats.table = table;
    stats.corrections = corrections;
    static struct RootMove root_moves[MAX_MOVES];
    stats.root_moves = root_moves;
    stats.root_count = prepare_root_moves(&root, root_moves);
    struct SearchResult result;
    for (int current_depth = 1; current_depth <= depth; current_depth++) {
        struct SearchResult iteration;
        if (!search_iteration(&root, current_depth,
                              &search_history, &hints, &stats, &iteration)) {
            puts("info string Cannot complete search");
            if (current_depth == 1)
                return;
            break;
        }
        /* A failed iteration must not replace the last completed result. */
        result = iteration;
        print_search_info(current_depth, &result, &stats);
    }
    if (result.pv_length > 0) {
        char text[6];
        move_to_string(result.pv[0], text);
        printf("bestmove %s\n", text);
    } else {
        puts("bestmove 0000");
    }
}

static void read_check_command(const struct Position *position)
{
    char *color_name = strtok(NULL, " \t\r");
    char *extra = strtok(NULL, " \t\r");
    if (color_name == NULL || extra != NULL) {
        puts("info string Invalid check command");
        return;
    }

    int color;
    if (strcmp(color_name, "white") == 0)
        color = WHITE;
    else if (strcmp(color_name, "black") == 0)
        color = BLACK;
    else {
        puts("info string Invalid check command");
        return;
    }

    int check = is_in_check(position, color);
    if (check == -1) {
        printf("info string Cannot check %s: expected exactly one king\n", color_name);
        return;
    }
    printf("info string check %s ", color_name);
    if (check == 1)
        puts("yes");
    else
        puts("no");
}

/* A manual inspection command, independent of whose turn it is. */
static void read_attack_command(const struct Position *position)
{
    char *square_name = strtok(NULL, " \t\r");
    char *color_name = strtok(NULL, " \t\r");
    char *extra = strtok(NULL, " \t\r");

    if (square_name == NULL || color_name == NULL || extra != NULL) {
        puts("info string Invalid attacked command");
        return;
    }
    if (strlen(square_name) != 2
        || square_name[0] < 'a' || square_name[0] > 'h'
        || square_name[1] < '1' || square_name[1] > '8') {
        puts("info string Invalid attacked command");
        return;
    }

    int color;
    if (strcmp(color_name, "white") == 0)
        color = WHITE;
    else if (strcmp(color_name, "black") == 0)
        color = BLACK;
    else {
        puts("info string Invalid attacked command");
        return;
    }

    int square = (square_name[1] - '1') * 8 + square_name[0] - 'a';
    int attacked = is_square_attacked(position, square, color);
    printf("info string attacked %s %s ", square_name, color_name);
    if (attacked)
        puts("yes");
    else
        puts("no");
}

static void print_board(const struct Position *position)
{
    /* Print from rank 8 down to rank 1, as seen from White's side. */
    for (int rank = 7; rank >= 0; rank--) {
        printf("%d", rank + 1);
        for (int file = 0; file < 8; file++) {
            int square = rank * 8 + file;
            int piece = position->board[square];
            printf(" %c", piece_symbols[piece]);
        }
        putchar('\n');
    }
    puts("  a b c d e f g h");
    if (position->side_to_move == WHITE)
        puts("Side to move: White");
    else
        puts("Side to move: Black");

    printf("Castling: ");
    int has_castling = 0;
    for (int right = 0; right < 4; right++) {
        if (position->castling[right]) {
            putchar(castling_symbols[right]);
            has_castling = 1;
        }
    }
    if (!has_castling)
        putchar('-');
    putchar('\n');

    int square = position->en_passant_square;
    if (square == -1)
        puts("En passant: -");
    else
        printf("En passant: %c%d\n", 'a' + square % 8, square / 8 + 1);
    printf("Halfmove clock: %d\n", position->halfmove_clock);
    printf("Fullmove number: %d\n", position->fullmove_number);
}

/* Return zero when there is no more input. An oversized line is discarded
   in full so its remaining text cannot be mistaken for another command. */
static int read_command(char *line, int capacity)
{
    int length = 0;
    int too_long = 0;
    int character;

    while ((character = getchar()) != EOF && character != '\n') {
        if (length < capacity - 1) {
            line[length] = (char)character;
            length++;
        } else {
            too_long = 1;
        }
    }

    line[length] = '\0';
    if (too_long)
        line[0] = '\0';

    return character != EOF || length > 0;
}

int main(void)
{
    static struct SearchTable table;
    static struct CorrectionHistory corrections[2];
    struct Position position;
    struct PositionHistory history;
    char line[4096];
    char *command;

    init_position_keys();
    set_start_position(&position);
    history.count = 0;
    remember_position(&history, &position);

    while (read_command(line, sizeof(line))) {
        command = strtok(line, " \t\r");
        if (command == NULL)
            continue;

        if (strcmp(command, "uci") == 0) {
            puts("id name Learning Chess");
            puts("id author Learning Chess contributors");
            puts("uciok");
        } else if (strcmp(command, "isready") == 0) {
            puts("readyok");
        } else if (strcmp(command, "ucinewgame") == 0) {
            clear_search_table(&table);
            memset(corrections, 0, sizeof(corrections));
        } else if (strcmp(command, "position") == 0) {
            read_position_command(&position, &history);
        } else if (strcmp(command, "d") == 0) {
            print_board(&position);
        } else if (strcmp(command, "key") == 0) {
            if (strtok(NULL, " \t\r") != NULL)
                puts("info string Invalid key command");
            else
                printf("info string key %016llx\n", (unsigned long long)position_key(&position));
        } else if (strcmp(command, "attacked") == 0) {
            read_attack_command(&position);
        } else if (strcmp(command, "check") == 0) {
            read_check_command(&position);
        } else if (strcmp(command, "moves") == 0) {
            read_moves_command(&position);
        } else if (strcmp(command, "perft") == 0) {
            read_perft_command(&position);
        } else if (strcmp(command, "eval") == 0) {
            read_eval_command(&position);
        } else if (strcmp(command, "see") == 0) {
            read_see_command(&position);
        } else if (strcmp(command, "see_test") == 0) {
            read_see_test_command(&position);
        } else if (strcmp(command, "probcut") == 0) {
            read_probcut_command(&position);
        } else if (strcmp(command, "go") == 0) {
            read_go_command(&position, &history, corrections, &table);
        } else if (strcmp(command, "quit") == 0) {
            break;
        }

        /* A GUI may wait for our reply before sending its next command. */
        fflush(stdout);
    }

    return 0;
}
