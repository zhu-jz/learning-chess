/* Include the engine in this test program so we can start directly at the
   quiescence horizon or recursion limit. Material leaves give these fixtures
   controlled scores. A NULL search table lets older fixtures exercise
   fixed-depth recursion without table-based reductions. The UCI tests
   exercise the normal NNUE search with the table enabled.
   Earlier checks pass NULL for move hints to isolate their original mechanism;
   the ordering checks below use real tables, as every UCI search does. */
#define main uci_main
#define TEST_MATERIAL_LEAVES
#include "../main.c"
#undef main
#include <assert.h>

/* Tests reset the worker before each independent search experiment. */
static struct MoveHints hints;
static struct SearchTable table;
static struct RootMove root_moves[MAX_MOVES];

/* Fixtures can save immediately. A recursive visit keeps its probe until
   the search finishes. */
static void seed_table_entry(const struct Position *position, int static_eval, int score,
                             int depth, int ply, enum ScoreBound bound, int pv, const struct Move *move)
{
    struct TableProbe probe = probe_search_table(&table, position, NULL);
    save_search_result(&probe, static_eval, score, depth, ply, bound, pv, move);
}

static struct TranspositionEntry *find_table_entry(struct SearchTable *table, const struct Position *position)
{
    struct TableProbe probe = probe_search_table(table, position, NULL);
    return probe.saved.occupied ? probe.slot : NULL;
}

static struct Move *find_saved_move(struct SearchTable *table, const struct Position *position)
{
    struct TranspositionEntry *entry = find_table_entry(table, position);
    if (entry == NULL || entry->move.from < 0)
        return NULL;
    return &entry->move;
}

static int saved_position_count(void)
{
    int count = 0;
    for (int i = 0; i < TABLE_GROUPS; i++) {
        for (int j = 0; j < ENTRIES_PER_GROUP; j++)
            count += table.groups[i].entries[j].occupied;
    }
    return count;
}

static struct Position position_from_fen(char *pieces, char *side, char *en_passant)
{
    char *fields[6] = { pieces, side, "-", en_passant, "0", "1" };
    struct Position position;
    int success = read_fen(&position, fields);
    assert(success);
    return position;
}

static struct Move legal_move_named(struct Position position, const char *name)
{
    struct Move *moves = malloc(MAX_MOVES * sizeof(struct Move));
    assert(moves != NULL);
    int count = generate_moves(&position, moves);
    struct Move result = { -1, -1, EMPTY, -1, -1, -1 };
    for (int i = 0; i < count; i++) {
        char text[6];
        move_to_string(moves[i], text);
        if (strcmp(text, name) == 0)
            result = moves[i];
    }
    free(moves);
    assert(result.from != -1);
    return result;
}

static void expect_same_move(struct Move actual, struct Move expected)
{
    assert(actual.from == expected.from && actual.to == expected.to);
    assert(actual.promotion == expected.promotion);
    assert(actual.en_passant_capture_square == expected.en_passant_capture_square);
    assert(actual.rook_from == expected.rook_from && actual.rook_to == expected.rook_to);
}

static void check_special_move_preference(struct Position position, const char *preferred_text)
{
    struct Move *moves = malloc(MAX_MOVES * sizeof(struct Move));
    struct Move *original = malloc(MAX_MOVES * sizeof(struct Move));
    assert(moves != NULL && original != NULL);
    int count = generate_moves(&position, moves);
    assert(count > 0);
    order_captures_first(&position, moves, count, NULL);
    int selected = -1;
    for (int i = 0; i < count; i++) {
        original[i] = moves[i];
        char text[6];
        move_to_string(moves[i], text);
        if (strcmp(text, preferred_text) == 0)
            selected = i;
    }
    assert(selected >= 0);
    struct Move preferred = original[selected];
    struct Move missing = preferred;
    missing.from = -1;
    search_move_first(moves, count, NULL);
    search_move_first(moves, count, &missing);
    for (int i = 0; i < count; i++)
        expect_same_move(moves[i], original[i]);

    /* An ordinary move on these squares cannot stand in for a special move. */
    struct Move ordinary = { preferred.from, preferred.to, EMPTY, -1, -1, -1 };
    assert(move_index(moves, count, &ordinary) == -1);
    for (int repeat = 0; repeat < 2; repeat++) {
        search_move_first(moves, count, &preferred);
        expect_same_move(moves[0], original[selected]);
        int next = 1;
        for (int i = 0; i < count; i++) {
            if (i != selected) {
                expect_same_move(moves[next], original[i]);
                next++;
            }
        }
    }
    free(original);
    free(moves);
}

static void check_pv(struct Position position, struct SearchResult result, int ply)
{
    assert(result.pv_length >= 0);
    assert(result.pv_length <= MAX_SEARCH_PLY - ply);
    for (int i = 0; i < result.pv_length; i++) {
        char text[6];
        move_to_string(result.pv[i], text);
        int legal = play_uci_move(&position, text);
        assert(legal);
    }
}

static struct SearchResult search_at_horizon(struct Position position, int ply,
                                            int alpha, int beta, int expected_score,
                                            struct SearchStats *stats)
{
    struct SearchResult result;
    stats->nodes = 0;
    stats->deepest_pv_ply = 0;
    int success = negamax(&position, 0, ply, PV_NODE, alpha, beta, -1, NULL, NULL, NULL, stats, &result);
    assert(success);
    assert(result.score == expected_score);
    assert(stats->deepest_pv_ply == 0);
    check_pv(position, result, ply);
    return result;
}

static void expect_move(struct SearchResult result, const char *expected)
{
    char text[6];
    assert(result.pv_length > 0);
    move_to_string(result.pv[0], text);
    assert(strcmp(text, expected) == 0);
}

static void test_nnue_output(void)
{
    struct Position position;
    set_start_position(&position);
    assert(play_uci_move(&position, "a2a3"));
    int white[NNUE_WIDTH], black[NNUE_WIDTH];
    build_nnue_accumulator(&position, WHITE, find_king(&position, WHITE), white);
    build_nnue_accumulator(&position, BLACK, find_king(&position, BLACK), black);
    assert(nnue_weighted_sum(black, nnue_to_move_weights) == 849879);
    assert(nnue_weighted_sum(white, nnue_opponent_weights) == -900442);
    assert(nnue_raw_score(black, white) == 58);

    /* One active column makes the first division observable. Combining
       the two divisions would round this example to 52. */
    int active[NNUE_WIDTH] = { 32 };
    int zero[NNUE_WIDTH] = { 0 };
    assert(nnue_raw_score(active, zero) == 53);
}

static void test_null_move(void)
{
    /* Black can capture en passant on d3. Passing lets that right expire. */
    char *fields[6] = { "r3k2r/8/8/8/3Pp3/8/8/R3K2R", "b", "KQkq", "d3", "0", "42" };
    struct Position parent, child;
    assert(read_fen(&parent, fields));
    struct Move capture = legal_move_named(parent, "e4d3");
    assert(capture.en_passant_capture_square != -1);
    struct PositionHistory history = { 0 };
    remember_position(&history, &parent);
    assert(enter_null_child(&parent, &child, &history));
    assert(child.side_to_move == WHITE && child.en_passant_square == -1);
    assert(child.halfmove_clock == 1 && child.fullmove_number == 42);
    assert(child.repetition_plies == 0 && history.count == 2);
    assert(memcmp(child.board, parent.board, sizeof(child.board)) == 0);
    assert(memcmp(child.castling, parent.castling, sizeof(child.castling)) == 0);
    history.count--;
    assert(parent.side_to_move == BLACK && parent.en_passant_square == 19);
    assert(parent.halfmove_clock == 0 && parent.fullmove_number == 42);
    assert(play_uci_move(&parent, "e4d3"));

    /* At 99 plies a pass reaches the fifty-move draw with zero played nodes. */
    parent = position_from_fen("7k/8/8/8/8/8/8/K2Q4", "w", "-");
    parent.halfmove_clock = 99;
    assert(enter_null_child(&parent, &child, NULL));
    assert(child.side_to_move == BLACK && child.halfmove_clock == 100);
    struct SearchStats stats = { 0 };
    struct SearchResult result;
    assert(negamax(&child, 1, 1, SCOUT_NODE, 0, 1, -1, NULL, NULL, NULL, &stats, &result));
    assert(result.score == -1 && result.pv_length == 0 && stats.nodes == 0);

    parent.halfmove_clock = INT_MAX;
    assert(!enter_null_child(&parent, &child, &history));
    parent = position_from_fen("r6k/8/8/8/8/8/8/K7", "w", "-");
    assert(!enter_null_child(&parent, &child, &history));
    assert(history.count == 1 && child.halfmove_clock == 100);
}

static void test_repetition_after_null_move(void)
{
    struct Position parent = position_from_fen("7k/8/8/8/8/8/8/K7", "w", "-");
    struct PositionHistory history = { 0 };
    remember_position(&history, &parent);
    /* Both kings return home in four plies, then in five. Black is on turn. */
    const char *game[] = { "a1b1", "h8g8", "b1a1", "g8h8",
                           "a1b1", "h8g8", "b1b2", "g8h8", "b2a1" };
    for (int i = 0; i < 9; i++) {
        assert(play_uci_move(&parent, game[i]));
        remember_position(&history, &parent);
    }
    prepare_repetition_history(&history);
    struct Position child;
    assert(enter_null_child(&parent, &child, &history));
    assert(history.can_repeat[4] && same_repetition_position(&child, &history.positions[4]));
    assert(child.halfmove_clock == 10 && !is_repetition(&child, &history));

    /* Four real moves can repeat the board immediately after the pass.
       The first move also matches an older board across the pass. */
    for (int i = 0; i < 4; i++) {
        assert(play_uci_move(&child, game[i]));
        append_search_position(&history, &child);
        if (i == 0)
            assert(history.can_repeat[5] && same_repetition_position(&child, &history.positions[5]));
        assert(child.repetition_plies == i + 1);
        assert(is_repetition(&child, &history) == (i == 3));
    }
}

static void test_upcoming_repetition(void)
{
    struct Position position = position_from_fen("7k/8/8/8/8/8/8/KN2R3", "w", "-");
    struct PositionHistory history = { 0 };
    remember_position(&history, &position);
    prepare_repetition_history(&history);
    const char *moves[] = { "b1a3", "h8g8", "a3b1", "g8h8" };
    for (int i = 0; i < 4; i++) {
        assert(play_uci_move(&position, moves[i]));
        append_search_position(&history, &position);
        /* At ply three, ...Kh8 would reach the unique root. At ply four,
           Na3 would reach the eligible position after White's first move. */
        assert(has_upcoming_repetition(&position, &history, i + 1) == (i == 3));
    }
    assert(!is_repetition(&position, &history));

    struct SearchStats stats = { 0 };
    struct SearchResult result;
    /* Test the main search, its horizon, and a recursive quiescence visit.
       The cutoff consumes no move and produces no principal variation. */
    for (int depth = 1; depth >= -1; depth--) {
        for (unsigned long long nodes = 8; nodes <= 9; nodes++) {
            stats.nodes = nodes;
            assert(negamax(&position, depth, 4, PV_NODE, -2, -1,
                           -1, NULL, &history, NULL, &stats, &result));
            assert(result.score == (nodes == 8 ? -1 : 1));
            assert(stats.nodes == nodes && result.pv_length == 0);
            assert(stats.deepest_pv_ply == 0);
        }
    }
    /* With room above the draw estimate, White can seek a winning score. */
    assert(negamax(&position, 1, 4, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                   -1, NULL, &history, NULL, &stats, &result));
    assert(result.score > 1 && result.pv_length > 0 && stats.nodes > 9);
    assert(history.count == 5);
}

static void test_cycle_piece_color_and_path(void)
{
    struct Position position = position_from_fen("8/7k/8/8/8/8/4R3/K7", "b", "-");
    struct PositionHistory history = { 0 };
    remember_position(&history, &position);
    prepare_repetition_history(&history);
    const char *moves[] = { "h7h8", "e2d2", "h8g8", "d2c2", "g8h8", "c2b2" };
    for (int i = 0; i < 6; i++) {
        assert(play_uci_move(&position, moves[i]));
        append_search_position(&history, &position);
    }
    /* The kings are back where they stood after ...Kh8. Only the white
       rook moved. Black can use that pattern strictly below the root. */
    assert(has_upcoming_repetition(&position, &history, 6));
    assert(!has_upcoming_repetition(&position, &history, 5));
    position.repetition_plies = 4;
    assert(!has_upcoming_repetition(&position, &history, 6));

    /* Add the same pawn to both boards, between b2 and e2. The two
       changed squares still identify a rook, but its path is blocked. */
    struct Position earlier = history.positions[1];
    assert(cycle_piece(&position, &earlier) == WHITE_ROOK);
    int d2 = 8 + 3;
    position.board[d2] = WHITE_PAWN;
    earlier.board[d2] = WHITE_PAWN;
    assert(cycle_piece(&position, &earlier) == EMPTY);
}

static void test_repetition(void)
{
    struct Position a = position_from_fen("4r2k/8/8/8/8/8/8/KN6", "w", "-");
    struct Position b = a;
    b.halfmove_clock = 17;
    b.fullmove_number = 42;
    assert(same_repetition_position(&a, &b));
    b.side_to_move = BLACK;
    assert(!same_repetition_position(&a, &b));
    b = a;
    b.castling[WHITE_KINGSIDE] = 1;
    assert(!same_repetition_position(&a, &b));
    b = a;
    b.board[1] = WHITE_BISHOP;
    assert(!same_repetition_position(&a, &b));
    b = a;
    b.en_passant_square = 43; /* d6, with no attacking pawn */
    assert(same_repetition_position(&a, &b));
    a = position_from_fen("k3r3/8/8/3pP3/8/8/8/4K3", "w", "d6");
    b = a;
    b.en_passant_square = -1;
    assert(!same_repetition_position(&a, &b));
    /* The reference retains this EP key even though e5d6 exposes the king. */
    assert(!play_uci_move(&b, "e5d6"));
    b = a;
    assert(!play_uci_move(&b, "e5d6"));
    a = position_from_fen("7k/8/8/8/3Pp3/8/8/K7", "b", "d3");
    b = a;
    b.en_passant_square = -1;
    assert(!same_repetition_position(&a, &b));

    struct PositionHistory history;
    history.count = 0;
    a = position_from_fen("4r2k/8/8/8/8/8/8/KN6", "w", "-");
    remember_position(&history, &a);
    prepare_repetition_history(&history);
    const char *cycle[4] = { "b1a3", "h8g8", "a3b1", "g8h8" };
    int success;
    /* Model the search path: a unique root is not yet eligible, but a
       position first reached below it ends a cycle on its next visit. */
    for (int i = 0; i < 5; i++) {
        success = play_uci_move(&a, cycle[i % 4]);
        assert(success);
        history.positions[history.count] = a;
        history.can_repeat[history.count] = 1;
        history.count++;
        assert(is_repetition(&a, &history) == (i == 4));
    }
    struct SearchStats stats = { 0 };
    struct SearchResult result;
    /* Use a wide window so an upcoming cycle cannot cut off the search
       before it recognizes the completed return to the board after Na3. */
    for (unsigned long long nodes = 8; nodes <= 9; nodes++) {
        for (int depth = -1; depth <= 1; depth++) {
            stats.nodes = nodes;
            stats.deepest_pv_ply = 0;
            success = negamax(&a, depth, 5, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                              -1, NULL, &history, NULL, &stats, &result);
            int expected = 0;
            if (depth > 0)
                expected = nodes == 8 ? -1 : 1;
            assert(success && result.score == expected && result.pv_length == 0);
            assert(stats.nodes == nodes && history.count == 6);
            assert(stats.deepest_pv_ply == (depth > 0 ? 5 : 0));
        }
    }
    a.repetition_plies = 0;
    assert(!is_repetition(&a, &history));

    /* Game history requires an earlier occurrence before a row is eligible. */
    history.count = 0;
    a = position_from_fen("4r2k/8/8/8/8/8/8/KN6", "w", "-");
    remember_position(&history, &a);
    for (int i = 0; i < 8; i++) {
        success = play_uci_move(&a, cycle[i % 4]);
        assert(success);
        remember_position(&history, &a);
    }
    prepare_repetition_history(&history);
    for (int i = 0; i < history.count; i++)
        assert(history.can_repeat[i] == (i >= 4));
    stats.nodes = 0;
    stats.deepest_pv_ply = 0;
    success = negamax(&a, 1, 0, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                      -1, NULL, &history, NULL, &stats, &result);
    assert(success && result.score == 0 && history.count == 9);
    expect_move(result, "b1a3");
    /* A failed child must also pop its history entry. */
    stats.nodes = ULLONG_MAX - 1;
    success = negamax(&a, 1, 0, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                      -1, NULL, &history, NULL, &stats, &result);
    assert(!success && history.count == 9);

    /* Keep only the last 100 game positions, then reset on a capture. */
    for (int i = 0; i < 112; i++) {
        success = play_uci_move(&a, cycle[i % 4]);
        assert(success);
        remember_position(&history, &a);
    }
    assert(history.count == GAME_HISTORY_SIZE);
    assert(history.positions[0].halfmove_clock == 21);
    assert(history.positions[99].halfmove_clock == 120);
    a = position_from_fen("7k/8/8/8/8/2n5/8/KN6", "w", "-");
    success = play_uci_move(&a, "b1c3");
    assert(success);
    remember_position(&history, &a);
    assert(history.count == 1 && history.positions[0].halfmove_clock == 0);

    /* Exercise the last two search slots and restore the count after return. */
    set_start_position(&a);
    history.count = GAME_HISTORY_SIZE + MAX_SEARCH_PLY - 2;
    for (int i = 0; i < history.count; i++) {
        history.positions[i] = a;
        history.can_repeat[i] = 0;
    }
    stats.nodes = 0;
    stats.deepest_pv_ply = 0;
    success = negamax(&a, 2, MAX_SEARCH_PLY - 2, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                      -1, NULL, &history, NULL, &stats, &result);
    assert(success && result.pv_length == 2);
    assert(history.count == GAME_HISTORY_SIZE + MAX_SEARCH_PLY - 2);
}

static void test_checked_king_at_ply_limit(void)
{
    struct Position position = position_from_fen("7k/2p5/5K2/8/8/8/8/7R", "b", "-");
    struct SearchStats stats = { 0 };
    /* The old limit was 64. Quiescence still searches ...Kg8 here. */
    struct SearchResult result = search_at_horizon(position, 64, -INFINITE_SCORE, INFINITE_SCORE,
                                                   -400, &stats);
    expect_move(result, "h8g8");
    assert(stats.nodes == 1);

    /* At the reference limit even that one escape is beyond reach.
       Main search uses the current node count. Quiescence returns zero. */
    for (unsigned long long nodes = 8; nodes <= 9; nodes++) {
        stats.nodes = nodes;
        assert(negamax(&position, 1, 128, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                       -1, NULL, NULL, NULL, &stats, &result));
        assert(result.score == (nodes == 8 ? -1 : 1));
        assert(result.pv_length == 0 && stats.nodes == nodes);
        assert(negamax(&position, -1, 128, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                       -1, NULL, NULL, NULL, &stats, &result));
        assert(result.score == 0 && result.pv_length == 0 && stats.nodes == nodes);
    }
}

static void test_selective_depth(void)
{
    struct SearchStats stats = { 0 };
    struct SearchResult result;
    struct Position position = position_from_fen("7k/8/4p3/3r4/8/8/8/K2R4", "w", "-");

    /* Rxd5 exd5 trades rooks and adds two quiescence moves. Neither raises the PV ply. */
    int success = negamax(&position, 0, 0, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                          -1, NULL, NULL, NULL, &stats, &result);
    assert(success && result.pv_length == 0 && stats.nodes == 2);
    assert(stats.deepest_pv_ply == 0);

    success = negamax(&position, 0, 0, PV_NODE, -201, -200, -1, NULL, NULL, NULL, &stats, &result);
    assert(success && stats.nodes == 2 && stats.deepest_pv_ply == 0);

    /* A quiescence evasion can reach the final array slot. */
    position = position_from_fen("7k/2p5/5K2/8/8/8/8/7R", "b", "-");
    result = search_at_horizon(position, MAX_SEARCH_PLY - 1,
                               -INFINITE_SCORE, INFINITE_SCORE, -400, &stats);
    assert(stats.nodes == 1 && result.pv_length == 1);
    result = search_at_horizon(position, MAX_SEARCH_PLY,
                               -INFINITE_SCORE, INFINITE_SCORE, 0, &stats);
    assert(stats.nodes == 0 && result.pv_length == 0);

    position = position_from_fen("k7/1Q6/2K5/8/8/8/8/8", "b", "-");
    result = search_at_horizon(position, 7, -INFINITE_SCORE, INFINITE_SCORE,
                               -MATE_SCORE + 7, &stats);
    assert(stats.nodes == 0 && result.pv_length == 0);

    /* With the same position and window, only the PV visit counts.
       The draw returns immediately after recording the arrival ply. */
    position = position_from_fen("7k/8/8/8/8/8/8/K2Q4", "w", "-");
    position.halfmove_clock = 100;
    success = negamax(&position, 1, 5, SCOUT_NODE, 0, 1,
                      -1, NULL, NULL, NULL, &stats, &result);
    assert(success && stats.deepest_pv_ply == 0);
    success = negamax(&position, 1, 5, PV_NODE, 0, 1,
                      -1, NULL, NULL, NULL, &stats, &result);
    assert(success && stats.deepest_pv_ply == 5);

    /* A draw plays no move: a full counter is valid until a move is needed. */
    stats.nodes = ULLONG_MAX;
    success = negamax(&position, 0, 5, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                      -1, NULL, NULL, NULL, &stats, &result);
    assert(success && result.score == 0 && stats.nodes == ULLONG_MAX && stats.deepest_pv_ply == 5);

    /* Ka2 uses the last counter value. The drawn child can still return. */
    position = position_from_fen("8/7p/8/8/8/8/2k5/K7", "w", "-");
    position.halfmove_clock = 99;
    stats.nodes = ULLONG_MAX - 1;
    stats.deepest_pv_ply = 0;
    success = negamax(&position, 1, 0, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                      -1, NULL, NULL, NULL, &stats, &result);
    assert(success && result.score == 0 && stats.nodes == ULLONG_MAX);
    assert(stats.deepest_pv_ply == 0 && result.selective_depth == 1);
    expect_move(result, "a1a2");
}

static void test_principal_variation_search(void)
{
    struct Position position = position_from_fen("7k/8/4p3/3r4/8/8/8/K2Q4", "w", "-");
    struct PositionHistory history;
    history.count = 0;
    remember_position(&history, &position);
    prepare_repetition_history(&history);
    struct SearchStats stats = { 0 };
    struct SearchResult result;

    struct Move preferred = legal_move_named(position, "d1d5");
    clear_move_hints(&hints);
    /* A root hint puts Qxd5 first despite its loss to exd5. Later, Qb1 beats that
       score. Its scout and full re-search share the already-played Qb1. */
    int success = negamax(&position, 1, 0, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                          -1, &preferred, &history, &hints, &stats, &result);
    assert(success && result.score == 300 && stats.nodes == 40);
    expect_move(result, "d1b1");
    check_pv(position, result, 0);
    assert(history.count == 1);
    assert(same_repetition_position(&position, &history.positions[0]));
    assert(history.can_repeat[0] == 0);

    /* Qb1 scores above beta. The root searches the child again as a PV
       before it cuts off. The root move itself is counted only once. */
    clear_move_hints(&hints);
    stats.nodes = 0;
    stats.deepest_pv_ply = 0;
    success = negamax(&position, 1, 0, PV_NODE, -INFINITE_SCORE, 200,
                      -1, &preferred, &history, &hints, &stats, &result);
    assert(success && result.score == 300 && stats.nodes == 15);
    expect_move(result, "d1b1");
    assert(history.count == 1);

    /* A scout caller only needs a bound. Here it fails low at 300. */
    clear_move_hints(&hints);
    stats.nodes = 0;
    stats.deepest_pv_ply = 0;
    success = negamax(&position, 1, 0, SCOUT_NODE, 300, 301,
                      -1, &preferred, &history, &hints, &stats, &result);
    assert(success && result.score <= 300 && stats.nodes == 28);
    assert(history.count == 1);

    /* Run out of nodes during the search. Restore the root history each time. */
    for (int allowed = 2; allowed <= 3; allowed++) {
        clear_move_hints(&hints);
        stats.nodes = ULLONG_MAX - allowed;
        stats.deepest_pv_ply = 0;
        success = negamax(&position, 1, 0, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                          -1, &preferred, &history, &hints, &stats, &result);
        assert(!success && stats.nodes == ULLONG_MAX && history.count == 1);
        assert(same_repetition_position(&position, &history.positions[0]));
    }
}

static void test_late_move_scout(void)
{
    /* At depth four the usual child depth is three. A narrow window and
       a late move can leave one ply. A favorable adjustment can also add one. */
    assert(late_scout_depth(4, 3, 6, 1, 1, 40, 0, 0) == 1);
    assert(late_scout_depth(4, 3, 6, 1, 40, 40, 0, 0) == 2);
    assert(late_scout_depth(4, 3, 6, 1, 40, 40, -3072, 0) == 4);
    /* A later check at depth nine starts its scout from nine plies.
       Its upper limit is one more than that extended child depth. */
    assert(late_scout_depth(9, 8, 6, 1, 40, 40, 0, 0) == 6);
    assert(late_scout_depth(9, 9, 6, 1, 40, 40, 0, 0) == 7);
    assert(late_scout_depth(9, 9, 6, 1, 40, 40, -6144, 0) == 10);
    /* With a best score of 100 and two plies planned, the strict
       thresholds for changing the retry depth are 102 and 146. */
    assert(late_retry_depth(2, 101, 100) == 1);
    assert(late_retry_depth(2, 102, 100) == 2);
    assert(late_retry_depth(2, 146, 100) == 2);
    assert(late_retry_depth(2, 147, 100) == 3);

    /* White is a pawn down. Seed two bounds so the first move a3 returns
       -50 and the one-ply scout for a4 returns +1 against alpha zero.
       Its three-ply retry searches the board and gives White -100. */
    struct Position position = position_from_fen("7k/6pp/8/8/8/8/P7/K7", "w", "-");
    struct Move first = legal_move_named(position, "a2a3");
    struct Move late = legal_move_named(position, "a2a4");
    struct Position a3 = position, a4 = position;
    assert(apply_move(&a3, first) && apply_move(&a4, late));
    clear_search_table(&table);
    seed_table_entry(&a3, 100, 50, 3, 2, BOUND_LOWER, 0, NULL);
    seed_table_entry(&a4, 100, -1, 1, 2, BOUND_UPPER, 0, NULL);
    struct SearchStats stats = { 0 };
    stats.table = &table;
    clear_move_hints(&hints);
    int h8 = 63;
    struct ReplyHistory *after_king = &hints.continuation[BLACK_KING][h8];
    hints.replies_at_ply[1] = after_king;
    struct SearchResult result;
    assert(negamax(&position, 3, 1, CUT_NODE, 0, 1, h8, &first, NULL, &hints, &stats, &result));
    assert(result.score == -50 && stats.nodes == 13);
    struct TranspositionEntry *entry = find_table_entry(&table, &a4);
    assert(entry != NULL && entry->depth == 3 && entry->score == 100);
    assert(after_king->score[WHITE_PAWN][late.to] == -6);
}

static void test_root_scout_at_beta(void)
{
    /* Try Ka2 first. Bxd5 exd5 then leaves White one pawn behind,
       exactly at beta. Both searches play Ka2, Bxd5, and ...exd5.
       Only the root plays ...exd5 again in a PV search. */
    struct Position position = position_from_fen("7k/8/4p3/3r4/2B5/8/8/K7", "w", "-");
    struct Move first = legal_move_named(position, "a1a2");
    for (int ply = 0; ply <= 1; ply++) {
        struct SearchStats stats = { 0 };
        struct SearchResult result;
        clear_move_hints(&hints);
        assert(negamax(&position, 1, ply, PV_NODE, -101, -100,
                       -1, &first, NULL, &hints, &stats, &result));
        assert(result.score == -100 && stats.nodes == (ply == 0 ? 4u : 3u));
        assert(result.pv_length == 1);
        expect_move(result, "c4d5");
    }
}

static void test_pv_line_updates(void)
{
    /* Below the root, a PV node where every move fails low reports no line.
       At the root, the first move still supplies its line even on a fail-low. */
    struct Position kings = position_from_fen("7k/8/8/8/8/8/8/K7", "w", "-");
    struct SearchStats stats = { 0 };
    struct SearchResult result;
    assert(negamax(&kings, 2, 1, PV_NODE, 0, 10, -1, NULL, NULL, NULL, &stats, &result));
    assert(result.score == 0 && result.pv_length == 0);

    struct Move first = legal_move_named(kings, "a1b1");
    assert(negamax(&kings, 2, 0, PV_NODE, 1, 10, -1, &first, NULL, NULL, &stats, &result));
    assert(result.score == 0 && result.pv_length == 2);
    expect_same_move(result.pv[0], first);

    /* Reproduce how an upcoming repetition shortens a PV. After Ka1-a2,
       Kh8-g8, Ka2-b2 inside the search tree, Black plays Kg8-h8 at ply three.
       At ply four White can repeat the ply-one board with Kb2-a2, so alpha
       rises to +1 on odd node 1. Every White move scores zero and fails low,
       leaving no continuation. Black's Kg8-h8 beats -10, so the parent line
       stops after that move. */
    struct PositionHistory history = { 0 };
    struct Position position = kings;
    remember_position(&history, &position);
    prepare_repetition_history(&history);
    const char *setup[] = { "a1a2", "h8g8", "a2b2" };
    for (int i = 0; i < 3; i++) {
        assert(play_uci_move(&position, setup[i]));
        append_search_position(&history, &position);
    }
    struct Move retreat = legal_move_named(position, "g8h8");
    stats.nodes = 0;
    assert(negamax(&position, 2, 3, PV_NODE, -10, 10, -1, &retreat, &history, NULL, &stats, &result));
    assert(result.score == 0 && result.pv_length == 1);
    expect_same_move(result.pv[0], retreat);
    check_pv(position, result, 3);

    /* One node later, ply four starts on even node 2, so alpha rises only
       to -1. White's zero beats -1 and supplies a second move for the line. */
    stats.nodes = 1;
    assert(negamax(&position, 2, 3, PV_NODE, -10, 10, -1, &retreat, &history, NULL, &stats, &result));
    assert(result.score == 0 && result.pv_length == 2);
    expect_same_move(result.pv[0], retreat);
    check_pv(position, result, 3);
}

static void test_first_root_cutoff(void)
{
    struct Position root = position_from_fen("7k/8/5KQ1/8/8/8/8/8", "w", "-");
    struct Move moves[MAX_MOVES];
    int count = generate_moves(&root, moves);
    const char *first_moves[] = { "f6e5", "f6f5", "f6g5", "f6e6", "f6e7", "f6f7", "g6b1" };
    assert(count >= 7);
    for (int i = 0; i < 7; i++) {
        char text[6];
        move_to_string(moves[i], text);
        assert(strcmp(text, first_moves[i]) == 0);
    }

    /* Each king move leaves Black with no check and no legal reply. */
    for (int i = 0; i < 6; i++) {
        struct Position child = root;
        struct Move replies[MAX_MOVES];
        assert(apply_move(&child, moves[i]));
        assert(is_in_check(&child, BLACK) == 0);
        assert(generate_moves(&child, replies) == 0);
    }

    /* With equal quiet scores, Qb1 wins the generation-order tie. An
       explicit preference for Ke5 still puts that stalemate ahead of Qb1. */
    assert(prepare_root_moves(&root, root_moves) > 0);
    struct Move queen_move = root_moves[0].move;
    expect_same_move(queen_move, moves[6]);
    for (int trial = 0; trial < 2; trial++) {
        const struct Move *preferred = trial == 0 ? NULL : &moves[0];
        struct SearchStats stats = { 0 };
        struct SearchResult result;
        clear_move_hints(&hints);
        int success = negamax(&root, 1, 0, PV_NODE, -9, 9, -1, preferred, NULL, &hints, &stats, &result);
        assert(success && result.score == 900);
        /* At the horizon both children keep White's queen advantage. */
        expect_same_move(result.pv[0], trial == 0 ? queen_move : moves[0]);
        assert(stats.nodes == 1);
    }
    /* One history point for Ke5 settles the order before the tie-break. */
    clear_move_hints(&hints);
    hints.quiet_history[WHITE][moves[0].from][moves[0].to] = 1;
    struct Move pair[] = { queen_move, moves[0] };
    order_quiet_moves(&root, pair, 2, &hints, 0, 1);
    expect_same_move(pair[0], moves[0]);
}

static void expect_first_root_move(struct Position position, const char *name)
{
    assert(prepare_root_moves(&position, root_moves) > 0);
    expect_same_move(root_moves[0].move, legal_move_named(position, name));
}

static void test_root_generation_order(void)
{
    struct Position position;
    set_start_position(&position);
    expect_first_root_move(position, "a2a3");
    position.side_to_move = BLACK;
    expect_first_root_move(position, "a7a6");

    /* b2-b3 opens the bishop's line to a1. The last legal move replaces it. */
    position = position_from_fen("7k/8/8/8/8/2b5/1P6/K2R4", "w", "-");
    expect_first_root_move(position, "a1a2");
    position = position_from_fen("1r3k1r/P5P1/8/8/8/8/8/K7", "w", "-");
    expect_first_root_move(position, "a7b8q");
    position = position_from_fen("k7/8/8/8/8/8/1p4p1/R5RK", "b", "-");
    expect_first_root_move(position, "b2a1q");
    /* Capturing the checking pawn en passant is a legal evasion. */
    position = position_from_fen("7k/8/8/3pP3/4K3/8/8/8", "w", "d6");
    expect_first_root_move(position, "e5d6");
}

static void test_root_ranking_ties(void)
{
    struct Position position;
    set_start_position(&position);
    struct RootMove roots[] = {
        { legal_move_named(position, "a2a3"), 10,  9, 0 },
        { legal_move_named(position, "b2b3"), 10, 12, 0 },
        { legal_move_named(position, "c2c3"), 10, 12, 0 },
        { legal_move_named(position, "d2d3"), 11,  0, 0 },
    };
    rank_root_moves(roots, 4);
    const char *expected[] = { "d2d3", "b2b3", "c2c3", "a2a3" };
    for (int i = 0; i < 4; i++)
        expect_same_move(roots[i].move, legal_move_named(position, expected[i]));
}

static void expect_queen_scout_nodes(struct Position *position, int ply, struct PositionHistory *history,
                                     struct SearchTable *table, int alpha, int beta,
                                     unsigned long long expected_nodes)
{
    struct SearchStats stats = { 0 };
    stats.table = table;
    struct SearchResult result;
    int success = negamax(position, 0, ply, SCOUT_NODE, alpha, beta, -1, NULL, history, NULL, &stats, &result);
    assert(success && result.score == -900 && stats.nodes == expected_nodes);
    assert(result.pv_length == 0);
}

static void test_quiescence_bounds(void)
{
    /* Black has one quiet evasion after Qh5+. A searched reply costs one
       node. A table cutoff at the same position costs zero. */
    struct Position root = position_from_fen("7k/8/5KQ1/8/8/8/8/8", "w", "-");
    struct Position checked = root;
    assert(play_uci_move(&checked, "g6h5"));
    struct PositionHistory history = { 0 };
    remember_position(&history, &root);
    remember_position(&history, &checked);
    clear_search_table(&table);
    expect_queen_scout_nodes(&checked, 1, &history, &table, -901, -900, 1);
    struct Move *evasion = find_saved_move(&table, &checked);
    assert(evasion != NULL);
    expect_same_move(*evasion, legal_move_named(checked, "h8g8"));
    struct TranspositionEntry *entry = find_table_entry(&table, &checked);
    assert(entry->static_eval == NO_STATIC_EVAL && entry->depth == 0);
    assert(entry->bound == BOUND_LOWER && entry->score == -900);
    expect_queen_scout_nodes(&checked, 1, &history, &table, -901, -900, 0); /* Lower = beta. */
    expect_queen_scout_nodes(&checked, 1, &history, &table, -902, -901, 0); /* Lower above beta. */
    expect_queen_scout_nodes(&checked, 1, &history, &table, -900, -899, 1); /* Lower too low. */
    expect_queen_scout_nodes(&checked, 1, &history, &table, -900, -899, 0); /* Upper = alpha. */
    /* A PV visit must find Kg8 even with a one-point window and a usable bound. */
    struct SearchStats stats = { 0 };
    stats.table = &table;
    struct SearchResult result;
    assert(negamax(&checked, 0, 1, PV_NODE, -901, -900, -1, NULL, &history, NULL, &stats, &result));
    assert(result.score == -900 && stats.nodes == 1);
    expect_move(result, "h8g8");

    clear_search_table(&table);
    expect_queen_scout_nodes(&checked, 1, &history, &table, -900, -899, 1);
    expect_queen_scout_nodes(&checked, 1, &history, &table, -901, -900, 1); /* Upper too high. */

    /* Two different White parents can reach the same checked board.
       Both routes can use the lower bound at a different ply. */
    struct Position other_parent = position_from_fen("7k/8/5K2/8/6Q1/8/8/8", "w", "-");
    history.count = 3;
    history.positions[1] = root;
    history.positions[2] = checked;
    expect_queen_scout_nodes(&checked, 2, &history, &table, -901, -900, 0);
    history.positions[1] = other_parent;
    expect_queen_scout_nodes(&checked, 2, &history, &table, -901, -900, 0);
    /* Clock 13 can reuse the evasion saved at clock 1. Clock 14 starts
       a new group, so Black has to play Kg8 again. */
    checked.halfmove_clock = 13;
    history.positions[2] = checked;
    expect_queen_scout_nodes(&checked, 2, &history, &table, -901, -900, 0);
    checked.halfmove_clock = 14;
    history.positions[2] = checked;
    expect_queen_scout_nodes(&checked, 2, &history, &table, -901, -900, 1);

    /* A depth -1 entry covers captures. In check we need depth 0 for
       evasions, so Black must play Kg8 before saving a usable bound. */
    seed_table_entry(&checked, NO_STATIC_EVAL, -900, -1, 2, BOUND_LOWER, 0, NULL);
    expect_queen_scout_nodes(&checked, 2, &history, &table, -901, -900, 1);
    expect_queen_scout_nodes(&checked, 2, &history, &table, -901, -900, 0);

    /* Black still has Kg8, but the fifty-move rule already draws this
       visit. Even an exact table entry must give way to that result. */
    checked.halfmove_clock = 99;
    seed_table_entry(&checked, NO_STATIC_EVAL, -900, 0, 2, BOUND_EXACT, 0, NULL);
    checked.halfmove_clock = 100;
    assert(find_table_entry(&table, &checked)->bound == BOUND_EXACT);
    stats.nodes = 0;
    assert(negamax(&checked, 0, 2, SCOUT_NODE, -901, -900,
                   -1, NULL, NULL, NULL, &stats, &result));
    assert(result.score == 0 && result.pv_length == 0 && stats.nodes == 0);
}

static void test_quiescence_pv(void)
{
    /* White has to play Qxd1. Black answers Rxd1 mate. Visit the same
       position four times so each search can use the preceding bounds. */
    struct Position position = position_from_fen("3r3k/8/8/8/6Q1/8/PP6/K2r4", "w", "-");
    struct Move queen = legal_move_named(position, "g4d1");
    struct Position child = position;
    assert(apply_move(&child, queen));
    struct Move rook = legal_move_named(child, "d8d1");
    struct PositionHistory history = { 0 };
    remember_position(&history, &position);
    clear_search_table(&table);
    struct SearchStats stats = { 0 };
    stats.table = &table;
    int score = -MATE_SCORE + 2;
    struct {
        int node_type, alpha, beta;
        unsigned long long nodes;
        int pv_length;
    } visits[] = {
        { SCOUT_NODE, score - 1, score, 2, 0 }, /* Search and save Qxd1. */
        { SCOUT_NODE, score - 1, score, 0, 0 }, /* The saved bound suffices. */
        { PV_NODE,    score - 1, score, 2, 1 }, /* Black only ties its alpha. */
        { PV_NODE, -INFINITE_SCORE, INFINITE_SCORE, 2, 2 }
    };
    for (size_t i = 0; i < sizeof(visits) / sizeof(visits[0]); i++) {
        struct SearchResult result;
        stats.nodes = 0;
        assert(negamax(&position, -1, 0, visits[i].node_type, visits[i].alpha, visits[i].beta,
                       -1, NULL, &history, NULL, &stats, &result));
        assert(result.score == score && stats.nodes == visits[i].nodes);
        assert(result.pv_length == visits[i].pv_length);
        if (result.pv_length >= 1)
            expect_same_move(result.pv[0], queen);
        if (result.pv_length == 2)
            expect_same_move(result.pv[1], rook);
        assert(history.count == 1);
    }
}

static void test_quiescence_move_selection(void)
{
    struct Move *moves = malloc(MAX_MOVES * sizeof(struct Move));
    assert(moves != NULL);
    /* Moving the knight uncovers the rook on h1. These checks are offered
       in square order at depth zero. One ply later the list is empty. */
    struct Position position = position_from_fen("7k/8/8/8/7N/8/8/K6R", "w", "-");
    int count = generate_quiescence_moves(&position, moves, 0, -1, NULL, NULL);
    const char *checks[] = { "h4g2", "h4f3", "h4f5", "h4g6" };
    assert(count == 4);
    for (int i = 0; i < count; i++)
        expect_same_move(moves[i], legal_move_named(position, checks[i]));
    assert(generate_quiescence_moves(&position, moves, -1, -1, NULL, NULL) == 0);

    /* Two pawn captures at depth -4. At -5 only c3 is a recapture,
       though a legal table move can precede it exactly once. */
    position = position_from_fen("7k/8/8/8/8/2p1p3/3P4/K7", "w", "-");
    struct Move left = legal_move_named(position, "d2c3");
    struct Move right = legal_move_named(position, "d2e3");
    assert(generate_quiescence_moves(&position, moves, -4, left.to, NULL, NULL) == 2);
    assert(generate_quiescence_moves(&position, moves, -5, left.to, NULL, NULL) == 1);
    expect_same_move(moves[0], left);
    count = generate_quiescence_moves(&position, moves, -5, left.to, &right, NULL);
    assert(count == 2);
    expect_same_move(moves[0], right);
    expect_same_move(moves[1], left);

    /* O-O would give check, but the quiet-check stage only offers the
       ordinary rook moves Rf1+ and Rh8+. */
    position = position_from_fen("5k2/8/8/8/8/8/8/4K2R", "w", "-");
    position.castling[WHITE_KINGSIDE] = 1;
    struct Move castle = legal_move_named(position, "e1g1");
    count = generate_quiescence_moves(&position, moves, 0, -1, NULL, NULL);
    assert(count == 2 && move_index(moves, count, &castle) < 0);
    expect_same_move(moves[0], legal_move_named(position, "h1f1"));
    expect_same_move(moves[1], legal_move_named(position, "h1h8"));
    free(moves);

    /* After ...Kh7, Qg7 is a non-capturing mate. At depth -1 it takes
       a table hint to offer that same move. */
    position = position_from_fen("8/7k/5K2/6Q1/8/8/8/8", "w", "-");
    struct Move mate = legal_move_named(position, "g5g7");
    int h7 = 55;
    clear_move_hints(&hints);
    hints.replies_at_ply[1] = &hints.continuation[BLACK_KING][h7];
    struct SearchStats stats = { 0 };
    struct SearchResult result;
    assert(negamax(&position, -1, 1, PV_NODE, 899, INFINITE_SCORE, h7, NULL,
                   NULL, &hints, &stats, &result));
    assert(result.score == 900 && stats.nodes == 0);
    assert(negamax(&position, 0, 1, PV_NODE, 899, INFINITE_SCORE, h7, NULL,
                   NULL, &hints, &stats, &result));
    assert(result.score == MATE_SCORE - 2);
    expect_move(result, "g5g7");
    assert(negamax(&position, -5, 1, PV_NODE, 899, INFINITE_SCORE, h7, &mate,
                   NULL, &hints, &stats, &result));
    assert(result.score == MATE_SCORE - 2);
    expect_move(result, "g5g7");

    position = position_from_fen("7k/2p5/5K2/8/8/8/8/7R", "b", "-");
    assert(negamax(&position, -5, 1, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE, -1, NULL,
                   NULL, NULL, &stats, &result));
    expect_move(result, "h8g8");
}

static void test_quiescence_capture_order(void)
{
    struct Move *moves = malloc(MAX_MOVES * sizeof(struct Move));
    assert(moves != NULL);

    /* The rook sees d2, b4, then g4. Swapping the queen capture on g4
       with d2 leaves b4 first among the two pawn captures. */
    struct Position position = position_from_fen("7k/8/8/8/1p1R2q1/8/3p4/K7", "w", "-");
    int count = generate_quiescence_moves(&position, moves, -1, -1, NULL, NULL);
    assert(count == 3);
    expect_same_move(moves[0], legal_move_named(position, "d4g4"));
    expect_same_move(moves[1], legal_move_named(position, "d4b4"));
    expect_same_move(moves[2], legal_move_named(position, "d4d2"));

    /* The e8 rook pins the e3 knight. Its capture of the g4 queen still
       displaces b2xc3, then disappears when we check king safety. */
    position = position_from_fen("4r2k/8/8/8/6q1/2p1N1p1/1P5P/4K3", "w", "-");
    count = generate_quiescence_moves(&position, moves, -1, -1, NULL, NULL);
    assert(count == 2);
    expect_same_move(moves[0], legal_move_named(position, "h2g3"));
    expect_same_move(moves[1], legal_move_named(position, "b2c3"));

    /* At the ply limit each child gets its material score immediately.
       Winning the first pawn is enough to reach beta in one node. */
    struct SearchStats stats = { 0 };
    struct SearchResult result;
    int beta = search_leaf_score(&position, 0) + 1;
    assert(negamax(&position, -1, MAX_SEARCH_PLY - 1, PV_NODE, beta - 1, beta,
                   -1, NULL, NULL, NULL, &stats, &result));
    assert(stats.nodes == 1 && result.score >= beta);
    expect_move(result, "h2g3");

    /* At recapture-only depth the winning knight capture on g2 drops out.
       Its swap still decides which pawn gets the first try on e4. */
    position = position_from_fen("7k/8/8/8/4p2N/3P1P2/6q1/K7", "w", "-");
    struct Move left_pawn = legal_move_named(position, "d3e4");
    count = generate_quiescence_moves(&position, moves, -5, left_pawn.to, NULL, NULL);
    assert(count == 2);
    expect_same_move(moves[0], legal_move_named(position, "f3e4"));
    expect_same_move(moves[1], left_pawn);
    free(moves);
}

static void test_main_capture_futility(void)
{
    /* White tries Ka2 first and cxd4 second. Material is even, so the depth-zero
       estimate for taking a pawn is 0 + 208 + 424, before capture history. */
    struct Position position = position_from_fen("6nk/8/8/8/3p4/2P5/8/KN6", "w", "-");
    struct Move step = legal_move_named(position, "a1a2");
    struct Move capture = legal_move_named(position, "c3d4");
    struct {
        int depth, alpha, history, searched_capture;
    } cases[] = {
        { 1, 632,  0, 1 },  /* Equality keeps the capture. */
        { 1, 633,  0, 0 },
        { 1, 632, -6, 1 },  /* -6 / 7 rounds toward zero. */
        { 1, 632, -7, 0 },
        { 1, 633,  7, 1 },
        { 2, 633,  0, 0 },  /* The base reduction still leaves zero plies. */
        { 3, 770,  0, 1 },  /* One estimated ply adds 138. */
        { 3, 771,  0, 0 }
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        clear_move_hints(&hints);
        hints.capture_history[WHITE_PAWN][capture.to][WHITE_PAWN] = cases[i].history;
        struct SearchStats stats = { 0 };
        stats.root_window = 39;
        struct SearchResult result;
        int alpha = cases[i].alpha;
        assert(negamax(&position, cases[i].depth, 1, SCOUT_NODE, alpha, alpha + 1,
                       -1, &step, NULL, &hints, &stats, &result));
        /* Both scores fail low, so neither move becomes a line. The score
           shows whether the capture was searched (100) or skipped (0). */
        assert(result.pv_length == 0);
        assert(result.score == (cases[i].searched_capture ? 100 : 0));
    }

    /* Put the black king on e5. Now cxd4+ forces a reply even with alpha
       above 632. The three played moves are Ka2, cxd4+, and ...Kxd4. */
    position = position_from_fen("6n1/8/8/4k3/3p4/2P5/8/KN6", "w", "-");
    struct SearchStats stats = { 0 };
    struct SearchResult result;
    assert(negamax(&position, 1, 1, SCOUT_NODE, 633, 634, -1, &step, NULL, NULL, &stats, &result));
    assert(stats.nodes == 3);
}

static void test_quiescence_futility(void)
{
    /* cxd4 is the only capture. The test evaluator gives zero for equal
       material. In reference units the margin plus one pawn is 139 + 208. */
    struct Position position = position_from_fen("7k/8/8/8/3p4/2P5/8/K7", "w", "-");
    struct SearchStats stats = { 0 };
    struct SearchResult result;
    int d4 = 27;
    assert(negamax(&position, -1, 1, PV_NODE, 346, 347, -1, NULL, NULL, NULL, &stats, &result));
    assert(stats.nodes == 1 && result.score == 100);
    stats.nodes = 0;
    assert(negamax(&position, -1, 1, PV_NODE, 347, 348, -1, NULL, NULL, NULL, &stats, &result));
    assert(stats.nodes == 0 && result.score == 347 && result.pv_length == 0);

    /* On the very same board, a preceding move to d4 makes this a recapture. */
    assert(negamax(&position, -1, 1, PV_NODE, 347, 348, d4, NULL, NULL, NULL, &stats, &result));
    assert(stats.nodes == 1 && result.score == 100);

    /* A table bound can raise stand pat. The futility base still uses zero. */
    clear_search_table(&table);
    stats.table = &table;
    struct PositionHistory history = { 0 };
    remember_position(&history, &position);
    seed_table_entry(&position, 0, 80, 0, 1, BOUND_LOWER, 0, NULL);
    stats.nodes = 0;
    assert(negamax(&position, -1, 1, PV_NODE, 347, 348, -1, NULL, &history, NULL, &stats, &result));
    assert(stats.nodes == 0 && result.score == 347);
    /* A scout can reuse that bound even after a different move to d4. */
    assert(negamax(&position, -4, 1, SCOUT_NODE, 347, 348, d4, NULL, &history, NULL, &stats, &result));
    assert(stats.nodes == 0 && result.score == 347);

    /* The reference protects a base of -10000. One point above it,
       the estimate can take effect again. */
    seed_table_entry(&position, -10139, 0, 0, 1, BOUND_NONE, 0, NULL);
    assert(negamax(&position, -1, 1, PV_NODE, 347, 348, -1, NULL, NULL, NULL, &stats, &result));
    assert(stats.nodes == 1);
    seed_table_entry(&position, -10138, 0, 0, 1, BOUND_NONE, 0, NULL);
    stats.nodes = 0;
    assert(negamax(&position, -1, 1, PV_NODE, 347, 348, -1, NULL, NULL, NULL, &stats, &result));
    assert(stats.nodes == 0 && result.score == -9791);
    stats.table = NULL;

    /* Defending d4 with a pawn on e5 brings the base down to 39.
       At equality an even pawn exchange fails the one-point SEE test. */
    position = position_from_fen("7k/8/8/4p3/3p4/2P5/8/K7", "w", "-");
    assert(negamax(&position, -1, 1, PV_NODE, 39, 40, -1, NULL, NULL, NULL, &stats, &result));
    assert(stats.nodes == 0 && result.score == 39 && result.pv_length == 0);
    assert(negamax(&position, -1, 1, PV_NODE, 38, 39, -1, NULL, NULL, NULL, &stats, &result));
    assert(stats.nodes > 0);

    /* Moving the black king to e5 turns cxd4 into a check. */
    position = position_from_fen("8/8/8/4k3/3p4/2P5/8/K7", "w", "-");
    stats.nodes = 0;
    assert(negamax(&position, -1, 1, PV_NODE, 347, 348, -1, NULL, NULL, NULL, &stats, &result));
    assert(stats.nodes > 1);

    /* En passant lands on an empty square, so its victim allowance is zero. */
    position = position_from_fen("7k/8/8/3pP3/8/8/8/K7", "w", "d6");
    stats.nodes = 0;
    assert(negamax(&position, -1, 1, PV_NODE, 347, 348, -1, NULL, NULL, NULL, &stats, &result));
    assert(stats.nodes == 0 && result.score == 139);

    /* The rook has three undefended pawns to take. Rd4xd6 is the third
       candidate. A previous move to d6 allows it past the count limit. */
    position = position_from_fen("7k/8/3p4/8/1p1R1p2/8/8/K7", "w", "-");
    int d6 = 43;
    for (int recapture = 0; recapture <= 1; recapture++) {
        stats.nodes = 0;
        assert(negamax(&position, -1, 1, PV_NODE, 0, 1000, recapture ? d6 : -1,
                       NULL, NULL, NULL, &stats, &result));
        assert(result.score == 300 && stats.nodes == (recapture ? 3u : 2u));
    }
}

static void test_position_corrections(void)
{
    struct Position position;
    set_start_position(&position);
    struct CorrectionIndex index = correction_index(&position);
    assert(index.pawn == 2985 && index.minor == 13570);
    assert(index.non_pawn[WHITE] == 4044 && index.non_pawn[BLACK] == 4978);
    static struct CorrectionHistory history[2];
    clear_search_table(&table);
    struct SearchStats stats = { 0 };
    stats.table = &table;
    stats.corrections = history;

    /* Give the balanced starting position a known underestimate. At depth
       one a quiet move scores zero. The error of 512 earns a bonus of 64. */
    seed_table_entry(&position, -512, 0, EVAL_ONLY_DEPTH, 0, BOUND_NONE, 0, NULL);
    struct SearchResult result;
    assert(negamax(&position, 1, 0, PV_NODE, -1000, 1000,
                   -1, NULL, NULL, NULL, &stats, &result));
    assert(result.score == 0 && history[WHITE].pawn[index.pawn] == 8);
    assert(find_table_entry(&table, &position)->static_eval == -512);

    assert(history[WHITE].minor[index.minor] == 75);
    assert(history[WHITE].non_pawn[WHITE][4044] == 64);
    assert(history[WHITE].non_pawn[BLACK][4978] == 64);
    assert(evaluation_correction(&history[WHITE], index) == 17);

    /* After e4 e5 all three entries for non-pawn pieces still match. */
    struct Position pawn_moves = position;
    assert(play_uci_move(&pawn_moves, "e2e4"));
    assert(play_uci_move(&pawn_moves, "e7e5"));
    assert(correction_index(&pawn_moves).minor == index.minor);
    assert(correction_index(&pawn_moves).pawn != index.pawn);
    search_at_horizon(pawn_moves, 2, -100, 100, 12, &stats);

    assert(play_uci_move(&position, "g1f3"));
    assert(correction_index(&position).pawn == index.pawn);
    search_at_horizon(position, 1, -100, 100, 0, &stats); /* Black has its own row. */
    assert(play_uci_move(&position, "g8f6"));
    assert(correction_index(&position).minor == 12835);
    search_at_horizon(position, 2, -100, 100, 5, &stats);
    assert(stats.static_eval_at_ply[2] == 5);
    assert(find_table_entry(&table, &position)->static_eval == 0);
    search_at_horizon(position, 2, -100, 100, 5, &stats);
    assert(stats.static_eval_at_ply[2] == 5);
    assert(history[WHITE].pawn[index.pawn] == 8);
    assert(play_uci_move(&position, "e2e4"));
    assert(correction_index(&position).pawn != index.pawn);

    /* A lower bound below the estimate and an upper bound above it
       leave the entry alone. A lower upper bound teaches a decrease. */
    assert(correction_bonus(100, 90, 2, 90, 1) == 0);
    assert(correction_bonus(100, 110, 2, 200, 0) == 0);
    int bonus = correction_bonus(100, -924, 2, 200, 0);
    assert(bonus == -256);
    update_corrections(&history[WHITE], index, bonus);
    assert(history[WHITE].pawn[index.pawn] == -26);
    assert(history[WHITE].minor[index.minor] == -246);
    assert(history[WHITE].non_pawn[WHITE][4044] == -208);
    assert(history[WHITE].non_pawn[BLACK][4978] == -208);
    assert(evaluation_correction(&history[WHITE], index) == -55); /* Round the sum once. */
    assert(corrected_static_eval(TABLEBASE_LOSS + 1, evaluation_correction(&history[WHITE], index)) == TABLEBASE_LOSS + 1);

    /* Winning the queen with Rxg1 says little about the pawn structure. */
    position = position_from_fen("7k/8/8/8/8/8/8/KR4q1", "w", "-");
    assert(correction_index(&position).pawn == 6954);
    assert(negamax(&position, 1, 0, PV_NODE, -1000, 1000,
                   -1, NULL, NULL, NULL, &stats, &result));
    expect_move(result, "b1g1");
    assert(history[WHITE].pawn[6954] == 0 && history[WHITE].minor[0] == 0);

    position = position_from_fen("7k/8/5K2/7Q/8/8/8/8", "b", "-");
    assert(negamax(&position, 1, 0, PV_NODE, -1000, 1000,
                   -1, NULL, NULL, NULL, &stats, &result));
    expect_move(result, "h8g8");
    assert(history[BLACK].pawn[6954] == 0 && history[BLACK].minor[0] == 0);

    /* bxa8=N removes Black's bishop and adds White's knight on a8. */
    position = position_from_fen("b6k/1P6/8/8/8/8/8/7K", "w", "-");
    assert(correction_index(&position).minor == 11819);
    assert(play_uci_move(&position, "b7a8n"));
    assert(correction_index(&position).minor == 13924);
    assert(correction_index(&position).pawn == 6954);
}

static void test_rook_correction(void)
{
    /* Compare two legal choices for the same white rook. In both
       positions it is Black's turn and neither player can win material. */
    struct Position root = position_from_fen("6rk/8/8/8/8/8/8/KR6", "w", "-");
    struct Position second_rank = root;
    struct Position third_rank = root;
    assert(play_uci_move(&second_rank, "b1b2"));
    assert(play_uci_move(&third_rank, "b1b3"));
    struct CorrectionIndex first = correction_index(&second_rank);
    struct CorrectionIndex second = correction_index(&third_rank);
    assert(first.pawn == second.pawn && first.minor == second.minor);
    assert(first.non_pawn[WHITE] == 5026 && second.non_pawn[WHITE] == 7819);
    assert(first.non_pawn[BLACK] == 375 && second.non_pawn[BLACK] == 375);

    static struct CorrectionHistory history[2];
    update_corrections(&history[BLACK], first, 64);
    struct SearchStats stats = { 0 };
    stats.corrections = history;
    search_at_horizon(second_rank, 1, -100, 100, 17, &stats);
    search_at_horizon(third_rank, 1, -100, 100, 13, &stats);
    assert(corrected_static_eval(-TABLEBASE_LOSS - 1, evaluation_correction(&history[BLACK], first)) == -TABLEBASE_LOSS - 1);
}

static void test_stand_pat_score(void)
{
    struct Position position;
    set_start_position(&position);
    clear_search_table(&table);
    struct SearchStats stats = { 0 };
    stats.table = &table;

    /* No capture is possible here. Each search returns its starting score. */
    struct {
        enum ScoreBound bound;
        int saved;
        int expected;
    } cases[] = {
        { BOUND_NONE,   40,   0 },
        { BOUND_LOWER,  40,  40 }, { BOUND_LOWER, -40,   0 },
        { BOUND_UPPER,  40,   0 }, { BOUND_UPPER, -40, -40 },
        { BOUND_EXACT,  40,  40 }, { BOUND_EXACT, -40, -40 }
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        seed_table_entry(&position, 0, cases[i].saved, 0, 1, cases[i].bound, 0, NULL);
        struct SearchResult result = search_at_horizon(position, 1, -100, 100,
                                                       cases[i].expected, &stats);
        assert(stats.nodes == 0 && result.pv_length == 0);
        assert(stats.static_eval_at_ply[1] == 0);
        assert(find_table_entry(&table, &position)->static_eval == 0);
    }

    /* A lower bound can settle a visit before Rxg1. With a higher beta
       the same board and bound still let White discover the capture. */
    position = position_from_fen("7k/8/8/8/8/8/8/KR4q1", "w", "-");
    seed_table_entry(&position, -400, 100, 1, 1, BOUND_LOWER, 0, NULL);
    struct SearchResult result = search_at_horizon(position, 1, 0, 100, 100, &stats);
    assert(stats.nodes == 0 && result.pv_length == 0);
    result = search_at_horizon(position, 1, 0, 501, 500, &stats);
    assert(stats.nodes == 1 && result.pv_length == 1);
    expect_move(result, "b1g1");
    assert(find_table_entry(&table, &position)->static_eval == -400);

    /* Black is in check. Even a high saved score cannot stand in for Kg8. */
    position = position_from_fen("7k/8/5K2/7Q/8/8/8/8", "b", "-");
    seed_table_entry(&position, NO_STATIC_EVAL, 100, 1, 1, BOUND_LOWER, 0, NULL);
    result = search_at_horizon(position, 1, -901, 100, -900, &stats);
    assert(stats.nodes == 1);
    expect_move(result, "h8g8");
}

static void test_first_stand_pat_cutoff(void)
{
    /* White can take the queen on g1. A low beta can end the search
       before White plays Rxg1. Keep the raw score and the bound apart. */
    struct Position position = position_from_fen("7k/8/8/8/8/8/8/KR4q1", "w", "-");
    clear_search_table(&table);
    static struct CorrectionHistory corrections[2];
    struct SearchStats stats = { 0 };
    stats.table = &table;
    stats.corrections = corrections;
    struct CorrectionIndex index = correction_index(&position);
    update_corrections(&corrections[WHITE], index, 64); /* Adds 17 to -400. */
    struct SearchResult result = search_at_horizon(position, 1, -384, -383, -383, &stats);
    assert(stats.nodes == 0 && result.pv_length == 0);
    struct TranspositionEntry *entry = find_table_entry(&table, &position);
    assert(entry != NULL && entry->static_eval == -400 && entry->score == -383);
    assert(entry->bound == BOUND_LOWER && entry->depth == EVAL_ONLY_DEPTH);
    assert(!entry->pv && entry->move.from == -1);
    int score;
    assert(!scout_table_bound(entry, &position, 0, 1, -383, &score));

    /* With a smaller correction, the saved lower bound still reaches beta.
       With beta one point higher, White must try the capture. */
    stats.corrections = NULL;
    result = search_at_horizon(position, 1, -384, -383, -383, &stats);
    assert(stats.nodes == 0 && result.pv_length == 0);
    result = search_at_horizon(position, 1, -383, -382, 500, &stats);
    expect_move(result, "b1g1");
    assert(stats.nodes == 1 && entry->depth == 0);
}

static void test_saved_static_eval(void)
{
    /* Before Rxg1, White is down a queen for a rook. After the capture,
       White is a rook ahead. The table must be able to return both scores. */
    struct Position position = position_from_fen("7k/8/8/8/8/8/8/KR4q1", "w", "-");
    clear_search_table(&table);
    struct SearchStats stats = { 0 };
    stats.table = &table;
    struct PositionHistory history = { 0 };
    remember_position(&history, &position);
    struct SearchResult result;
    /* Rxg1 ties alpha. Its score supplies an upper bound and the PV stays empty. */
    assert(negamax(&position, 0, 0, PV_NODE, 500, 502,
                   -1, NULL, &history, NULL, &stats, &result));
    assert(result.pv_length == 0);
    assert(find_saved_move(&table, &position) == NULL);
    struct TranspositionEntry *entry = find_table_entry(&table, &position);
    assert(entry != NULL && entry->bound == BOUND_UPPER && entry->depth == 0);
    assert(entry->static_eval == -400 && entry->score == 500);
    assert(negamax(&position, 0, 0, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                   -1, NULL, &history, NULL, &stats, &result));
    expect_move(result, "b1g1");
    struct Move *capture = find_saved_move(&table, &position);
    assert(capture != NULL);
    expect_same_move(*capture, result.pv[0]);
    /* Returning only an upper bound on the next visit preserves Rxg1. */
    assert(negamax(&position, 0, 0, PV_NODE, 500, 502,
                   -1, NULL, &history, NULL, &stats, &result));
    capture = find_saved_move(&table, &position);
    assert(capture != NULL);
    expect_same_move(*capture, legal_move_named(position, "b1g1"));
    assert(entry->bound == BOUND_UPPER && entry->score == 500 && result.score == 500);
    int count = saved_position_count();
    assert(search_static_eval(&position, 0, find_table_entry(&table, &position), stats.nodes) == -400);
    assert(saved_position_count() == count);
    position.halfmove_clock = 13;
    assert(find_saved_move(&table, &position) == capture);
    assert(search_static_eval(&position, 0, find_table_entry(&table, &position), stats.nodes) == -400);
    assert(saved_position_count() == count);
    position.halfmove_clock = 14;
    assert(find_saved_move(&table, &position) == NULL);
    assert(search_static_eval(&position, 0, find_table_entry(&table, &position), stats.nodes) == -400);
    assert(saved_position_count() == count);
    search_at_horizon(position, 0, -401, -400, -400, &stats);
    assert(saved_position_count() == count + 1);
    position.halfmove_clock = 21;
    assert(search_static_eval(&position, 0, find_table_entry(&table, &position), stats.nodes) == -400);
    assert(saved_position_count() == count + 1);
    position.halfmove_clock = 22;
    assert(find_table_entry(&table, &position) == NULL);
}

static void test_table_groups(void)
{
    /* The reference's 1 MiB table puts these keys on opposite sides of
       the first group boundary. The low half supplies the deciding carry. */
    assert(TABLE_GROUPS == 7943);
    assert(table_group_index(0) == 0);
    assert(table_group_index(UINT64_C(0x8403391424bde)) == 0);
    assert(table_group_index(UINT64_C(0x8403391424bdf)) == 1);
    assert(table_group_index(UINT64_MAX) == 7942);

    struct Position start;
    set_start_position(&start);
    int clocks[] = { 0, 13, 14, 21, 22 };
    int groups[] = { 4454, 4454, 4826, 4826, 7069 };
    for (int i = 0; i < 5; i++) {
        start.halfmove_clock = clocks[i];
        assert(table_group_index(search_table_key(&start)) == groups[i]);
    }
}

static void test_transposition_entry(void)
{
    struct Position position = position_from_fen("7k/8/8/8/8/8/8/KR4q1", "w", "-");
    clear_search_table(&table);
    struct SearchStats stats = { 0 };
    stats.table = &table;
    struct SearchResult result;
    /* Main search saves the raw evaluation before reducing this PV visit
       to quiescence. Stand pat then reaches beta on a table hit. */
    assert(negamax(&position, 1, 1, PV_NODE, -401, -400,
                   -1, NULL, NULL, NULL, &stats, &result));
    assert(result.score == -400 && stats.nodes == 0);
    struct TranspositionEntry *entry = find_table_entry(&table, &position);
    assert(entry != NULL && entry->bound == BOUND_NONE && entry->move.from == -1);
    assert(entry->static_eval == -400 && entry->depth == EVAL_ONLY_DEPTH && entry->pv);

    /* The same capture scores 500 in three windows. The window decides
       what the caller has learned. A later fail-low keeps the old move. */
    int windows[][2] = { { 499, 500 }, { 500, 501 }, { 499, 501 } };
    enum ScoreBound expected[] = { BOUND_LOWER, BOUND_UPPER, BOUND_EXACT };
    struct Move capture = legal_move_named(position, "b1g1");
    for (int i = 0; i < 3; i++) {
        assert(negamax(&position, 1, 0, PV_NODE, windows[i][0], windows[i][1],
                       -1, NULL, NULL, NULL, &stats, &result));
        entry = find_table_entry(&table, &position);
        assert(entry != NULL && entry->bound == expected[i] && entry->depth == 1);
        assert(entry->static_eval == -400 && entry->score == 500);
        expect_same_move(entry->move, capture);
    }
}

static void test_table_group_replacement(void)
{
    clear_search_table(&table);
    struct Position position = position_from_fen("7k/8/8/8/8/8/8/KR4q1", "w", "-");
    struct Move capture = legal_move_named(position, "b1g1");
    seed_table_entry(&position, -400, 500, 1, 0, BOUND_EXACT, 1, &capture);
    /* These three boards share group 6669 with the saved rook capture.
       At equal depth and age, the first occupied slot loses the tie. */
    char *boards[] = {
        "7k/5p2/1P6/8/8/8/2P5/KR4q1",
        "7k/7p/7P/8/8/8/7P/KR4q1",
        "7k/8/2P5/8/8/pP6/8/KR4q1"
    };
    struct Position start;
    set_start_position(&start);
    seed_table_entry(&start, 27, 27, 1, 0, BOUND_EXACT, 0, NULL);
    assert(table_group_index(search_table_key(&position)) == 6669);
    struct TranspositionEntry *entry;
    for (int i = 0; i < 3; i++) {
        struct Position fresh = position_from_fen(boards[i], "w", "-");
        assert(table_group_index(search_table_key(&fresh)) == 6669);
        assert(find_table_entry(&table, &fresh) == NULL);
        assert(find_saved_move(&table, &position) != NULL);
        seed_table_entry(&fresh, 0, 0, 1, 0, BOUND_UPPER, 0, NULL);
        entry = find_table_entry(&table, &fresh);
        assert(entry != NULL && entry->static_eval == 0);
        assert(entry->bound == BOUND_UPPER && entry->move.from == -1);
    }
    assert(find_table_entry(&table, &position) == NULL);
    assert(find_table_entry(&table, &start)->score == 27);

    /* The recycled slot belongs to a different board. Even the shallowest
       stand-pat result starts a new entry, with no move inherited. */
    seed_table_entry(&position, -400, -400, EVAL_ONLY_DEPTH, 0, BOUND_LOWER, 0, NULL);
    entry = find_table_entry(&table, &position);
    assert(entry->depth == EVAL_ONLY_DEPTH && entry->score == -400);
    assert(entry->bound == BOUND_LOWER && entry->move.from == -1);

    /* Across the wrap from 31 to 0, the old depth-ten result is worth two.
       A hit refreshes the depth-four entry. The new depth-three entry
       also survives when the fourth board needs a slot. */
    clear_search_table(&table);
    table.generation = 31;
    struct Position four = position_from_fen(boards[0], "w", "-");
    struct Position three = position_from_fen(boards[1], "w", "-");
    struct Position incoming = position_from_fen(boards[2], "w", "-");
    seed_table_entry(&position, 0, 500, 10, 0, BOUND_EXACT, 1, &capture);
    entry = find_table_entry(&table, &position);
    seed_table_entry(&four, 0, 140, 4, 0, BOUND_LOWER, 0, NULL);
    begin_table_search(&table);
    assert(table.generation == 0);
    assert(replacement_value(entry, table.generation) == 2);
    assert(find_table_entry(&table, &four)->score == 140);
    seed_table_entry(&three, 0, 130, 3, 0, BOUND_UPPER, 0, NULL);
    seed_table_entry(&incoming, 0, 0, EVAL_ONLY_DEPTH, 0, BOUND_NONE, 0, NULL);
    assert(find_table_entry(&table, &position) == NULL);
    assert(find_table_entry(&table, &four)->score == 140);
    assert(find_table_entry(&table, &three)->score == 130);
    assert(find_table_entry(&table, &incoming)->move.from == -1);

    /* Now all entries are current. At depths five, four and three,
       it is the third slot that gives way. */
    seed_table_entry(&incoming, 0, 150, 5, 0, BOUND_EXACT, 0, NULL);
    seed_table_entry(&position, 0, 500, 1, 0, BOUND_LOWER, 0, &capture);
    assert(find_table_entry(&table, &three) == NULL);
    assert(find_table_entry(&table, &four)->score == 140);
    assert(find_table_entry(&table, &incoming)->score == 150);

    /* A miss selects the depth-one entry without evicting it. A deeper
       search then updates that occupant. The waiting writer still uses
       the slot it chose, and the capture belongs to the displaced board. */
    struct TableProbe waiting = probe_search_table(&table, &three, NULL);
    assert(!waiting.saved.occupied && waiting.slot == find_table_entry(&table, &position));
    seed_table_entry(&position, 0, 510, 12, 0, BOUND_EXACT, 0, &capture);
    assert(probe_search_table(&table, &three, NULL).slot == find_table_entry(&table, &four));
    save_search_result(&waiting, 0, 130, 1, 0, BOUND_UPPER, 0, NULL);
    assert(find_table_entry(&table, &position) == NULL);
    assert(find_table_entry(&table, &three)->score == 130);
    assert(find_saved_move(&table, &three) == NULL);
    assert(find_table_entry(&table, &four)->score == 140);
}

static void test_parent_saves_to_its_original_slot(void)
{
    struct Position parent = position_from_fen("4k3/8/8/8/8/8/8/Q2qK3", "w", "-");
    struct Move capture = legal_move_named(parent, "a1d1");
    struct Position child = parent;
    assert(apply_move(&child, capture));
    assert(table_group_index(search_table_key(&parent)) == 5501);
    assert(table_group_index(search_table_key(&child)) == 5501);

    /* White is in check, so it has no static evaluation to save before
       Qxd1. Black writes the first empty slot. White writes there on return. */
    for (int depth = 0; depth <= 1; depth++) {
        clear_search_table(&table);
        struct SearchStats stats = { 0 };
        stats.table = &table;
        struct SearchResult result;
        assert(negamax(&parent, depth, 0, PV_NODE, 899, 900, -1, &capture,
                       NULL, NULL, &stats, &result));
        assert(result.score == 900 && stats.nodes == 1);
        expect_same_move(result.pv[0], capture);
        struct TranspositionEntry *entry = find_table_entry(&table, &parent);
        assert(entry == &table.groups[5501].entries[0] && entry->depth == depth);
        assert(find_table_entry(&table, &child) == NULL && saved_position_count() == 1);
    }

    /* Another visit to the same board can save a deeper bound before the
       first visit returns. Its reader keeps the old score. Its writer must
       respect the new depth, even while updating the move. */
    clear_search_table(&table);
    seed_table_entry(&parent, NO_STATIC_EVAL, 10, 1, 0, BOUND_UPPER, 0, NULL);
    struct TableProbe first = probe_search_table(&table, &parent, NULL);
    seed_table_entry(&parent, NO_STATIC_EVAL, 60, 6, 0, BOUND_LOWER, 0, NULL);
    save_search_result(&first, NO_STATIC_EVAL, 20, 2, 0, BOUND_LOWER, 0, &capture);
    assert(first.saved.depth == 1 && first.saved.score == 10 && first.saved.move.from == -1);
    assert(first.slot->depth == 6 && first.slot->score == 60);
    expect_same_move(first.slot->move, capture);
}

static void test_table_replacement(void)
{
    struct Position position = position_from_fen("7k/8/8/8/8/8/8/KR4q1", "w", "-");
    struct Move capture = legal_move_named(position, "b1g1");
    clear_search_table(&table);
    struct SearchStats stats = { 0 };
    stats.table = &table;

    /* Rxg1 wins the queen at the horizon. Remember the move while keeping
       the depth-six score and evaluation already saved for this board. */
    seed_table_entry(&position, -400, -380, 6, 0, BOUND_UPPER, 0, NULL);
    struct SearchResult result;
    assert(negamax(&position, 0, 0, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                   -1, NULL, NULL, NULL, &stats, &result));
    expect_move(result, "b1g1");
    assert(result.score == 500);
    struct TranspositionEntry *entry = find_table_entry(&table, &position);
    assert(entry->score == -380 && entry->depth == 6 && entry->bound == BOUND_UPPER);
    expect_same_move(entry->move, capture);

    /* Start each row with a depth-six result. The incoming PV mark gives
       two plies of credit. An incoming exact score always replaces it. */
    struct {
        int depth, pv;
        enum ScoreBound bound;
        int replaces;
    } cases[] = {
        { 2, 0, BOUND_LOWER, 0 },
        { 3, 0, BOUND_LOWER, 1 },
        { 0, 1, BOUND_LOWER, 0 },
        { 1, 1, BOUND_LOWER, 1 },
        { 0, 0, BOUND_EXACT, 1 }
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        seed_table_entry(&position, -400, -380, 6, 0, BOUND_UPPER, 0, &capture);
        seed_table_entry(&position, -390, 500, cases[i].depth, 0,
                         cases[i].bound, cases[i].pv, NULL);
        if (cases[i].replaces) {
            assert(entry->static_eval == -390 && entry->score == 500);
            assert(entry->depth == cases[i].depth && entry->bound == cases[i].bound);
            assert(entry->pv == cases[i].pv);
        } else {
            assert(entry->static_eval == -400 && entry->score == -380);
            assert(entry->depth == 6 && entry->bound == BOUND_UPPER && !entry->pv);
        }
        expect_same_move(entry->move, capture);
    }
}

static void test_scout_table_cutoff(void)
{
    /* Equal rooks keep this scout within the depth-one razoring margin. */
    struct Position position = position_from_fen("7k/8/8/8/8/8/8/KR4r1", "w", "-");
    clear_search_table(&table);
    struct SearchStats stats = { 0 };
    stats.table = &table;
    struct SearchResult result;

    /* A cold search plays Rxg1. Repeating its one-point question at
       the same depth returns the lower bound without playing a move. */
    for (int visit = 0; visit < 2; visit++) {
        stats.nodes = 0;
        assert(negamax(&position, 1, 1, SCOUT_NODE, 499, 500,
                       -1, NULL, NULL, NULL, &stats, &result));
        assert(result.score == 500);
        if (visit == 0) {
            assert(stats.nodes == 1);
            expect_move(result, "b1g1");
        } else {
            assert(stats.nodes == 0 && result.pv_length == 0);
        }
    }
    /* The PV visit still needs the line, even for that same window. */
    stats.nodes = 0;
    assert(negamax(&position, 1, 1, PV_NODE, 499, 500,
                   -1, NULL, NULL, NULL, &stats, &result));
    assert(stats.nodes > 0);
    expect_move(result, "b1g1");

    /* Each row asks for depth one with a saved value of 500. */
    struct {
        enum ScoreBound bound;
        int saved_depth, beta, clock, cutoff;
    } cases[] = {
        { BOUND_NONE,  2, 500,  0, 0 },
        { BOUND_LOWER, 0, 500,  0, 0 },
        { BOUND_LOWER, 1, 501,  0, 0 },
        { BOUND_LOWER, 1, 499,  0, 0 },
        { BOUND_LOWER, 2, 499,  0, 1 },
        { BOUND_UPPER, 2, 500,  0, 0 },
        { BOUND_UPPER, 1, 501,  0, 1 },
        { BOUND_EXACT, 1, 499,  0, 0 },
        { BOUND_EXACT, 1, 501,  0, 1 },
        { BOUND_EXACT, 1, 500, 89, 1 },
        { BOUND_EXACT, 1, 500, 90, 0 }
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        position.halfmove_clock = cases[i].clock;
        seed_table_entry(&position, 0, 500, cases[i].saved_depth, 1,
                         cases[i].bound, 0, NULL);
        stats.nodes = 0;
        int beta = cases[i].beta;
        assert(negamax(&position, 1, 1, SCOUT_NODE, beta - 1, beta,
                       -1, NULL, NULL, NULL, &stats, &result));
        assert(result.score == 500);
        assert((stats.nodes == 0) == cases[i].cutoff);
    }
}

static void test_checked_capture_cutoff(void)
{
    /* The rook checks Kh1. White can take it on h2 or escape to g1. */
    char *checked = "7k/8/8/8/8/8/7r/7K";
    const int must_search = INT_MIN;
    struct {
        char *board, *move;
        int node_type, depth, saved_depth;
        enum ScoreBound bound;
        int beta, saved_score, cutoff_score;
    } cases[] = {
        { checked, "h1h2", SCOUT_NODE, 4,  0, BOUND_LOWER, 100, 650, 501 },
        { checked, "h1h2", CUT_NODE,   4,  0, BOUND_EXACT, 100, 501, 501 },
        { checked, "h1h2", SCOUT_NODE, 4,  0, BOUND_LOWER, 100, 500, must_search },
        { checked, "h1h2", SCOUT_NODE, 4, -1, BOUND_LOWER, 100, 650, must_search },
        { checked, "h1h2", SCOUT_NODE, 4,  0, BOUND_UPPER, 100, 650, must_search },
        { checked, "h1g1", SCOUT_NODE, 4,  0, BOUND_LOWER, 100, 650, must_search },
        { checked, NULL,   SCOUT_NODE, 4,  0, BOUND_LOWER, 100, 650, must_search },
        { checked, "h1h2", PV_NODE,    4,  0, BOUND_LOWER, 100, 650, must_search },
        { checked, "h1h2", SCOUT_NODE, 0, -1, BOUND_LOWER, 100, 650, must_search },
        /* A deeper entry already passes the ordinary table cutoff. */
        { checked, "h1h2", SCOUT_NODE, 4,  5, BOUND_LOWER, 100, 650, 650 },
        { checked, "h1h2", SCOUT_NODE, 4,  0, BOUND_LOWER, 100, 10000, 501 },
        { checked, "h1h2", SCOUT_NODE, 4,  0, BOUND_LOWER, 100, 10001, must_search },
        { checked, "h1h2", SCOUT_NODE, 4,  0, BOUND_LOWER, -10000, -9599, -9599 },
        { checked, "h1h2", SCOUT_NODE, 4,  0, BOUND_LOWER, -10001, -9600, must_search },
        /* A knight promotion interposes on d8. The destination is empty. */
        { "r6K/3P4/8/8/8/8/8/7k", "d7d8n", SCOUT_NODE, 4, 0, BOUND_LOWER, 100, 650, 501 },
        /* On b2 the rook can be taken, but it gives no check to Ka1. */
        { "7k/8/8/8/8/8/1r6/K7", "a1b2", SCOUT_NODE, 4, 0, BOUND_LOWER, 100, 650, must_search }
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        struct Position position = position_from_fen(cases[i].board, "w", "-");
        struct Move move;
        if (cases[i].move != NULL)
            move = legal_move_named(position, cases[i].move);
        clear_search_table(&table);
        seed_table_entry(&position, 0, cases[i].saved_score, cases[i].saved_depth, 1,
                         cases[i].bound, 0, cases[i].move != NULL ? &move : NULL);
        struct SearchStats stats = { 0 };
        stats.table = &table;
        struct SearchResult result;
        int beta = cases[i].beta;
        assert(negamax(&position, cases[i].depth, 1, cases[i].node_type, beta - 1, beta,
                       -1, NULL, NULL, NULL, &stats, &result));
        if (cases[i].cutoff_score == must_search)
            assert(stats.nodes > 0);
        else {
            assert(result.score == cases[i].cutoff_score);
            assert(stats.nodes == 0 && result.pv_length == 0);
        }
    }
}

static void test_table_move_history(void)
{
    /* White can slide the rook to c1 or take the black rook on g1. Seed the
       two continuation rows as if Black had just played ...Rg1 after Ka1. */
    struct Position position = position_from_fen("7k/8/8/8/8/8/8/KR4r1", "w", "-");
    struct Move quiet = legal_move_named(position, "b1c1");
    struct Move capture = legal_move_named(position, "b1g1");
    struct {
        const struct Move *move;
        int score, previous_number, previous_capture, clock;
        int quiet_points, previous_points;
    } cases[] = {
        { &quiet,   500, 1, 0,  0, 6, -7 },
        { &capture, 500, 2, 0,  0, 0, -7 },
        { &quiet,   500, 3, 0,  0, 6,  0 },
        { &quiet,   500, 1, 1,  0, 6,  0 },
        { NULL,     500, 1, 0,  0, 0,  0 },
        { &quiet,   499, 1, 0,  0, 0,  0 },
        { &quiet,   500, 2, 0, 90, 6, -7 },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        clear_move_hints(&hints);
        struct ReplyHistory *after_black = &hints.continuation[BLACK_ROOK][6];
        struct ReplyHistory *after_white = &hints.continuation[WHITE_KING][0];
        hints.replies_at_ply[2] = after_black;
        hints.replies_at_ply[1] = after_white;
        if (!cases[i].previous_capture)
            hints.noncapture_history[1] = &hints.quiet_history[BLACK][14][6];
        position.halfmove_clock = cases[i].clock;
        clear_search_table(&table);
        seed_table_entry(&position, 0, cases[i].score, 2, 2, BOUND_EXACT, 0, cases[i].move);
        struct SearchStats stats = { 0 };
        stats.table = &table;
        stats.move_number_at_ply[1] = cases[i].previous_number;
        /* At clock 90 the search must try a move. Stop there so we can
           inspect just the history changes made by the table hit. */
        if (cases[i].clock == 90)
            stats.nodes = ULLONG_MAX;
        struct SearchResult result;
        int success = negamax(&position, 2, 2, SCOUT_NODE, 499, 500, 6, NULL,
                              NULL, &hints, &stats, &result);
        if (cases[i].clock == 90)
            assert(!success);
        else
            assert(success && result.score == cases[i].score && stats.nodes == 0);
        assert(hints.quiet_history[WHITE][quiet.from][quiet.to] == cases[i].quiet_points);
        assert(after_white->score[BLACK_ROOK][6] == cases[i].previous_points);
        assert(hints.quiet_history[BLACK][14][6] == 0);
        if (cases[i].quiet_points) {
            expect_same_move(hints.killers[2][0], quiet);
            expect_same_move(hints.countermove[BLACK_ROOK][6], quiet);
            assert(after_black->score[WHITE_ROOK][quiet.to] == 2);
        } else {
            assert(hints.killers[2][0].from == -1);
            assert(hints.countermove[BLACK_ROOK][6].from == -1);
            assert(after_black->score[WHITE_ROOK][quiet.to] == 0);
        }
    }
}

static void test_razoring(void)
{
    /* White has only king moves and the material evaluation is -900. */
    struct Position quiet = position_from_fen("7k/5q2/8/8/8/8/8/K7", "w", "-");
    struct Move king_move = legal_move_named(quiet, "a1b1");
    struct SearchStats stats = { 0 };
    stats.table = &table;
    struct SearchResult result;
    struct {
        int depth, alpha, node_type;
        enum ScoreBound bound;
        int saved_score, expected_depth;
    } cases[] = {
        { 1, -124, SCOUT_NODE, BOUND_NONE,     0, 1 }, /* On the margin. */
        { 1, -123, SCOUT_NODE, BOUND_NONE,     0, 0 }, /* One unit below. */
        { 2, -123, SCOUT_NODE, BOUND_NONE,     0, 2 }, /* Larger margin. */
        { 1, -123, PV_NODE,    BOUND_NONE,     0, 1 },
        { 1, -123, SCOUT_NODE, BOUND_LOWER, -500, 1 },
        { 1, -124, SCOUT_NODE, BOUND_UPPER, -901, 0 }
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        clear_search_table(&table);
        if (cases[i].bound != BOUND_NONE)
            seed_table_entry(&quiet, -900, cases[i].saved_score,
                             0, 1, cases[i].bound, 0, NULL);
        stats.nodes = 0;
        int alpha = cases[i].alpha;
        assert(negamax(&quiet, cases[i].depth, 1, cases[i].node_type, alpha, alpha + 1,
                       -1, &king_move, NULL, NULL, &stats, &result));
        assert(find_table_entry(&table, &quiet)->depth == cases[i].expected_depth);
        assert((stats.nodes == 0) == (cases[i].expected_depth == 0));
    }

    /* A learned correction raises -900 above the same -899 threshold. */
    static struct CorrectionHistory corrections[2];
    update_corrections(&corrections[WHITE], correction_index(&quiet), 64);
    stats.corrections = corrections;
    clear_search_table(&table);
    assert(negamax(&quiet, 1, 1, SCOUT_NODE, -123, -122,
                   -1, NULL, NULL, NULL, &stats, &result));
    assert(stats.static_eval_at_ply[1] == -883 && find_table_entry(&table, &quiet)->depth == 1);
    stats.corrections = NULL;

    /* Rxg1 reaches exactly 500. That is beta in the quiescence window
       [499, 500], so quiescence saves a depth-zero lower bound. */
    struct Position capture = position_from_fen("7k/8/8/8/8/8/8/KR4q1", "w", "-");
    stats.nodes = 0;
    assert(negamax(&capture, 1, 1, SCOUT_NODE, 500, 501,
                   -1, NULL, NULL, NULL, &stats, &result));
    assert(stats.nodes == 1 && result.score == 500 && result.pv_length == 0);
    struct TranspositionEntry *entry = find_table_entry(&table, &capture);
    assert(entry->depth == 0 && entry->bound == BOUND_LOWER);
    expect_same_move(entry->move, legal_move_named(capture, "b1g1"));

    struct Position checked = position_from_fen("7k/8/5K2/7Q/8/8/8/8", "b", "-");
    stats.static_eval_at_ply[0] = -900;
    stats.nodes = 0;
    assert(negamax(&checked, 1, 2, SCOUT_NODE, 1000, 1001,
                   -1, NULL, NULL, NULL, &stats, &result));
    /* Razoring skips a checked king. Its only escape, Kg8, is searched
       and fails low, so the scout reports no line. */
    assert(stats.nodes == 1 && result.score < 1000 && result.pv_length == 0);
    assert(find_table_entry(&table, &checked)->depth == 1);

    /* At the exact zero threshold only a cached zero on an even node
       becomes -1. An exact searched score takes precedence over that tie. */
    struct TranspositionEntry cached = { 0 };
    assert(pruning_estimate(NULL, &quiet, 1, 0, 0) == 0);
    assert(pruning_estimate(&cached, &quiet, 1, 0, 0) == -1);
    assert(pruning_estimate(&cached, &quiet, 1, 0, 1) == 1);
    cached.bound = BOUND_EXACT;
    assert(pruning_estimate(&cached, &quiet, 1, 0, 0) == 0);
}

static void test_reverse_futility(void)
{
    /* White is a queen ahead. Hold the ancestor evaluations steady so
       the full depth-one margin is 180. A preceding pass isolates this
       rule because search cannot try two passes in succession. */
    struct Position position = position_from_fen("7k/8/8/8/8/8/8/K2Q4", "w", "-");
    struct SearchStats stats = { 0 };
    stats.table = &table;
    struct SearchResult result;
    struct Move step = legal_move_named(position, "a1b2");
    struct {
        int beta, own_previous, opponent_previous, move_stat;
        int node_type, saved_pv, cutoff;
    } cases[] = {
        { 720, 900, -900,    0, SCOUT_NODE, 0, 1 },
        { 721, 900, -900,    0, SCOUT_NODE, 0, 0 },
        { 810, 899, -900,    0, SCOUT_NODE, 0, 1 }, /* Improving. */
        { 780, 900, -898,    0, SCOUT_NODE, 0, 0 }, /* Sum equals two. */
        { 780, 900, -897,    0, SCOUT_NODE, 0, 1 },
        { 721, 900, -900, -256, SCOUT_NODE, 0, 1 },
        { 720, 900, -900,  256, SCOUT_NODE, 0, 0 },
        { 720, 900, -900,    0, PV_NODE,    0, 0 },
        { 720, 900, -900,    0, SCOUT_NODE, 1, 0 }
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        clear_search_table(&table);
        seed_table_entry(&position, NO_STATIC_EVAL, 0, EVAL_ONLY_DEPTH, 0, BOUND_NONE, cases[i].saved_pv, NULL);
        stats.static_eval_at_ply[0] = cases[i].own_previous;
        stats.static_eval_at_ply[1] = cases[i].opponent_previous;
        stats.move_stat_at_ply[1] = cases[i].move_stat;
        stats.nodes = 0;
        assert(negamax(&position, 1, 2, cases[i].node_type, cases[i].beta - 1, cases[i].beta,
                       NULL_MOVE_TO, &step, NULL, NULL, &stats, &result));
        assert((stats.nodes == 0) == cases[i].cutoff);
        if (cases[i].cutoff) {
            assert(result.score == 900 && result.pv_length == 0);
            assert(find_table_entry(&table, &position)->bound == BOUND_NONE);
        }
    }
    assert(reverse_futility_margin(2, 1, 1, -255, -17) == 227);

    /* A scout that finishes below beta inherits its parent's PV mark.
       A later quiescence visit keeps that mark in the table. */
    clear_search_table(&table);
    stats.pv_at_ply[1] = 1;
    assert(negamax(&position, 1, 2, SCOUT_NODE, 950, 951,
                   -1, &step, NULL, NULL, &stats, &result));
    assert(result.score < 951 && find_table_entry(&table, &position)->pv);
    assert(negamax(&position, 0, 2, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                   -1, NULL, NULL, NULL, &stats, &result));
    assert(find_table_entry(&table, &position)->pv);
    stats.pv_at_ply[1] = 0;

    /* A depth-zero lower bound raises the pruning estimate to 1000.
       The path still records the corrected static evaluation of 900. */
    seed_table_entry(&position, 900, 1000, 0, 2, BOUND_LOWER, 0, NULL);
    stats.nodes = 0;
    assert(negamax(&position, 1, 2, SCOUT_NODE, 819, 820,
                   -1, NULL, NULL, NULL, &stats, &result));
    assert(stats.nodes == 0 && result.score == 1000 && stats.static_eval_at_ply[2] == 900);

    /* A high saved estimate is protected at 22266. At depth eight the
       rule is disabled too. A legal mate in one keeps both controls short. */
    position = position_from_fen("7k/8/5KQ1/8/8/8/8/8", "w", "-");
    struct Move mate = legal_move_named(position, "g6g7");
    for (int depth = 7; depth <= 8; depth++) {
        for (int score = 22265; score <= 22266; score++) {
            seed_table_entry(&position, 900, score, 0, 2, BOUND_LOWER, 0, &mate);
            stats.nodes = 0;
            assert(negamax(&position, depth, 2, SCOUT_NODE, 0, 1,
                           NULL_MOVE_TO, &mate, NULL, NULL, &stats, &result));
            assert((stats.nodes == 0) == (depth == 7 && score == 22265));
        }
    }
}

static void test_null_move_pruning(void)
{
    /* Material gives White +900. At depth two the required surplus is
       201 - 23 * 2 = 155. A scout can pass at beta 745, or 750 if improving. */
    struct Position position = position_from_fen("7k/8/8/8/8/8/8/K2Q4", "w", "-");
    struct Move step = legal_move_named(position, "a1b2");
    struct SearchStats stats = { 0 };
    struct SearchResult result;
    int last_square = 63;
    struct {
        int beta, earlier_eval, move_stat, previous_to, node_type, cutoff;
    } cases[] = {
        { 745, 900, 15074, last_square,  SCOUT_NODE, 1 },
        { 746, 900,     0, last_square,  SCOUT_NODE, 0 },
        { 750, 899,     0, last_square,  SCOUT_NODE, 1 },
        { 751, 899,     0, last_square,  SCOUT_NODE, 0 },
        { 745, 900, 15075, last_square,  SCOUT_NODE, 0 },
        { 745, 900,     0, NULL_MOVE_TO, SCOUT_NODE, 0 },
        { 745, 900,     0, last_square,  PV_NODE,    0 }
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        stats.static_eval_at_ply[0] = cases[i].earlier_eval;
        stats.static_eval_at_ply[1] = -900;
        stats.move_stat_at_ply[1] = cases[i].move_stat;
        stats.nodes = 0;
        assert(negamax(&position, 2, 2, cases[i].node_type, cases[i].beta - 1, cases[i].beta,
                       cases[i].previous_to, &step, NULL, NULL, &stats, &result));
        assert((stats.nodes == 0) == cases[i].cutoff);
        if (cases[i].cutoff)
            assert(result.score == 900 && result.pv_length == 0);
    }

    /* A horizon miss after a pass takes its score from the parent.
       A hit reads the evaluation saved for the child. */
    clear_search_table(&table);
    stats.table = &table;
    seed_table_entry(&position, 880, 0, EVAL_ONLY_DEPTH, 0, BOUND_NONE, 0, NULL);
    assert(negamax(&position, 2, 2, SCOUT_NODE, 699, 700, last_square, &step,
                   NULL, NULL, &stats, &result));
    assert(result.score == 880 && result.pv_length == 0);
    struct Position child;
    assert(enter_null_child(&position, &child, NULL));
    seed_table_entry(&child, -860, 0, 0, 3, BOUND_NONE, 0, NULL);
    assert(negamax(&position, 2, 2, SCOUT_NODE, 699, 700, last_square, &step,
                   NULL, NULL, &stats, &result));
    assert(result.score == 860 && result.pv_length == 0);

    /* Even a mate-like table score after the pass supplies an ordinary bound. */
    seed_table_entry(&child, -860, -31990, 0, 3, BOUND_UPPER, 0, NULL);
    assert(negamax(&position, 2, 2, SCOUT_NODE, 699, 700, last_square, &step,
                   NULL, NULL, &stats, &result));
    assert(result.score == -TABLEBASE_LOSS - 1 && result.pv_length == 0);
    /* A bound below the parent's static evaluation rules out the pass,
       even when both numbers still exceed beta. */
    seed_table_entry(&position, 880, 850, 0, 2, BOUND_UPPER, 0, NULL);
    assert(negamax(&position, 2, 2, SCOUT_NODE, 699, 700, last_square, &step,
                   NULL, NULL, &stats, &result));
    assert(result.pv_length > 0);

    /* A king and pawns must play even when the static margin is ample. */
    position = position_from_fen("7k/8/8/8/8/8/PP6/K7", "w", "-");
    stats.table = NULL;
    stats.nodes = 0;
    assert(negamax(&position, 2, 2, SCOUT_NODE, 39, 40, last_square, NULL,
                   NULL, NULL, &stats, &result));
    assert(stats.nodes > 0 && result.pv_length > 0);

    /* Passing allows ...Rxd1+. A failed probe must pop its history slot,
       and a refuted pass must let White search the real Qxd8+. */
    position = position_from_fen("3r3k/8/8/8/8/8/8/K2Q4", "w", "-");
    struct Move capture = legal_move_named(position, "d1d8");
    struct PositionHistory history = { 0 };
    remember_position(&history, &position);
    int pass_score;
    stats.static_eval_at_ply[2] = 400;
    stats.nodes = 0;
    assert(search_after_pass(&position, 2, 2, SCOUT_NODE, 245, 400, last_square,
                             &history, NULL, &stats, &pass_score));
    assert(pass_score == -500 && stats.nodes > 0 && history.count == 1);
    stats.nodes = ULLONG_MAX;
    assert(!negamax(&position, 2, 2, SCOUT_NODE, 244, 245, last_square, &capture,
                    &history, NULL, &stats, &result));
    assert(history.count == 1);
    stats.nodes = 0;
    assert(negamax(&position, 2, 2, SCOUT_NODE, 244, 245, last_square, &capture,
                   &history, NULL, &stats, &result));
    assert(history.count == 1 && result.score >= 245 && stats.nodes > 1);
    expect_move(result, "d1d8");
}

static void test_null_move_verification(void)
{
    /* The rook on h1 pins Nb1. The black king covers b2, so Ka2 is
       White's only move. Give the pass and Ka2 independent table scores. */
    struct Position position = position_from_fen("8/8/8/8/8/8/2k5/KN5r", "w", "-");
    struct Position passed;
    assert(enter_null_child(&position, &passed, NULL));
    struct Position after_ka2 = position;
    assert(play_uci_move(&after_ka2, "a1a2"));
    struct PositionHistory history = { 0 };
    remember_position(&history, &position);
    int ply = 2;
    int beta = 745;
    int previous_to = find_king(&position, BLACK);
    struct {
        int depth, min_null_ply, ka2_score, expected_score, ka2_visits;
    } cases[] = {
        { 13, 0, 744, 800, 0 }, /* The pass alone settles a shallow scout. */
        { 14, 0, 745, 800, 1 }, /* Ka2 confirms at beta. Keep the pass score. */
        { 14, 0, 744, 744, 2 }, /* Try Ka2 in verification and again at full depth. */
        { 14, 3, 744, 744, 1 }, /* Inside verification and too early to pass. */
        { 14, 2, 744, 800, 0 }  /* Passing resumes here without another verification. */
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        struct SearchStats stats = { 0 };
        struct SearchResult result;
        stats.table = &table;
        stats.min_null_ply = cases[i].min_null_ply;
        clear_search_table(&table);
        seed_table_entry(&position, 900, 0, EVAL_ONLY_DEPTH, ply, BOUND_NONE, 0, NULL);
        seed_table_entry(&passed, -900, -800, 20, ply + 1, BOUND_EXACT, 0, NULL);
        seed_table_entry(&after_ka2, -900, -cases[i].ka2_score, 20, ply + 1, BOUND_EXACT, 0, NULL);
        assert(negamax(&position, cases[i].depth, ply, CUT_NODE, beta - 1, beta,
                       previous_to, NULL, &history, NULL, &stats, &result));
        assert(result.score == cases[i].expected_score);
        assert(stats.nodes == (unsigned)cases[i].ka2_visits);
        assert(stats.min_null_ply == cases[i].min_null_ply && history.count == 1);
        /* A confirmation leaves the six-ply verification on the original
           board. The cutoff itself writes no fourteen-ply result. */
        if (cases[i].ka2_score == beta)
            assert(find_table_entry(&table, &position)->depth == 6);
    }

    /* One ply from the search limit, passing returns White's queen
       advantage without playing a move. Force the first real move in
       verification to fail, then retry with the same history and stats. */
    position = position_from_fen("7k/8/8/8/8/8/8/K2Q4", "w", "-");
    history.count = 0;
    remember_position(&history, &position);
    previous_to = find_king(&position, BLACK);
    struct SearchStats stats = { 0 };
    struct SearchResult result;
    stats.nodes = ULLONG_MAX;
    assert(!negamax(&position, 14, MAX_SEARCH_PLY - 1, CUT_NODE, 744, 745,
                    previous_to, NULL, &history, NULL, &stats, &result));
    assert(stats.min_null_ply == 0 && history.count == 1);
    stats.nodes = 0;
    assert(negamax(&position, 14, MAX_SEARCH_PLY - 1, CUT_NODE, 744, 745,
                   previous_to, NULL, &history, NULL, &stats, &result));
    assert(result.score == 900 && stats.nodes == 1);
}

static void test_table_mate_distance(void)
{
    /* Mate in one from this board is three plies from the root when we
       reach it at ply two, and six when we reach it at ply five. */
    struct Position position = position_from_fen("7k/8/5KQ1/8/8/8/8/8", "w", "-");
    struct Move mate = legal_move_named(position, "g6g7");
    clear_search_table(&table);
    struct SearchStats stats = { 0 };
    stats.table = &table;
    struct SearchResult result;
    assert(negamax(&position, 1, 2, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                   -1, &mate, NULL, NULL, &stats, &result));
    assert(result.score == MATE_SCORE - 3);
    assert(find_table_entry(&table, &position)->score == MATE_SCORE - 1);
    stats.nodes = 0;
    assert(negamax(&position, 1, 5, SCOUT_NODE, MATE_SCORE - 7, MATE_SCORE - 6,
                   -1, NULL, NULL, NULL, &stats, &result));
    assert(result.score == MATE_SCORE - 6 && stats.nodes == 0 && result.pv_length == 0);

    for (int sign = -1; sign <= 1; sign += 2) {
        /* Clocks 89 and 90 share an entry. Only at 89 do ten reversible
           plies still fit within the reference's mate-score cutoff. */
        position.halfmove_clock = 89;
        seed_table_entry(&position, 0, sign * (MATE_SCORE - 13),
                         1, 3, BOUND_EXACT, 0, NULL);
        struct TranspositionEntry *entry = find_table_entry(&table, &position);
        assert(entry->score == sign * (MATE_SCORE - 10));
        assert(score_with_table_bound(entry, &position, 5, 0) == sign * (MATE_SCORE - 15));
        position.halfmove_clock = 90;
        assert(find_table_entry(&table, &position) == entry);
        assert(score_with_table_bound(entry, &position, 5, 0) == sign * (TABLE_MATE - 1));
    }
}

static void test_table_on_checkmated_board(void)
{
    struct Position mate = position_from_fen("k7/1Q6/2K5/8/8/8/8/8", "b", "-");
    clear_search_table(&table);
    struct SearchStats stats = { 0 };
    struct SearchResult result;
    stats.table = &table;

    /* The horizon recognizes mate. A main-search window above every
       possible score closes before reporting mate. Neither writes a bound. */
    assert(negamax(&mate, 0, 5, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                   -1, NULL, NULL, NULL, &stats, &result));
    assert(result.score == -31995 && saved_position_count() == 0);
    assert(negamax(&mate, 3, 5, SCOUT_NODE, 31994, 31995,
                   -1, NULL, NULL, NULL, &stats, &result));
    assert(result.score == 31994 && saved_position_count() == 0);

    assert(negamax(&mate, 3, 5, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                   -1, NULL, NULL, NULL, &stats, &result));
    assert(result.score == -31995 && result.pv_length == 0);
    const struct TranspositionEntry *entry = find_table_entry(&table, &mate);
    assert(entry != NULL && entry->score == -MATE_SCORE && entry->bound == BOUND_UPPER);
    assert(entry->depth == 3 && entry->pv && entry->move.from == -1);
    assert(entry->static_eval == NO_STATIC_EVAL);

    /* The depth-two scout can reuse depth three. A depth-four scout
       must establish the mate again and record the new search depth. */
    assert(negamax(&mate, 2, 9, SCOUT_NODE, -1, 0, -1, NULL, NULL, NULL, &stats, &result));
    assert(result.score == -31991 && entry->depth == 3);
    assert(negamax(&mate, 4, 9, SCOUT_NODE, -1, 0, -1, NULL, NULL, NULL, &stats, &result));
    assert(result.score == -31991 && entry->depth == 4 && entry->score == -MATE_SCORE);
    assert(stats.nodes == 0 && result.pv_length == 0);

    /* At clock 100 the table reader clips a stored mate. Main search
       bypasses the cutoff here and rediscovers mate. A horizon scout
       accepts the clipped upper bound, proving that it used the probe. */
    mate.halfmove_clock = 100;
    assert(negamax(&mate, 3, 5, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                   -1, NULL, NULL, NULL, &stats, &result));
    assert(result.score == -31995);
    assert(negamax(&mate, 2, 9, SCOUT_NODE, -1, 0, -1, NULL, NULL, NULL, &stats, &result));
    assert(result.score == -31991);
    assert(negamax(&mate, 0, 9, SCOUT_NODE, -1, 0, -1, NULL, NULL, NULL, &stats, &result));
    assert(result.score == -TABLE_MATE + 1 && result.pv_length == 0 && stats.nodes == 0);
}

static void test_table_move_ordering(void)
{
    /* Both pawn captures leave equal material. A scout with beta zero
       stops after the first one, so its PV reveals the order directly. */
    struct Position position = position_from_fen("7k/8/8/2p1p3/3P4/8/8/K7", "w", "-");
    clear_search_table(&table);
    struct SearchStats stats = { 0 };
    struct SearchResult result;
    struct Move left = legal_move_named(position, "d4c5");
    struct Move right = legal_move_named(position, "d4e5");
    assert(negamax(&position, 1, 1, SCOUT_NODE, -1, 0,
                   -1, NULL, NULL, NULL, &stats, &result));
    expect_same_move(result.pv[0], right);

    /* Try the other capture at the horizon. Its depth-zero result is
       too shallow for the next depth-one cutoff, but the move is legal. */
    stats.table = &table;
    assert(negamax(&position, 0, 1, SCOUT_NODE, -1, 0,
                   -1, &left, NULL, NULL, &stats, &result));
    struct TranspositionEntry *entry = find_table_entry(&table, &position);
    assert(entry != NULL && entry->depth == 0);
    expect_same_move(entry->move, left);
    stats.nodes = 0;
    assert(negamax(&position, 1, 1, SCOUT_NODE, -1, 0,
                   -1, NULL, NULL, NULL, &stats, &result));
    assert(stats.nodes == 1 && result.score == 0 && result.pv_length == 1);
    expect_same_move(result.pv[0], left);

    /* Keep just the move hint so the next horizon visit has to play it.
       At the root the driver's explicit choice wins over the saved move. */
    entry->bound = BOUND_NONE;
    stats.nodes = 0;
    assert(negamax(&position, 0, 1, SCOUT_NODE, -1, 0,
                   -1, NULL, NULL, NULL, &stats, &result));
    assert(stats.nodes == 1 && result.pv_length == 0 && result.score == 0);
    expect_same_move(entry->move, left);
    assert(negamax(&position, 1, 0, PV_NODE, -1, 0,
                   -1, &right, NULL, NULL, &stats, &result));
    expect_same_move(result.pv[0], right);

    /* A quiet hint can precede both captures in main search. At the
       unchecked horizon, search still considers just the two captures. */
    struct Move push = legal_move_named(position, "d4d5");
    assert(negamax(&position, 1, 0, PV_NODE, -501, -500,
                   -1, &push, NULL, NULL, &stats, &result));
    expect_same_move(result.pv[0], push);
    assert(negamax(&position, 2, 1, SCOUT_NODE, -501, -500,
                   -1, NULL, NULL, NULL, &stats, &result));
    expect_same_move(result.pv[0], push);
    assert(negamax(&position, 0, 1, SCOUT_NODE, -1, 0,
                   -1, NULL, NULL, NULL, &stats, &result));
    assert(result.pv_length == 0 && result.score == 0);
    expect_same_move(entry->move, right);

    /* A stale hint keeps the full PV depth. Only legal moves can enter the line. */
    set_start_position(&position);
    struct Move illegal = { 41, 27, EMPTY, -1, -1, -1 }; /* b6d4, from an empty square. */
    seed_table_entry(&position, 0, 0, 1, 1, BOUND_UPPER, 0, &illegal);
    stats.nodes = 0;
    assert(negamax(&position, 1, 1, PV_NODE, -1, 1,
                   -1, NULL, NULL, NULL, &stats, &result));
    assert(stats.nodes > 0 && result.pv_length == 1 && result.score == 0);
    struct Position child = position;
    char name[6];
    move_to_string(result.pv[0], name);
    assert(play_uci_move(&child, name));
}

static void test_capture_hint_from_another_position(void)
{
    char *white_fields[6] = { "rn1qkbnr/pp3pp1/2p1p3/4P2p/2BP3P/5b2/PP3PP1/RNBQK2R",
                               "w", "KQkq", "-", "0", "4" };
    char *black_fields[6] = { "r3kbnr/pp2pppp/1q2b3/3p4/3Q4/2P5/PPB2PPP/RNB1K2R",
                               "b", "KQkq", "-", "0", "3" };
    struct Position white, black;
    assert(read_fen(&white, white_fields) && read_fen(&black, black_fields));
    uint64_t white_key = search_table_key(&white);
    uint64_t black_key = search_table_key(&black);
    assert(white_key != black_key);
    assert(table_group_index(white_key) == table_group_index(black_key));
    assert((uint16_t)white_key == (uint16_t)black_key);
    clear_search_table(&table);
    seed_table_entry(&white, -440, 100, 10, 10, BOUND_UPPER, 0, NULL);
    struct Move capture = legal_move_named(black, "b6d4");
    seed_table_entry(&black, 0, 291, 0, 10, BOUND_LOWER, 0, &capture);

    /* The group and tag match. Black's shallow search changes the move
       in the slot while White's deeper upper bound survives. */
    struct TranspositionEntry *entry = find_table_entry(&table, &white);
    assert(entry != NULL && entry->depth == 10 && entry->score == 100);
    expect_same_move(entry->move, capture);
    assert(white.board[capture.from] == EMPTY && white.board[capture.to] == WHITE_PAWN);
    struct SearchStats stats = { 0 };
    stats.table = &table;
    stats.root_depth = 20;
    stats.root_window = 38;
    struct SearchResult result;
    assert(negamax(&white, 4, 10, SCOUT_NODE, 60, 61, -1, NULL, NULL, NULL, &stats, &result));
    assert(stats.nodes == 21 && result.score == 39);
}

static void test_depth_after_alpha_improves(void)
{
    /* Ka2 is the only legal move. Give its child a known static evaluation
       so we can put the returned score exactly on either side of each limit. */
    struct Position position = position_from_fen("8/7p/8/8/8/8/2k5/K7", "w", "-");
    struct Position child = position;
    assert(play_uci_move(&child, "a1a2"));
    struct SearchStats stats = { 0 };
    stats.table = &table;
    struct SearchResult result;
    struct {
        int depth, alpha, score, beta, saved_depth;
    } cases[] = {
        { 2,     -1,      0,     1, 1 },
        { 2,      0,      0,     1, 2 },  /* Ties alpha. */
        { 2,     -1,      0,     0, 2 },  /* Reaches beta. */
        { 1,     -1,      0,     1, 1 },  /* Already at the floor. */
        { 2,     -1,      0, 12534, 1 },
        { 2,     -1,      0, 12535, 2 },
        { 2, -12536, -12535,     0, 2 },
        { 2, -12535, -12534,     0, 1 }
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        clear_search_table(&table);
        seed_table_entry(&child, -cases[i].score, 0, EVAL_ONLY_DEPTH, 0, BOUND_NONE, 0, NULL);
        stats.nodes = 0;
        assert(negamax(&position, cases[i].depth, 0, PV_NODE, cases[i].alpha, cases[i].beta,
                       -1, NULL, NULL, NULL, &stats, &result));
        assert(result.score == cases[i].score && stats.nodes == 1);
        assert(find_table_entry(&table, &position)->depth == cases[i].saved_depth);
    }

    /* At depth three Qxd5 loses to ...exd5 but still raises alpha from
       -1000. Qb1 improves again. The two reductions leave depth one. */
    position = position_from_fen("7k/8/4p3/3r4/8/8/8/K2Q4", "w", "-");
    struct Move first = legal_move_named(position, "d1d5");
    clear_search_table(&table);
    stats.nodes = 0;
    clear_move_hints(&hints);
    assert(negamax(&position, 3, 0, PV_NODE, -1000, 1000,
                   -1, &first, NULL, &hints, &stats, &result));
    assert(result.score == 300 && stats.nodes == 39);
    expect_move(result, "d1b1");
    assert(find_table_entry(&table, &position)->depth == 1);
}

static void test_pv_depth_reduction(void)
{
    /* This quiet position has no quiescence moves. A depth-one PV visit
       without a saved move stands pat before playing a single reply. */
    struct Position position;
    set_start_position(&position);
    assert(play_uci_move(&position, "e2e4"));
    clear_search_table(&table);
    struct SearchStats stats = { 0 };
    stats.table = &table;
    struct SearchResult result;
    assert(negamax(&position, 1, 1, PV_NODE, -100, 100,
                   -1, NULL, NULL, NULL, &stats, &result));
    assert(stats.nodes == 0 && result.pv_length == 0 && result.score == 0);
    assert(stats.deepest_pv_ply == 1);

    /* Reducing two plies leaves one. The PV child arrives at the horizon. */
    assert(negamax(&position, 2, 1, PV_NODE, -100, 100,
                   -1, NULL, NULL, NULL, &stats, &result));
    assert(stats.nodes > 0 && result.pv_length == 1 && stats.deepest_pv_ply == 1);
    assert(find_saved_move(&table, &position) != NULL);
    assert(find_table_entry(&table, &position)->depth == 1);
    stats.nodes = 0;
    assert(negamax(&position, 1, 1, PV_NODE, -100, 100,
                   -1, NULL, NULL, NULL, &stats, &result));
    assert(stats.nodes > 0 && result.pv_length == 1);

    /* A scout also searches a reply, even with an empty move table. */
    clear_search_table(&table);
    stats.nodes = 0;
    assert(negamax(&position, 1, 1, SCOUT_NODE, -1, 0,
                   -1, NULL, NULL, NULL, &stats, &result));
    assert(stats.nodes > 0 && result.pv_length > 0);

    /* In check, Black keeps both plies. After Kh8-g8 the White PV node
       still has positive depth, so its arrival counts for selective depth. */
    position = position_from_fen("7k/2p5/5K2/8/8/8/8/7R", "b", "-");
    assert(find_saved_move(&table, &position) == NULL);
    assert(negamax(&position, 2, 1, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                   -1, NULL, NULL, NULL, &stats, &result));
    expect_move(result, "h8g8");
    assert(stats.deepest_pv_ply == 2);

    /* After c8=Q, reducing one ply to zero keeps the material score.
       Reducing two plies to one reaches the full move loop and draws. */
    position = position_from_fen("2Q5/k7/2K5/8/8/8/8/8", "b", "-");
    stats.nodes = 0;
    assert(negamax(&position, 1, 1, PV_NODE, -2000, 2000,
                   -1, NULL, NULL, NULL, &stats, &result));
    assert(result.score == -900 && result.pv_length == 0 && stats.nodes == 0);
    assert(negamax(&position, 2, 1, PV_NODE, -2000, 2000,
                   -1, NULL, NULL, NULL, &stats, &result));
    assert(result.score == 0 && result.pv_length == 0 && stats.nodes == 0);
}

static void test_cut_node_depth_without_table_move(void)
{
    /* Ka2 is the only legal move and reaches the fifty-move draw. The
       table records the depth we used, whichever move ordering we chose. */
    struct Position position = position_from_fen("8/7p/8/8/8/8/2k5/K7", "w", "-");
    position.halfmove_clock = 99;
    struct Move ka2 = legal_move_named(position, "a1a2");
    struct {
        int node_type, depth, has_move, expected_depth;
    } cases[] = {
        { CUT_NODE,   7, 0, 7 },
        { CUT_NODE,   8, 0, 7 },
        { CUT_NODE,   8, 1, 8 },
        { SCOUT_NODE, 8, 0, 8 }
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        struct SearchStats stats = { 0 };
        struct SearchResult result;
        stats.table = &table;
        clear_search_table(&table);
        if (cases[i].has_move)
            seed_table_entry(&position, -100, 0, EVAL_ONLY_DEPTH, 0, BOUND_NONE, 0, &ka2);
        assert(negamax(&position, cases[i].depth, 1, cases[i].node_type, 100, 101,
                       -1, NULL, NULL, NULL, &stats, &result));
        assert(stats.nodes == 1);
        assert(find_table_entry(&table, &position)->depth == cases[i].expected_depth);
    }
}

static void test_promotion_averages(void)
{
    struct Position position = position_from_fen("7k/4P3/8/8/8/8/8/7K", "w", "-");
    struct SearchStats stats = { 0 };
    struct SearchResult result;
    struct Move knight = legal_move_named(position, "e7e8n");
    stats.root_moves = root_moves;
    stats.root_count = prepare_root_moves(&position, root_moves);
    find_root_move(&stats, knight)->average = -30;
    assert(negamax(&position, 1, 0, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                   -1, NULL, NULL, NULL, &stats, &result));
    /* All four promotions use e7 and e8. Only the knight inherits -30. */
    assert(find_root_move(&stats, knight)->average == (2 * 300 - 30) / 3);
    assert(find_root_move(&stats, legal_move_named(position, "e7e8b"))->average == 2 * 300 / 3);
    assert(find_root_move(&stats, legal_move_named(position, "e7e8r"))->average == 2 * 500 / 3);
    assert(find_root_move(&stats, legal_move_named(position, "e7e8q"))->average == 2 * 900 / 3);
}

/* Start each window experiment with the same winner from the last depth. */
static void seed_root_leader(struct SearchStats *stats, const struct Position *position,
                             struct Move move, int score, int average)
{
    stats->root_count = prepare_root_moves(position, root_moves);
    struct RootMove *leader = find_root_move(stats, move);
    assert(leader != NULL);
    leader->score = score;
    leader->average = average;
    rank_root_moves(root_moves, stats->root_count);
}

static void test_aspiration_windows(void)
{
    /* Every root move reaches the fifty-move threshold. At depth one
       all children draw in quiescence, so all moves score zero. */
    struct Position position = position_from_fen("7k/8/8/8/8/8/8/K2Q4", "w", "-");
    position.halfmove_clock = 99;
    struct PositionHistory history;
    history.count = 0;
    remember_position(&history, &position);
    prepare_repetition_history(&history);
    struct SearchStats stats = { 0 };
    stats.nodes = 7;
    stats.deepest_pv_ply = MAX_SEARCH_PLY;
    struct SearchResult result;
    stats.root_moves = root_moves;
    stats.root_count = prepare_root_moves(&position, root_moves);
    int success = search_iteration(&position, 1, &history, NULL, &stats, &result);
    assert(success && result.score == 0 && stats.nodes == 7 + 23);
    assert(result.selective_depth == 1 && stats.deepest_pv_ply == 0 && history.count == 1);
    expect_move(result, "d1b1");

    struct Move preferred = { 0, 9, EMPTY, -1, -1, -1 }; /* a1b2 */
    /* The preferred move reaches node eight, worth +1 to White. Across
       retries, both the node count and the remaining depth can change. */
    struct {
        int estimate;
        int score;
        unsigned long long nodes;
        const char *move;
    } cases[] = {
        { 0,           1, 23, "a1b2" },
        { 50,          0, 46, "d1b1" },
        { -50,         0, 24, "a1b2" },
        { 900,         0, 46, "d1b1" },
        { -900,        0, 24, "a1b2" },
        { MATE_SCORE,  1, 23, "a1b2" },
        { -MATE_SCORE, 1, 23, "a1b2" }
    };
    for (int i = 0; i < 7; i++) {
        seed_root_leader(&stats, &position, preferred, 0, cases[i].estimate);
        stats.nodes = 7;
        stats.deepest_pv_ply = MAX_SEARCH_PLY;
        success = search_iteration(&position, 2, &history, NULL, &stats, &result);
        assert(success && result.score == cases[i].score && result.pv_length == 1);
        assert(stats.nodes == 7 + cases[i].nodes && stats.deepest_pv_ply == 1);
        assert(result.selective_depth == 2);
        expect_move(result, cases[i].move);
        check_pv(position, result, 0);
        assert(history.count == 1 && history.can_repeat[0] == 0);
        assert(same_repetition_position(&position, &history.positions[0]));
        assert(position.halfmove_clock == 99 && position.fullmove_number == 1);
    }

    /* Exhaust the counter during either the first attempt or its retry.
       A failed iteration must leave the previous result intact. */
    for (int direction = 0; direction < 2; direction++) {
        int previous_score = direction == 0 ? -50 : 50;
        int first_attempt_nodes = direction == 0 ? 1 : 23;
        for (int allowed = first_attempt_nodes - 1; allowed <= first_attempt_nodes + 1; allowed++) {
            seed_root_leader(&stats, &position, preferred, previous_score, previous_score);
            result.score = previous_score;
            result.pv_length = 1;
            result.pv[0] = preferred;
            stats.nodes = ULLONG_MAX - allowed;
            stats.deepest_pv_ply = 0;
            success = search_iteration(&position, 2, &history, NULL, &stats, &result);
            assert(!success && stats.nodes == ULLONG_MAX && history.count == 1);
            assert(result.score == previous_score && result.pv_length == 1);
            expect_same_move(result.pv[0], preferred);
        }
    }

    /* Mate scores near either infinity must still fit inside a valid
       window, including a terminal root with no preferred move. */
    position = position_from_fen("k7/1Q6/2K5/8/8/8/8/8", "b", "-");
    stats.nodes = 0;
    stats.root_count = prepare_root_moves(&position, root_moves);
    success = search_iteration(&position, 2, NULL, NULL, &stats, &result);
    assert(success && result.score == -MATE_SCORE && result.pv_length == 0);
    assert(stats.nodes == 0 && stats.deepest_pv_ply == 0);
    position = position_from_fen("7k/8/5KQ1/8/8/8/8/8", "w", "-");
    stats.nodes = 0;
    stats.root_count = prepare_root_moves(&position, root_moves);
    success = search_iteration(&position, 2, NULL, NULL, &stats, &result);
    assert(success && result.score == MATE_SCORE - 1);
    expect_move(result, "g6g7");
    check_pv(position, result, 0);
}

static void test_mate_distance_pruning(void)
{
    struct Position position;
    set_start_position(&position);
    struct SearchStats stats = { 0 };
    struct SearchResult result;
    int plies[] = { 1, 5, MAX_SEARCH_PLY - 1 };

    for (int i = 0; i < 3; i++) {
        int ply = plies[i];
        int lowest = -MATE_SCORE + ply;
        int highest = MATE_SCORE - ply - 1;
        int windows[4][2] = {
            { -INFINITE_SCORE, lowest },
            { -INFINITE_SCORE, lowest + 1 },
            { highest, INFINITE_SCORE },
            { highest - 1, INFINITE_SCORE }
        };
        unsigned long long nodes[] = { 0, 1, 0, 1 };
        int scores[] = { lowest, 0, highest, 0 };
        for (int j = 0; j < 4; j++) {
            stats.nodes = 0;
            stats.deepest_pv_ply = 0;
            result.pv_length = 9; /* A cutoff must discard an old line. */
            int success = negamax(&position, 1, ply, PV_NODE, windows[j][0], windows[j][1],
                                  -1, NULL, NULL, NULL, &stats, &result);
            assert(success && result.score == scores[j] && stats.nodes == nodes[j]);
            /* Only a move that beats alpha becomes the line. The searched
               move reaches beta in window 1 and fails low in window 3. */
            assert(result.pv_length == (j == 1));
            assert(stats.deepest_pv_ply == ply);
            check_pv(position, result, ply);
        }
    }

    /* The root must still choose a move. Quiescence keeps its own search
       even when a mate bound could close a normal-search window. */
    stats.nodes = 0;
    stats.deepest_pv_ply = 0;
    int success = negamax(&position, 1, 0, PV_NODE, MATE_SCORE - 1, INFINITE_SCORE,
                          -1, NULL, NULL, NULL, &stats, &result);
    assert(success && result.score == 0 && stats.nodes == 20);
    expect_move(result, "a2a3");
    result = search_at_horizon(position, 5, MATE_SCORE - 6, INFINITE_SCORE, 0, &stats);
    assert(stats.nodes == 0 && result.pv_length == 0);
    result = search_at_horizon(position, 5, -INFINITE_SCORE, -MATE_SCORE + 5, 0, &stats);
    assert(stats.nodes == 0 && result.pv_length == 0);

    /* With the clock at 100, a rule draw returns before the mate bound.
       A mated side cannot claim that draw, so its window closes at alpha. */
    char *boards[] = { "k7/1Q6/2K5/8/8/8/8/8", "k7/8/1QK5/8/8/8/8/8",
                       "7k/8/8/8/8/8/8/K2Q4" };
    for (int i = 0; i < 3; i++) {
        position = position_from_fen(boards[i], i == 2 ? "w" : "b", "-");
        position.halfmove_clock = 100;
        stats.nodes = 0;
        stats.deepest_pv_ply = 0;
        success = negamax(&position, 1, 5, PV_NODE, MATE_SCORE - 6, INFINITE_SCORE,
                          -1, NULL, NULL, NULL, &stats, &result);
        assert(success && result.score == (i == 0 ? MATE_SCORE - 6 : -1));
        assert(stats.nodes == 0 && result.pv_length == 0);
        if (i == 0) {
            success = negamax(&position, 1, 5, SCOUT_NODE, MATE_SCORE - 6, MATE_SCORE - 5,
                              -1, NULL, NULL, NULL, &stats, &result);
            assert(success && result.score == MATE_SCORE - 6 && result.pv_length == 0);
            success = negamax(&position, 1, 5, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                              -1, NULL, NULL, NULL, &stats, &result);
            assert(success && result.score == -MATE_SCORE + 5 && result.pv_length == 0);
        }
    }
    set_start_position(&position);
    stats.nodes = 0;
    stats.deepest_pv_ply = 0;
    success = negamax(&position, 1, MAX_SEARCH_PLY, PV_NODE, MATE_SCORE - MAX_SEARCH_PLY - 1,
                      INFINITE_SCORE, -1, NULL, NULL, NULL, &stats, &result);
    assert(success && result.score == 0 && stats.nodes == 0 && result.pv_length == 0);
}

static void test_scout_mate_distance(void)
{
    /* Black has exactly one escape, ...Kg8. Check when the scout must
       play it and when mate distance alone can answer the caller. */
    struct Position position = position_from_fen("7k/2p5/5K2/8/8/8/8/7R", "b", "-");
    int ply = 5;
    int lowest = -MATE_SCORE + ply;
    int highest = MATE_SCORE - ply - 1;
    struct {
        int alpha;
        int score;
        unsigned long long nodes;
    } cases[] = {
        { lowest - 1,  lowest,      0 },
        { lowest,      -400,        3 },
        { highest - 1, -400,        1 },
        { highest,     highest,     0 },
        { highest + 2, highest + 2, 0 }
    };
    int types[] = { SCOUT_NODE, CUT_NODE };
    for (int i = 0; i < 2; i++) {
        for (int j = 0; j < 5; j++) {
            struct SearchStats stats = { 0 };
            struct SearchResult result;
            clear_move_hints(&hints);
            int alpha = cases[j].alpha;
            assert(negamax(&position, 1, ply, types[i], alpha, alpha + 1,
                           -1, NULL, NULL, &hints, &stats, &result));
            assert(result.score == cases[j].score && stats.nodes == cases[j].nodes);
            /* The searched escape is the line only when it beats alpha. */
            if (stats.nodes > 0 && result.score > alpha)
                expect_move(result, "h8g8");
            else
                assert(result.pv_length == 0);
        }
    }
}

static void test_capture_ordering(void)
{
    /* All three take the same rook. With equal capture scores the pawn,
       queen and king appear in piece generation order. */
    struct Position position = position_from_fen("7k/8/8/3r4/2P1K3/8/8/3Q4", "w", "-");
    struct Move king = legal_move_named(position, "e4d5");
    struct Move queen = legal_move_named(position, "d1d5");
    struct Move pawn = legal_move_named(position, "c4d5");
    struct Move moves[] = { king, queen, pawn };
    order_captures_first(&position, moves, 3, NULL);
    expect_same_move(moves[0], pawn);
    expect_same_move(moves[1], queen);
    expect_same_move(moves[2], king);

    /* Both moves gain a pawn. The queen captures on an occupied square;
       the empty en passant destination gives the pawn capture less priority. */
    position = position_from_fen("7k/8/8/3pP3/8/8/8/K2Q4", "w", "d6");
    moves[0] = legal_move_named(position, "d1d5");
    pawn = legal_move_named(position, "e5d6");
    moves[1] = pawn;
    order_captures_first(&position, moves, 2, NULL);
    expect_same_move(moves[0], legal_move_named(position, "d1d5"));
    expect_same_move(moves[1], pawn);
}

static void test_probcut_capture_history(void)
{
    struct Position position = position_from_fen("3q3k/8/8/3r4/2P5/8/8/K2R4", "w", "-");
    struct Move pawn = legal_move_named(position, "c4d5");
    struct Move rook = legal_move_named(position, "d1d5");
    struct Move *moves = malloc(MAX_MOVES * sizeof(*moves));
    assert(moves != NULL);
    clear_move_hints(&hints);
    /* Both moves take the same victim and pass at equality. The pawn wins
       the initial tie. A history bonus moves the rook to the front. */
    assert(generate_probcut_captures(&position, moves, 1276, NULL, &hints) == 2);
    expect_same_move(moves[0], pawn);
    expect_same_move(moves[1], rook);
    update_capture_history(&hints, &position, rook, 64);
    assert(generate_probcut_captures(&position, moves, 1276, NULL, &hints) == 2);
    expect_same_move(moves[0], rook);
    expect_same_move(moves[1], pawn);
    assert(generate_probcut_captures(&position, moves, 1277, NULL, &hints) == 0);
    free(moves);
}

static void test_probcut_verification(void)
{
    /* White has a rook for a queen (-400). Rxg1 leaves White a rook up
       (+500). At beta 330 the extra 170 makes +500 exactly enough. */
    struct Position position = position_from_fen("7k/8/8/8/8/8/8/KR4q1", "w", "-");
    struct Move capture = legal_move_named(position, "b1g1");
    struct Position child = position;
    assert(apply_move(&child, capture));
    struct PositionHistory history = { 0 };
    remember_position(&history, &position);
    struct SearchStats stats = { 0 };
    stats.table = &table;
    struct SearchResult result;
    /* Each window puts the target at 500. Vary the two earlier evaluations
       to exercise both margin adjustments and their combination. */
    struct { int depth, ours_before, theirs_before, beta, nodes; } cases[] = {
        { 4, -400,   0, 330, 1 },
        { 4, -401,   0, 383, 1 },
        { 4, -400, 403, 360, 1 },
        { 4, -401, 403, 413, 1 },
        { 5, -400,   0, 330, 2 }
    };
    struct TranspositionEntry *entry;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        clear_search_table(&table);
        stats.nodes = 0;
        stats.static_eval_at_ply[0] = cases[i].ours_before;
        stats.static_eval_at_ply[1] = cases[i].theirs_before;
        int beta = cases[i].beta;
        assert(negamax(&position, cases[i].depth, 2, CUT_NODE, beta - 1, beta, -1, NULL,
                       &history, NULL, &stats, &result));
        assert(result.score == beta && result.pv_length == 0);
        assert(stats.nodes == (unsigned)cases[i].nodes && history.count == 1);
        entry = find_table_entry(&table, &position);
        assert(entry->bound == BOUND_LOWER && entry->depth == cases[i].depth - 3);
        assert(entry->score == 500 && entry->static_eval == -400);
        expect_same_move(entry->move, capture);
    }

    /* A sufficiently deep saved score below target suppresses the trial.
       At equality the trial goes ahead and saves the verified bound. */
    for (int saved_score = 499; saved_score <= 500; saved_score++) {
        clear_search_table(&table);
        seed_table_entry(&position, -400, saved_score, 1, 1, BOUND_UPPER, 0, &capture);
        stats.nodes = 0;
        assert(negamax(&position, 4, 1, SCOUT_NODE, 329, 330, -1, NULL, &history, NULL, &stats, &result));
        entry = find_table_entry(&table, &position);
        if (saved_score == 499) {
            assert(entry->depth == 4 && stats.nodes > 1);
        } else {
            assert(entry->depth == 1 && result.score == 330 && stats.nodes == 1);
        }
    }

    /* With a target of +700 the ordinary horizon score of +500 ends the
       trial immediately. The saved capture gets just one turn. */
    clear_search_table(&table);
    stats.static_eval_at_ply[1] = -400;
    stats.nodes = 0;
    int score;
    struct Move winner;
    assert(search_probcut(&position, 5, 1, CUT_NODE, 700, &capture, &history, NULL, &stats, &winner, &score));
    assert(winner.from == -1 && stats.nodes == 1 && history.count == 1);

    /* A quiescence upper bound of -760 for Black now passes the screen.
       At depth five Black gets a full ply to challenge it. */
    clear_search_table(&table);
    seed_table_entry(&child, -500, -760, 0, 2, BOUND_UPPER, 0, NULL);
    stats.nodes = 0;
    assert(search_probcut(&position, 5, 1, CUT_NODE, 700, &capture, &history, NULL, &stats, &winner, &score));
    assert(winner.from == -1 && stats.nodes > 1 && history.count == 1);

    /* The capture fits in the node counter, but the verification reply
       cannot be counted. Unwind the child on this failure as well. */
    clear_search_table(&table);
    seed_table_entry(&child, -500, -760, 0, 2, BOUND_UPPER, 0, NULL);
    stats.nodes = ULLONG_MAX - 1;
    assert(!search_probcut(&position, 5, 1, CUT_NODE, 700, &capture, &history, NULL, &stats, &winner, &score));
    assert(history.count == 1 && stats.nodes == ULLONG_MAX);
}

static void test_probcut_live_slot(void)
{
    /* Two boards from King's Gambit depth 23 share table group 3161 with
       different tags. The second is reached inside the first's null-move
       search and replaces its slot before ProbCut checks the table. */
    char *parent_fields[6] = { "r1b1kbnr/ppp2p2/2np3p/6pq/3PPp1P/2NB1N2/PPP3P1/R1BQK2R",
                                "b", "kq", "-", "2", "2" };
    char *writer_fields[6] = { "r1b1kbnr/ppp2p2/7p/3Pp1pQ/4Pp1P/2NB4/PPP3P1/R1B1K2R",
                                "b", "kq", "-", "0", "2" };
    struct Position parent, writer;
    assert(read_fen(&parent, parent_fields) && read_fen(&writer, writer_fields));
    uint64_t parent_key = search_table_key(&parent);
    uint64_t writer_key = search_table_key(&writer);
    assert(parent_key != writer_key);
    int group = table_group_index(parent_key);
    assert(group == table_group_index(writer_key));
    assert((uint16_t)parent_key != (uint16_t)writer_key);

    clear_search_table(&table);
    seed_table_entry(&parent, 162, 158, 6, 14, BOUND_LOWER, 0, NULL);
    /* Fill the sibling slots with deeper entries so writer evicts parent. */
    for (int i = 1; i < ENTRIES_PER_GROUP; i++) {
        struct TranspositionEntry *sibling = &table.groups[group].entries[i];
        sibling->occupied = 1;
        sibling->key_tag = (uint16_t)(i + 1);
        sibling->depth = 10;
        sibling->bound = BOUND_LOWER;
        sibling->generation = table.generation;
    }

    struct TableProbe probe = probe_search_table(&table, &parent, NULL);
    assert(probe.saved.occupied && probe.slot == &table.groups[group].entries[0]);
    assert(probcut_skipped_by_table(&probe, &parent, 9, 14, 160));
    assert(!probcut_skipped_by_table(&probe, &parent, 9, 14, 158));

    /* A shallow quiescence write replaces the live slot. ProbCut reads the
       slot's new depth (-1) and no longer skips the trial. */
    seed_table_entry(&writer, -2211, -1864, -1, 20, BOUND_UPPER, 0, NULL);
    assert(probe.slot->key_tag == (uint16_t)writer_key && probe.slot->depth == -1);
    assert(!probcut_skipped_by_table(&probe, &parent, 9, 14, 160));

    /* If the live slot regains depth six with a higher score, the saved
       score from the initial probe (158) still decides against target 160. */
    probe.slot->depth = 6;
    probe.slot->score = 300;
    assert(probcut_skipped_by_table(&probe, &parent, 9, 14, 160));
    probe.saved.bound = BOUND_NONE;
    assert(!probcut_skipped_by_table(&probe, &parent, 9, 14, 160));
}

static void test_excluded_move_keys(void)
{
    struct Position position = position_from_fen("4k3/P7/8/3pP3/8/8/8/R3K2R", "w", "d6");
    position.castling[WHITE_QUEENSIDE] = 1;
    position.castling[WHITE_KINGSIDE] = 1;
    /* Keys from the reference for the same six legal moves. */
    struct { char *move; uint64_t key; } cases[] = {
        { "h1h2",  UINT64_C(0xd03e196c79c883b2) },
        { "a7a8n", UINT64_C(0xba70582419dcaf27) },
        { "a7a8q", UINT64_C(0x1838d68021b51f27) },
        { "e5d6",  UINT64_C(0xc575bd16d592f2de) },
        { "e1c1",  UINT64_C(0xdd1ba23bac486e4f) },
        { "e1g1",  UINT64_C(0x47594f78c45ee88a) }
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
        assert(excluded_move_key(legal_move_named(position, cases[i].move)) == cases[i].key);
}

static void test_excluded_move_search(void)
{
    /* The first board has one check evasion. The second has one king
       move out of check. Removing the only move gives the same answer. */
    struct {
        char *board, *side, *move;
    } forced[] = {
        { "7k/2p5/5K2/8/8/8/8/7R", "b", "h8g8" },
        { "8/7p/8/8/8/8/2k5/K7", "w", "a1a2" }
    };
    for (size_t i = 0; i < sizeof(forced) / sizeof(forced[0]); i++) {
        struct Position position = position_from_fen(forced[i].board, forced[i].side, "-");
        struct Move only = legal_move_named(position, forced[i].move);
        struct SearchStats stats = { 0 };
        struct SearchResult result;
        clear_search_table(&table);
        stats.table = &table;
        stats.excluded_at_ply[1] = &only;
        assert(negamax(&position, 1, 1, SCOUT_NODE, 40, 41, -1, NULL, NULL, NULL, &stats, &result));
        assert(result.score == 40 && result.pv_length == 0 && stats.nodes == 0);
        assert(saved_position_count() == 0);
        stats.excluded_at_ply[1] = NULL;
        assert(negamax(&position, 1, 1, SCOUT_NODE, 40, 41, -1, NULL, NULL, NULL, &stats, &result));
        /* The only move is searched and fails low, like the restricted search. */
        assert(result.score <= 40 && result.pv_length == 0);
        assert(stats.nodes == 1);
    }

    /* These two promotions have the same squares but different identities.
       Seed the ordinary result and an upper bound under the restricted key.
       The restricted search must try a real alternative to the saved queen. */
    struct Position position = position_from_fen("7k/P7/8/8/8/8/8/K7", "w", "-");
    struct Move queen = legal_move_named(position, "a7a8q");
    struct Move rook = legal_move_named(position, "a7a8r");
    clear_search_table(&table);
    seed_table_entry(&position, 100, 900, 6, 1, BOUND_EXACT, 0, &queen);
    struct TableProbe restricted = probe_search_table(&table, &position, &queen);
    assert(!restricted.saved.occupied);
    save_search_result(&restricted, 100, 100, 5, 1, BOUND_UPPER, 0, &queen);
    struct SearchStats stats = { 0 };
    struct SearchResult result;
    stats.table = &table;
    stats.excluded_at_ply[1] = &queen;
    assert(negamax(&position, 1, 1, SCOUT_NODE, 399, 400, -1, NULL, NULL, NULL, &stats, &result));
    expect_same_move(result.pv[0], rook);
    assert(result.score == 500 && stats.nodes > 0);
    assert(find_table_entry(&table, &position)->score == 900);
    assert(restricted.slot->bound == BOUND_UPPER && restricted.slot->score == 100);
    struct Position child = position;
    assert(apply_move(&child, rook));
    assert(find_table_entry(&table, &child) != NULL);
    stats.excluded_at_ply[1] = NULL;

    /* The ordinary depth-two scout can cut off by passing with a queen
       ahead. Excluding Kb2 makes it demonstrate the cutoff with a move. */
    position = position_from_fen("7k/8/8/8/8/8/8/K2Q4", "w", "-");
    struct Move step = legal_move_named(position, "a1b2");
    stats.table = NULL;
    stats.excluded_at_ply[2] = &step;
    stats.static_eval_at_ply[0] = 900;
    stats.static_eval_at_ply[1] = -900;
    stats.nodes = 0;
    assert(negamax(&position, 2, 2, SCOUT_NODE, 744, 745, 63, NULL, NULL, NULL, &stats, &result));
    assert(result.score >= 745 && result.pv_length > 0 && stats.nodes > 0);
    assert(!same_move(result.pv[0], step));
    stats.excluded_at_ply[2] = NULL;

    /* ProbCut can see Rxg1 as a saved move or as a generated capture.
       Neither route may try it when it is the excluded move. */
    position = position_from_fen("7k/8/8/8/8/8/8/KR4q1", "w", "-");
    struct Move capture = legal_move_named(position, "b1g1");
    stats.excluded_at_ply[1] = &capture;
    stats.static_eval_at_ply[1] = -400;
    stats.nodes = 0;
    for (int saved = 0; saved <= 1; saved++) {
        struct Move winner;
        int score;
        assert(search_probcut(&position, 4, 1, CUT_NODE, 500, saved ? &capture : NULL,
                              NULL, NULL, &stats, &winner, &score));
        assert(winner.from == -1 && stats.nodes == 0);
    }
}

static void test_singular_search_target(void)
{
    struct Position position = position_from_fen("7k/7r/8/8/8/8/R7/K7", "w", "-");
    struct Move saved = legal_move_named(position, "a1b1");
    struct SearchStats stats = { 0 };
    stats.root_depth = 7;
    struct TranspositionEntry entry = { 0 };
    entry.bound = BOUND_LOWER;
    entry.score = 100;
    entry.depth = 3;
    struct TableProbe probe = { 0 };
    probe.saved = entry;
    probe.slot = &entry;
    int target;
    assert(singular_search_target(&probe, &position, 6, 1, PV_NODE, &stats, &target));
    assert(target == 82);
    assert(!singular_search_target(&probe, &position, 5, 1, PV_NODE, &stats, &target));
    assert(!singular_search_target(&probe, &position, 6, 0, PV_NODE, &stats, &target));
    assert(!singular_search_target(&probe, &position, 6, 14, CUT_NODE, &stats, &target));
    assert(singular_search_target(&probe, &position, 6, 13, CUT_NODE, &stats, &target));

    entry.pv = 1;
    entry.bound = BOUND_EXACT;
    entry.depth = 5;
    stats.pv_at_ply[1] = 1;
    assert(!singular_search_target(&probe, &position, 7, 1, PV_NODE, &stats, &target));
    assert(singular_search_target(&probe, &position, 8, 1, PV_NODE, &stats, &target));
    assert(target == 76);
    assert(singular_search_target(&probe, &position, 6, 1, CUT_NODE, &stats, &target));
    assert(target == 76); /* A marked scout gives alternatives four units per ply. */
    stats.excluded_at_ply[1] = &saved;
    assert(!singular_search_target(&probe, &position, 6, 1, CUT_NODE, &stats, &target));
    stats.excluded_at_ply[1] = NULL;
    entry.depth = 2;
    assert(!singular_search_target(&probe, &position, 6, 1, CUT_NODE, &stats, &target));
    entry.depth = 3;
    entry.bound = BOUND_UPPER;
    assert(!singular_search_target(&probe, &position, 6, 1, CUT_NODE, &stats, &target));
    entry.bound = BOUND_LOWER;
    /* A child reused the slot. Its depth and bound decide whether to
       verify, while the original move's score still sets the target. */
    entry.key_tag = 2;
    entry.score = 300;
    entry.depth = EVAL_ONLY_DEPTH;
    assert(!singular_search_target(&probe, &position, 6, 1, CUT_NODE, &stats, &target));
    entry.depth = 3;
    assert(singular_search_target(&probe, &position, 6, 1, CUT_NODE, &stats, &target));
    assert(target == 76);
    probe.saved.bound = BOUND_NONE;
    assert(!singular_search_target(&probe, &position, 6, 1, CUT_NODE, &stats, &target));
    probe.saved.bound = BOUND_LOWER;
    probe.saved.score = KNOWN_WIN;
    assert(!singular_search_target(&probe, &position, 6, 1, CUT_NODE, &stats, &target));
    probe.saved.score = -KNOWN_WIN;
    assert(!singular_search_target(&probe, &position, 6, 1, CUT_NODE, &stats, &target));
}

static void test_single_singular_extension(void)
{
    /* At clock 98 the quiet king moves bring the fifty-move draw close.
       Keep the board and child hint fixed. Only the saved score changes. */
    struct Position position = position_from_fen("7k/7r/8/8/8/8/R7/K7", "w", "-");
    position.halfmove_clock = 98;
    struct Move saved = legal_move_named(position, "a1b1");
    struct Position child = position;
    assert(apply_move(&child, saved));
    struct Move reply = legal_move_named(child, "h8g8");
    struct PositionHistory history = { 0 };
    remember_position(&history, &position);
    for (int score = 18; score <= 19; score++) {
        clear_move_hints(&hints);
        clear_search_table(&table);
        seed_table_entry(&position, 0, score, 3, 1, BOUND_LOWER, 0, &saved);
        seed_table_entry(&child, 0, 0, EVAL_ONLY_DEPTH, 2, BOUND_NONE, 0, &reply);
        struct SearchStats stats = { 0 };
        stats.root_depth = 7;
        stats.table = &table;
        struct SearchResult result;
        assert(negamax(&position, 6, 1, PV_NODE, -50, 50, -1, NULL, &history, &hints, &stats, &result));
        assert(result.score == -1 && history.count == 1 && stats.excluded_at_ply[1] == NULL);
        /* The alternatives score zero. Equality keeps the normal depth.
           Raising the target to one buys one more ply in the child. */
        struct TranspositionEntry *child_entry = find_table_entry(&table, &child);
        assert(child_entry != NULL);
        if (score == 18) {
            assert(stats.nodes == 32 && child_entry->depth == 4);
        } else {
            assert(stats.nodes == 42 && child_entry->depth == 5);
        }
    }

    /* Even if verification cannot count its first move, release the exclusion. */
    clear_search_table(&table);
    seed_table_entry(&position, 0, 19, 3, 1, BOUND_LOWER, 0, &saved);
    struct SearchStats stats = { 0 };
    stats.root_depth = 7;
    stats.table = &table;
    stats.nodes = ULLONG_MAX;
    struct SearchResult result;
    assert(!negamax(&position, 6, 1, PV_NODE, -50, 50, -1, NULL, &history, NULL, &stats, &result));
    assert(stats.excluded_at_ply[1] == NULL && history.count == 1);
}

static void test_static_eval_after_verification(void)
{
    /* At clock 99 every legal move reaches the fifty-move draw. The two
       table keys let us supply different evaluations for the same board. */
    struct Position position = position_from_fen("7k/7r/8/8/8/8/R7/K7", "w", "-");
    position.halfmove_clock = 99;
    struct Move saved = legal_move_named(position, "a1b1");
    clear_search_table(&table);
    seed_table_entry(&position, 128, 18, 3, 1, BOUND_LOWER, 0, &saved);
    struct TableProbe restricted = probe_search_table(&table, &position, &saved);
    save_search_result(&restricted, 64, 0, EVAL_ONLY_DEPTH, 1, BOUND_NONE, 0, NULL);

    static struct CorrectionHistory corrections[2];
    struct SearchStats stats = { 0 };
    stats.table = &table;
    stats.root_depth = 7;
    stats.corrections = corrections;
    struct SearchResult result;
    assert(negamax(&position, 6, 1, PV_NODE, 40, 41, -1, NULL, NULL, NULL, &stats, &result));
    assert(result.score == 1 && stats.static_eval_at_ply[1] == 64);
    /* The original probe saves its raw 128. Correction history learns
       from the latest evaluation: (1 - 64) * 6 / 8 rounds toward zero. */
    struct TranspositionEntry *entry = find_table_entry(&table, &position);
    assert(entry != NULL && entry->static_eval == 128 && entry->depth == 6);
    struct CorrectionIndex index = correction_index(&position);
    assert(corrections[WHITE].non_pawn[WHITE][index.non_pawn[WHITE]] == -47);
}

static void test_multiple_singular_extensions(void)
{
    /* A PV move can earn only one ply. A capture or promotion can earn two. */
    assert(singular_extension(201, 0, PV_NODE, 0, 1) == 1);
    assert(singular_extension(201, 0, SCOUT_NODE, 0, 0) == 2);

    /* In the same rook ending as Lesson 132, verification returns zero.
       At a scout with a PV-marked entry the target is saved_score - 4 * depth. */
    struct Position position = position_from_fen("7k/7r/8/8/8/8/R7/K7", "w", "-");
    position.halfmove_clock = 98;
    struct Move saved = legal_move_named(position, "a1b1");
    struct Position child = position;
    assert(apply_move(&child, saved));
    struct Move reply = legal_move_named(child, "h8g8");
    struct PositionHistory history = { 0 };
    remember_position(&history, &position);
    struct {
        int depth, target, earlier, beta;
        int child_depth, parent_depth, final_count;
    } cases[] = {
        { 6,  32,  0, -2,  6,  6,  0 },
        { 6,  33,  0, -2,  7,  7,  1 },
        { 6, 200,  0, -2,  7,  7,  1 },
        { 6, 201, 10, -2,  8,  7, 11 },  /* The eleventh is allowed. */
        { 6, 201, 11, -2,  6,  6, 11 },
        {12, 201,  0, -2, 14, 12,  1 },  /* Only the child grows. */
        { 6, 201, 10, 40,  8,  7, 10 },  /* Later siblings inherit ten again. */
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        int depth = cases[i].depth;
        int beta = cases[i].beta;
        int score = cases[i].target + 4 * depth;
        clear_move_hints(&hints);
        clear_search_table(&table);
        seed_table_entry(&position, 0, score, depth - 3, 1, BOUND_LOWER, 1, &saved);
        seed_table_entry(&child, 0, 0, EVAL_ONLY_DEPTH, 2, BOUND_NONE, 0, &reply);
        struct SearchStats stats = { 0 };
        stats.root_depth = 13;
        stats.table = &table;
        stats.multiple_extensions_at_ply[0] = cases[i].earlier;
        struct SearchResult result;
        assert(negamax(&position, depth, 1, SCOUT_NODE, beta - 1, beta, NULL_MOVE_TO,
                       NULL, &history, &hints, &stats, &result));
        struct TranspositionEntry *child_entry = find_table_entry(&table, &child);
        struct TranspositionEntry *parent_entry = find_table_entry(&table, &position);
        assert(child_entry != NULL && child_entry->depth == cases[i].child_depth);
        assert(parent_entry != NULL && parent_entry->depth == cases[i].parent_depth);
        assert(stats.multiple_extensions_at_ply[1] == cases[i].final_count);
    }
}

static void test_singular_verification_cutoff(void)
{
    /* Both thresholds are inclusive. Tablebase and mate scores are outside
       the range where a shallow verification may finish the search. */
    assert(alternatives_can_cut_off(0, 0, 0));
    assert(!alternatives_can_cut_off(0, 1, -2));
    assert(!alternatives_can_cut_off(0, -2, 1));
    assert(!alternatives_can_cut_off(TABLEBASE_LOSS, TABLEBASE_LOSS, TABLEBASE_LOSS));
    assert(!alternatives_can_cut_off(-TABLEBASE_LOSS, 0, 0));
    assert(alternatives_can_cut_off(-TABLEBASE_LOSS - 1, 0, 0));

    /* The alternatives to Kb1 reach zero. With beta at -2 the caller
       gets zero back after verification, before the engine plays Kb1. */
    struct Position position = position_from_fen("7k/7r/8/8/8/8/R7/K7", "w", "-");
    position.halfmove_clock = 98;
    struct Move saved = legal_move_named(position, "a1b1");
    struct Position child = position;
    assert(apply_move(&child, saved));
    struct PositionHistory history = { 0 };
    remember_position(&history, &position);
    clear_move_hints(&hints);
    clear_search_table(&table);
    seed_table_entry(&position, 0, 18, 3, 1, BOUND_LOWER, 0, &saved);
    struct SearchStats stats = { 0 };
    stats.root_depth = 7;
    stats.table = &table;
    struct SearchResult result;
    assert(negamax(&position, 6, 1, PV_NODE, -50, -2, -1, NULL, &history, &hints, &stats, &result));
    assert(result.score == 0 && result.pv_length == 0 && stats.nodes == 2);
    assert(history.count == 1 && stats.excluded_at_ply[1] == NULL);
    struct TranspositionEntry *entry = find_table_entry(&table, &position);
    assert(entry != NULL && entry->depth == 3 && entry->score == 18);
    assert(find_table_entry(&table, &child) == NULL);
}

static void test_shorter_saved_move_search(void)
{
    /* Kb1 has a saved score of 18. The alternatives reach their target
       of zero but stay below beta in every window. */
    struct Position position = position_from_fen("7k/7r/8/8/8/8/R7/K7", "w", "-");
    position.halfmove_clock = 98;
    struct Move saved = legal_move_named(position, "a1b1");
    struct Position child = position;
    assert(apply_move(&child, saved));
    struct Move reply = legal_move_named(child, "h8g8");
    struct PositionHistory history = { 0 };
    remember_position(&history, &position);
    struct {
        int node_type, alpha, beta, child_depth;
    } cases[] = {
        { PV_NODE,  17, 19, 5 }, /* Inside the window. */
        { PV_NODE,  18, 19, 4 }, /* At alpha. */
        { PV_NODE,  17, 18, 3 }, /* At beta. */
        { CUT_NODE, 17, 19, 4 }, /* A wide test window isolates the cut-node rule. */
        { CUT_NODE, 17, 18, 3 }, /* The beta rule takes priority. */
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        clear_move_hints(&hints);
        clear_search_table(&table);
        seed_table_entry(&position, 0, 18, 3, 1, BOUND_LOWER, 0, &saved);
        seed_table_entry(&child, 0, 0, EVAL_ONLY_DEPTH, 2, BOUND_NONE, 0, &reply);
        struct SearchStats stats = { 0 };
        stats.root_depth = 7;
        stats.table = &table;
        struct SearchResult result;
        assert(negamax(&position, 6, 1, cases[i].node_type, cases[i].alpha, cases[i].beta,
                       -1, NULL, &history, &hints, &stats, &result));
        struct TranspositionEntry *child_entry = find_table_entry(&table, &child);
        struct TranspositionEntry *parent_entry = find_table_entry(&table, &position);
        assert(child_entry != NULL && child_entry->depth == cases[i].child_depth);
        assert(parent_entry != NULL && parent_entry->depth == 6);
    }
}

static void test_deep_check_extension(void)
{
    /* Ra8+ checks the king on h8. Ra3 leaves it alone. Set the clock
       to 98 so that a full-depth visit needs very few actual moves. */
    struct Position position = position_from_fen("7k/8/8/8/8/8/R7/K7", "w", "-");
    position.halfmove_clock = 98;
    struct PositionHistory history = { 0 };
    remember_position(&history, &position);
    struct {
        const char *move;
        int depth, ply, saved_depth, saved_score, child_depth;
    } cases[] = {
        { "a2a8", 8,  1, EVAL_ONLY_DEPTH, 0, 7 },
        { "a2a8", 9,  1, EVAL_ONLY_DEPTH, 0, 9 },
        { "a2a3", 9,  1, EVAL_ONLY_DEPTH, 0, 8 },
        { "a2a8", 9, 19, EVAL_ONLY_DEPTH, 0, 9 },
        { "a2a8", 9, 20, EVAL_ONLY_DEPTH, 0, 8 }, /* Twice the root depth. */
        { "a2a8", 9,  1, 6,   0, 7 }, /* Singular verification shortens the search. */
        { "a2a8", 9,  1, 6, 300, 9 }, /* Singular verification earns one ply. */
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        int ply = cases[i].ply;
        struct Move move = legal_move_named(position, cases[i].move);
        struct Position child = position;
        assert(apply_move(&child, move));
        struct Move reply = legal_move_named(child, "h8g7");
        clear_move_hints(&hints);
        clear_search_table(&table);
        enum ScoreBound bound = cases[i].saved_depth == EVAL_ONLY_DEPTH ? BOUND_NONE : BOUND_LOWER;
        seed_table_entry(&position, 0, cases[i].saved_score, cases[i].saved_depth, ply, bound, 0, &move);
        seed_table_entry(&child, 0, 0, EVAL_ONLY_DEPTH, ply + 1, BOUND_NONE, 0, &reply);
        struct SearchStats stats = { 0 };
        stats.root_depth = 10;
        stats.table = &table;
        struct SearchResult result;
        assert(negamax(&position, cases[i].depth, ply, PV_NODE, 100, 101,
                       -1, NULL, &history, &hints, &stats, &result));
        struct TranspositionEntry *entry = find_table_entry(&table, &child);
        assert(entry != NULL && entry->depth == cases[i].child_depth);
    }
}

static void test_promotion_stages(void)
{
    /* White can advance on c8 or take the rook on b8. Both queen
       promotions come first. The other six choices use quiet history. */
    struct Position position = position_from_fen("1r6/2P4k/2K5/8/8/8/8/8", "w", "-");
    const char *expected[] = {
        "c7b8q", "c7c8q", "c7b8r", "c7b8b", "c7b8n", "c7c8r", "c7c8b", "c7c8n",
        "c6c5", "c6d5", "c6d6", "c6d7"
    };
    struct Move *moves = malloc(MAX_MOVES * sizeof(struct Move));
    assert(moves != NULL);
    int count = generate_moves(&position, moves);
    assert(count == (int)(sizeof expected / sizeof expected[0]));
    clear_move_hints(&hints);
    order_captures_first(&position, moves, count, &hints);
    order_quiet_moves(&position, moves, count, &hints, 0, 1);
    defer_losing_captures(&position, moves, count, &hints);
    for (int i = 0; i < count; i++)
        expect_same_move(moves[i], legal_move_named(position, expected[i]));
    assert(!is_quiet_move(&position, moves[2])); /* cxb8=R is still a tactical move. */

    /* A higher history score brings the forward underpromotions ahead
       of the capturing ones. A negative capture score defers only c8=Q. */
    int c7 = moves[1].from, c8 = moves[1].to;
    hints.quiet_history[WHITE][c7][c8] = 1;
    hints.capture_history[WHITE_PAWN][c8][EMPTY] = -32;
    order_captures_first(&position, moves, count, &hints);
    order_quiet_moves(&position, moves, count, &hints, 0, 1);
    defer_losing_captures(&position, moves, count, &hints);
    expect_same_move(moves[1], legal_move_named(position, "c7c8r"));
    expect_same_move(moves[2], legal_move_named(position, "c7c8b"));
    expect_same_move(moves[3], legal_move_named(position, "c7c8n"));
    int first = first_ordinary_quiet(&position, moves, count, NULL, hints.killers[0], NULL);
    assert(first == 1);
    assert(skip_later_quiets(&position, moves, count, first, first) == 3);
    expect_same_move(moves[2], legal_move_named(position, "c7c8q"));
    free(moves);
}

static void test_deferred_captures(void)
{
    struct Position position = position_from_fen("7k/8/4p1p1/3r3p/2P5/8/8/K2Q4", "w", "-");
    struct Move pawn = legal_move_named(position, "c4d5");
    struct Move queen_rook = legal_move_named(position, "d1d5");
    struct Move queen_pawn = legal_move_named(position, "d1h5");
    struct Move king_step = legal_move_named(position, "a1b1");
    struct Move queen_step = legal_move_named(position, "d1b1");
    struct Move moves[] = { pawn, queen_rook, queen_pawn, king_step, queen_step };
    defer_losing_captures(&position, moves, 5, NULL);
    expect_same_move(moves[0], pawn);
    expect_same_move(moves[1], king_step);
    expect_same_move(moves[2], queen_step);
    expect_same_move(moves[3], queen_rook);
    expect_same_move(moves[4], queen_pawn);

    /* The second candidate is the king step. Skip the later queen step,
       then search both deferred captures in their original order. */
    assert(skip_later_quiets(&position, moves, 5, 1, 1) == 4);
    expect_same_move(moves[1], king_step);
    expect_same_move(moves[2], queen_rook);
    expect_same_move(moves[3], queen_pawn);

    /* Bxd5 exd5 costs 44 reference units. Taking a knight allows a loss
       of up to 341, so this capture stays ahead of the quiet move. */
    position = position_from_fen("7k/8/4p3/3n4/2B5/8/8/K7", "w", "-");
    struct Move bishop = legal_move_named(position, "c4d5");
    moves[0] = bishop;
    moves[1] = legal_move_named(position, "a1b1");
    defer_losing_captures(&position, moves, 2, NULL);
    expect_same_move(moves[0], bishop);
}

static void test_main_capture_stages(void)
{
    struct Move *moves = malloc(MAX_MOVES * sizeof(struct Move));
    assert(moves != NULL);
    struct Position position = position_from_fen("7k/8/8/8/1p1R2q1/8/3p4/K7", "w", "-");
    struct Move queen = legal_move_named(position, "d4g4");
    struct Move guarded_pawn = legal_move_named(position, "d4b4");
    struct Move free_pawn = legal_move_named(position, "d4d2");
    struct QuietStage quiets = { 0 };
    int count = generate_main_moves(&position, moves, NULL, 1, &quiets);
    assert(count == 14);
    /* Rxg4 displaces Rxd2, giving Rxb4 the first turn among tied pawns. */
    expect_same_move(moves[0], queen);
    expect_same_move(moves[1], guarded_pawn);
    expect_same_move(moves[2], free_pawn);

    defer_losing_captures(&position, moves, count, NULL);
    expect_same_move(moves[0], queen);
    expect_same_move(moves[1], free_pawn);
    for (int i = 2; i < count - 1; i++)
        assert(!in_capture_stage(&position, moves[i]));
    expect_same_move(moves[count - 1], guarded_pawn);
    free(quiets.candidates);

    /* The e3 knight can aim at the queen but is pinned to the king.
       Its swap still leaves hxg3 before bxc3 in the main search. */
    position = position_from_fen("4r2k/8/8/8/6q1/2p1N1p1/1P5P/4K3", "w", "-");
    count = generate_main_moves(&position, moves, NULL, 1, &quiets);
    assert(count == 7);
    expect_same_move(moves[0], legal_move_named(position, "h2g3"));
    expect_same_move(moves[1], legal_move_named(position, "b2c3"));
    for (int i = 2; i < count; i++)
        assert(!in_capture_stage(&position, moves[i]));
    free(quiets.candidates);
    free(moves);
}

static void test_partial_quiet_order(void)
{
    struct Position position;
    set_start_position(&position);
    clear_move_hints(&hints);
    const char *pushes[] = { "a2a3", "b2b3", "c2c3", "d2d3", "e2e3", "f2f3" };
    const int history[] = { -30, -22, -35, -25, 0, 0 };
    const char *expected[2][6] = {
        { "e2e3", "f2f3", "a2a3", "d2d3", "b2b3", "c2c3" },
        { "e2e3", "f2f3", "b2b3", "d2d3", "a2a3", "c2c3" }
    };
    for (int depth = 1; depth <= 2; depth++) {
        struct Move moves[6];
        for (int i = 0; i < 6; i++) {
            moves[i] = legal_move_named(position, pushes[i]);
            hints.quiet_history[WHITE][moves[i].from][moves[i].to] = history[i];
        }
        order_quiet_moves(&position, moves, 6, &hints, 0, depth);
        for (int i = 0; i < 6; i++)
            expect_same_move(moves[i], legal_move_named(position, expected[depth - 1][i]));
    }

    /* Only castling clears the depth-one threshold. It displaces h4 from
       the second slot, then the rook on f8 rules out castling through f1. */
    position = position_from_fen("k4r2/8/8/8/8/8/7P/4K2R", "w", "-");
    position.castling[WHITE_KINGSIDE] = 1;
    struct Move *moves = malloc(MAX_MOVES * sizeof(struct Move));
    assert(moves != NULL);
    int count = collect_moves(&position, moves, 0);
    for (int i = 0; i < count; i++) {
        struct Move move = moves[i];
        if (move.rook_from < 0)
            hints.quiet_history[WHITE][move.from][move.to] = -40;
    }
    const char *legal[] = { "h2h3", "h1f1", "h1g1", "e1d1", "e1d2", "e1e2", "h2h4" };
    struct QuietStage quiets = { 0 };
    count = generate_main_moves(&position, moves, &hints, 1, &quiets);
    assert(count == 7);
    begin_quiet_stage(&position, &quiets, &hints, 0, moves, 0);
    for (int i = 0; i < count; i++)
        expect_same_move(moves[i], legal_move_named(position, legal[i]));
    free(quiets.candidates);
    free(moves);
    clear_move_hints(&hints);
}

static void test_quiet_stage_reads_current_history(void)
{
    struct Position position;
    set_start_position(&position);
    struct Move d4 = legal_move_named(position, "d2d4");
    struct Move c4 = legal_move_named(position, "c2c4");
    struct Move h3 = legal_move_named(position, "h2h3");
    struct Move g3 = legal_move_named(position, "g2g3");
    struct Move a3 = legal_move_named(position, "a2a3");
    struct Move *moves = malloc(MAX_MOVES * sizeof(struct Move));
    assert(moves != NULL);

    for (int bonus = 0; bonus <= 128; bonus += 128) {
        clear_move_hints(&hints);
        hints.killers[0][0] = c4;
        struct QuietStage quiets = { 0 };
        int count = generate_main_moves(&position, moves, &hints, 1, &quiets);
        assert(count == 20);
        order_quiet_replies(&position, moves, count, hints.killers[0], NULL);
        search_move_first(moves, count, &d4);
        int first = first_ordinary_quiet(&position, moves, count, &d4, hints.killers[0], NULL);
        assert(first == 2);
        /* Supply the feedback an earlier branch could have left for h3. */
        update_quiet_history(&hints.quiet_history[WHITE][h3.from][h3.to], bonus);
        begin_quiet_stage(&position, &quiets, &hints, 0, moves, first);
        expect_same_move(moves[0], d4);
        expect_same_move(moves[1], c4);
        expect_same_move(moves[2], bonus ? h3 : a3);
        update_quiet_history(&hints.quiet_history[WHITE][g3.from][g3.to], 512);
        expect_same_move(moves[3], bonus ? a3 : legal_move_named(position, "b2b3"));
        assert(move_index(moves + first, count - first, &d4) < 0);
        assert(move_index(moves + first, count - first, &c4) < 0);
        free(quiets.candidates);
    }
    free(moves);
    clear_move_hints(&hints);
}

static void test_quiet_move_limit(void)
{
    struct Position position = position_from_fen("7k/8/8/8/8/8/8/KN6", "w", "-");
    struct SearchStats stats = { 0 };
    struct SearchResult result;
    /* Alpha is above the knight's value of 300 and below the futility
       estimate, so the move-count limit decides how many moves survive. */
    for (int earlier = 299; earlier <= 301; earlier++) {
        stats.nodes = 0;
        stats.static_eval_at_ply[0] = earlier;
        assert(negamax(&position, 1, 2, SCOUT_NODE, 450, 451,
                       -1, NULL, NULL, NULL, &stats, &result));
        assert(stats.nodes == (earlier < 300 ? 4 : 2));
    }

    /* The two killers and the countermove all precede ordinary quiets.
       Even the third hint survives a limit of two. */
    clear_move_hints(&hints);
    hints.killers[2][0] = legal_move_named(position, "b1c3");
    hints.killers[2][1] = legal_move_named(position, "b1a3");
    hints.countermove[BLACK_KING][63] = legal_move_named(position, "a1a2");
    /* Give both later hints enough history to pass the separate reply test. */
    hints.replies_at_ply[2] = &hints.continuation[BLACK_KING][63];
    hints.replies_at_ply[2]->score[WHITE_KNIGHT][hints.killers[2][1].to] = 2;
    hints.replies_at_ply[2]->score[WHITE_KING][hints.countermove[BLACK_KING][63].to] = 2;
    stats.nodes = 0;
    assert(negamax(&position, 1, 2, SCOUT_NODE, 450, 451,
                   63, NULL, NULL, &hints, &stats, &result));
    assert(stats.nodes == 3);

    /* Black's knight cannot enable pruning for White. All three king
       moves and both pawn pushes survive. */
    position = position_from_fen("6nk/8/8/8/8/8/4P3/K7", "w", "-");
    stats.nodes = 0;
    assert(negamax(&position, 1, 1, SCOUT_NODE, 500, 501,
                   -1, NULL, NULL, NULL, &stats, &result));
    assert(stats.nodes == 5);

    /* In check, try all four king escapes and carry White's last
       evaluation forward for the next time White is on move. */
    position = position_from_fen("4r2k/8/8/8/8/8/8/N3K3", "w", "-");
    stats.nodes = 0;
    assert(negamax(&position, 1, 2, SCOUT_NODE, 1000, 1001,
                   -1, NULL, NULL, NULL, &stats, &result));
    assert(stats.nodes == 4 && stats.static_eval_at_ply[2] == stats.static_eval_at_ply[0]);
}

static void test_reply_history_pruning(void)
{
    struct Position position = position_from_fen("7k/8/8/8/8/8/8/KN6", "w", "-");
    struct SearchStats stats = { 0 };
    struct SearchResult result;
    struct Move first = legal_move_named(position, "b1a3");
    struct Move second = legal_move_named(position, "b1c3");
    clear_move_hints(&hints);
    hints.killers[4][0] = first;
    hints.killers[4][1] = second;
    stats.static_eval_at_ply[2] = 300;
    /* At ply four the incoming moves are in slots 4, 3, 2 and 1.
       Give the unused third move a large value to detect a wrong offset. */
    for (int i = 1; i <= 4; i++)
        hints.replies_at_ply[i] = &hints.continuation[BLACK_KING][i];
    hints.replies_at_ply[4]->score[WHITE_KNIGHT][second.to] = 1;
    hints.replies_at_ply[3]->score[WHITE_KNIGHT][second.to] = -1;
    hints.replies_at_ply[2]->score[WHITE_KNIGHT][second.to] = 100;
    for (int oldest = -1; oldest <= 0; oldest++) {
        stats.nodes = 0;
        hints.replies_at_ply[1]->score[WHITE_KNIGHT][second.to] = oldest;
        assert(negamax(&position, 1, 4, SCOUT_NODE, 450, 451,
                       63, NULL, NULL, &hints, &stats, &result));
        assert(stats.nodes == (oldest < 0 ? 1 : 2));
    }

    /* At depth two, -31 * 128 falls below -3875 and -30 * 128 passes.
       Each played move reaches the fifty-move draw, so it costs one node. */
    position.halfmove_clock = 99;
    for (int oldest = -31; oldest <= -30; oldest++) {
        stats.nodes = 0;
        hints.replies_at_ply[1]->score[WHITE_KNIGHT][second.to] = oldest;
        assert(negamax(&position, 2, 4, SCOUT_NODE, 450, 451,
                       63, NULL, NULL, &hints, &stats, &result));
        assert(stats.nodes == (oldest == -31 ? 2 : 3));
    }

    /* Now Nc3 gives check. Even negative history must let Black respond. */
    position = position_from_fen("8/8/8/3k4/8/8/8/KN6", "w", "-");
    hints.replies_at_ply[1]->score[WHITE_KNIGHT][second.to] = -1;
    stats.nodes = 0;
    assert(negamax(&position, 1, 4, SCOUT_NODE, 1000, 1001,
                   35, NULL, NULL, &hints, &stats, &result));
    assert(stats.nodes > 2);

    /* After a pass the latest row contributes -1. The row two plies
       back still counts. Its single point lets Nc3 survive pruning. */
    position = position_from_fen("7k/8/8/8/8/8/8/KN6", "w", "-");
    position.halfmove_clock = 99;
    hints.replies_at_ply[1]->score[WHITE_KNIGHT][second.to] = 0;
    for (int older = 0; older <= 1; older++) {
        hints.replies_at_ply[3]->score[WHITE_KNIGHT][second.to] = older;
        stats.nodes = 0;
        assert(negamax(&position, 1, 4, SCOUT_NODE, 450, 451,
                       NULL_MOVE_TO, NULL, NULL, &hints, &stats, &result));
        assert(stats.nodes == (older == 0 ? 1U : 2U));
    }

    /* Qxd5 fails first. Skip Kb1 by history, try Ka2, then cut off on
       Qb1. Of the two king moves only Ka2 earns a quiet-history penalty. */
    position = position_from_fen("7k/8/4p3/3r4/8/8/8/K2Q4", "w", "-");
    first = legal_move_named(position, "d1d5");
    struct Move kb1 = legal_move_named(position, "a1b1");
    struct Move ka2 = legal_move_named(position, "a1a2");
    struct Move qb1 = legal_move_named(position, "d1b1");
    clear_move_hints(&hints);
    hints.killers[1][0] = kb1;
    hints.killers[1][1] = ka2;
    hints.countermove[BLACK_KING][63] = qb1;
    hints.replies_at_ply[1] = &hints.continuation[BLACK_KING][63];
    hints.replies_at_ply[1]->score[WHITE_KING][ka2.to] = 2;
    hints.replies_at_ply[1]->score[WHITE_QUEEN][qb1.to] = 2;
    stats.root_window = 0; /* Start a new search with the wider PV window. */
    assert(negamax(&position, 1, 1, PV_NODE, -INFINITE_SCORE, 200,
                   63, &first, NULL, &hints, &stats, &result));
    expect_move(result, "d1b1");
    assert(hints.quiet_history[WHITE][kb1.from][kb1.to] == 0);
    assert(hints.quiet_history[WHITE][ka2.from][ka2.to] == -2);
}

static void test_quiet_futility(void)
{
    /* Na3 is tried first. Both knight moves reach the fifty-move draw,
       so neither raises alpha and the number of nodes tells us if Nc3 ran. */
    struct Position position = position_from_fen("7k/8/8/8/8/8/8/KN6", "w", "-");
    position.halfmove_clock = 99;
    struct Move first = legal_move_named(position, "b1a3");
    struct Move second = legal_move_named(position, "b1c3");
    struct {
        int depth, main_history, last_reply, alpha, nodes;
    } cases[] = {
        { 1,    0,  0, 536, 2 },  /* 300 + 237 = 537. */
        { 1,    0,  0, 537, 1 },
        { 1,   -1,  0, 535, 1 },  /* A negative entry lowers the estimate by two. */
        { 1,  127,  0, 791, 1 },  /* 127 history points add 254 score units. */
        { 1,  127,  1, 917, 2 },  /* 128 points also add a whole ply. */
        { 1,  127,  1, 918, 1 },
        { 2, -127, -1, 155, 3 },  /* 300 + 237 - 125 - 256 = 156. */
        { 2, -127, -1, 156, 2 }
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        clear_move_hints(&hints);
        hints.killers[4][0] = first;
        hints.killers[4][1] = second;
        for (int ply = 1; ply <= 4; ply++)
            hints.replies_at_ply[ply] = &hints.continuation[BLACK_KING][ply];
        hints.replies_at_ply[4]->score[WHITE_KNIGHT][second.to] = cases[i].last_reply;
        hints.quiet_history[WHITE][second.from][second.to] = cases[i].main_history;
        struct SearchStats stats = { 0 };
        stats.root_window = 39;
        stats.static_eval_at_ply[2] = 300;
        struct SearchResult result;
        int alpha = cases[i].alpha;
        assert(negamax(&position, cases[i].depth, 4, SCOUT_NODE, alpha, alpha + 1,
                       63, &first, NULL, &hints, &stats, &result));
        assert(stats.nodes == (unsigned long long)cases[i].nodes);
    }
}

static void test_quiet_exchange_pruning(void)
{
    /* d3 is empty. The knight on e5 can take a pawn that advances there,
       and White has no recapture. Its loss in exchange units is 208. */
    struct Position position = position_from_fen("7k/8/8/4n3/8/8/3P4/KN6", "w", "-");
    position.halfmove_clock = 99;
    struct Move first = legal_move_named(position, "b1a3");
    struct Move push = legal_move_named(position, "d2d3");
    assert(exchange_reaches(&position, push, -208));
    assert(!exchange_reaches(&position, push, -207));

    /* Na3 reaches the fifty-move draw. Try d3 next, giving it 300 reply
       history points plus either 83 or 84 main history points. This raises
       its estimated depth from zero to two or three plies, respectively. */
    for (int main_history = 83; main_history <= 84; main_history++) {
        clear_move_hints(&hints);
        hints.killers[4][0] = first;
        hints.killers[4][1] = push;
        for (int ply = 1; ply <= 4; ply++) {
            hints.replies_at_ply[ply] = &hints.continuation[BLACK_KING][ply];
            hints.replies_at_ply[ply]->score[WHITE_PAWN][push.to] = 100;
        }
        hints.quiet_history[WHITE][push.from][push.to] = main_history;
        struct SearchStats stats = { 0 };
        stats.static_eval_at_ply[2] = 100;
        struct SearchResult result;
        assert(negamax(&position, 1, 4, SCOUT_NODE, 180, 181,
                       63, &first, NULL, &hints, &stats, &result));
        if (main_history == 83)
            assert(stats.nodes == 1);  /* A loss of 208 exceeds 25 * 2 * 2. */
        else
            assert(stats.nodes == 2);  /* The same loss fits within 25 * 3 * 3. */
    }
}

static void test_capture_history_after_saved_move(void)
{
    struct Position position = position_from_fen("7k/8/8/3r2p1/2P5/8/8/K2Q4", "w", "-");
    struct Move check = legal_move_named(position, "d1h5");
    struct Move pawn = legal_move_named(position, "c4d5");
    struct Move queen = legal_move_named(position, "d1d5");
    clear_move_hints(&hints);
    assert(capture_score(&position, pawn, &hints) == 558);
    assert(capture_score(&position, queen, &hints) == 558);

    /* After Qh5+ Kg7, White tries cxd5 at depth one. Its history change
       of -27 breaks the tie when the root finally scores the captures. */
    struct SearchStats stats = { 0 };
    struct SearchResult result;
    assert(negamax(&position, 3, 0, PV_NODE, -2000, 2000, -1, &check,
                   NULL, &hints, &stats, &result));
    expect_same_move(result.pv[0], queen);
    assert(result.score == 1000 && stats.nodes == 76);
}

static void test_capture_history(void)
{
    /* Both pieces can take the rook. Search Qxd5 first at depth two and
       let it cut off. Its history bonus should break the tie with the pawn. */
    struct Position position = position_from_fen("7k/8/8/3r4/2P5/8/8/K2Q4", "w", "-");
    struct Move pawn = legal_move_named(position, "c4d5");
    struct Move queen = legal_move_named(position, "d1d5");
    struct Move moves[] = { queen, pawn };
    clear_move_hints(&hints);
    order_captures_first(&position, moves, 2, &hints);
    expect_same_move(moves[0], pawn);

    struct SearchStats stats = { 0 };
    struct SearchResult result;
    int success = negamax(&position, 2, 0, SCOUT_NODE, -101, -100, -1, &queen, NULL, &hints, &stats, &result);
    assert(success && result.score >= -100);
    expect_same_move(result.pv[0], queen);
    assert(hints.capture_history[WHITE_QUEEN][queen.to][WHITE_ROOK] == 290);
    assert(hints.capture_history[WHITE_PAWN][queen.to][WHITE_ROOK] == 0);
    order_captures_first(&position, moves, 2, &hints);
    expect_same_move(moves[0], queen);
    clear_move_hints(&hints);
    order_captures_first(&position, moves, 2, &hints);
    expect_same_move(moves[0], pawn);

    /* This time Qxd5 fails to improve alpha, then a quiet move cuts off.
       The capture loses credit even though the winning move was quiet. */
    position = position_from_fen("7k/8/4p3/3r4/8/8/8/K2Q4", "w", "-");
    success = negamax(&position, 1, 0, SCOUT_NODE, 199, 200, -1, &queen, NULL, &hints, &stats, &result);
    assert(success && result.score >= 200);
    assert(hints.capture_history[WHITE_QUEEN][queen.to][WHITE_ROOK] == -134);

    /* En passant and a quiet promotion both have an empty destination.
       A depth-one best move earns -27. Its score of -1 now demands SEE
       of at least +1, so en passant (reference SEE zero) moves back. */
    position = position_from_fen("7k/8/8/3pP3/8/8/8/K7", "w", "d6");
    struct Move ep = legal_move_named(position, "e5d6");
    moves[0] = ep;
    moves[1] = legal_move_named(position, "a1a2");
    success = negamax(&position, 1, 0, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE, -1, &ep, NULL,
                      &hints, &stats, &result);
    assert(success && same_move(result.pv[0], ep));
    assert(hints.capture_history[WHITE_PAWN][ep.to][EMPTY] == -27);
    assert(capture_score(&position, ep, &hints) == -1);
    defer_losing_captures(&position, moves, 2, &hints);
    expect_same_move(moves[1], ep);
}

static void test_quiescence_exchange_threshold(void)
{
    /* Black's e6 pawn can take back on d5. Trading a bishop for the
       knight costs 44 internal units. Trading a queen for it costs 1757. */
    struct Position position = position_from_fen("7k/8/4p3/3n4/2B5/8/8/K7", "w", "-");
    struct Move capture = legal_move_named(position, "c4d5");
    struct SearchStats stats = { 0 };
    struct SearchResult result;
    assert(exchange_reaches(&position, capture, -83));
    assert(negamax(&position, -1, 0, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                   capture.to, NULL, NULL, NULL, &stats, &result));
    assert(stats.nodes == 2);
    position = position_from_fen("7k/8/4p3/3n4/2Q5/8/8/K7", "w", "-");
    assert(!exchange_reaches(&position, capture, -83));
    stats.nodes = 0;
    assert(negamax(&position, -1, 0, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                   capture.to, NULL, NULL, NULL, &stats, &result));
    assert(stats.nodes == 0 && result.score == 500 && result.pv_length == 0);

    /* At the loss threshold, even a bad exchange might save the game.
       A table bound one point higher enables the filter. */
    clear_search_table(&table);
    stats.table = &table;
    for (int score = TABLEBASE_LOSS; score <= TABLEBASE_LOSS + 1; score++) {
        seed_table_entry(&position, 500, score, 0, 0, BOUND_UPPER, 0, NULL);
        stats.nodes = 0;
        assert(negamax(&position, -1, 0, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                       capture.to, NULL, NULL, NULL, &stats, &result));
        assert((stats.nodes > 0) == (score == TABLEBASE_LOSS));
    }
    stats.table = NULL;

    /* The only evasion Qxd1 loses to ...Rxd1 mate. Search both real moves
       so that the mate is reported at its actual distance. */
    position = position_from_fen("3r3k/8/8/8/6Q1/8/PP6/K2r4", "w", "-");
    struct Move block = legal_move_named(position, "g4d1");
    assert(!exchange_reaches(&position, block, -83));
    stats.nodes = 0;
    assert(negamax(&position, -1, 0, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                   -1, NULL, NULL, NULL, &stats, &result));
    assert(result.score == -MATE_SCORE + 2 && result.pv_length == 2 && stats.nodes == 2);
    expect_move(result, "g4d1");

    /* Free a2 and search Ka2 first. Once that evasion has a score,
       the very same losing queen capture can be skipped. */
    position = position_from_fen("3r3k/8/8/8/6Q1/8/1P6/K2r4", "w", "-");
    struct Move escape = legal_move_named(position, "a1a2");
    stats.nodes = 0;
    assert(negamax(&position, -1, MAX_SEARCH_PLY - 1, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                   -1, &escape, NULL, NULL, &stats, &result));
    assert(stats.nodes == 1);
    expect_move(result, "a1a2");
}

static void test_quiescence_capture_history(void)
{
    /* Rxd2 exd2 trades rooks, while Rxg4 wins a rook. Both captures
       pass the exchange test, so history can improve their order. */
    struct Position position = position_from_fen("7k/8/8/8/3R2r1/4p3/3r4/K7", "w", "-");
    struct Move winning = legal_move_named(position, "d4g4");
    clear_move_hints(&hints);
    struct SearchStats stats = { 0 };
    struct SearchResult result;
    int success = negamax(&position, 0, 0, PV_NODE, -INFINITE_SCORE, -200, -1, NULL, NULL,
                          &hints, &stats, &result);
    assert(success && result.score == -100 && stats.nodes == 3);
    expect_same_move(result.pv[0], winning);

    update_capture_history(&hints, &position, winning, 290);
    int before[PIECE_COUNT][64][WHITE_KING + 1];
    memcpy(before, hints.capture_history, sizeof(before));
    stats.nodes = 0;
    success = negamax(&position, 0, 0, PV_NODE, -INFINITE_SCORE, -200, -1, NULL, NULL,
                      &hints, &stats, &result);
    assert(success && result.score == -100 && stats.nodes == 1);
    expect_same_move(result.pv[0], winning);
    assert(memcmp(before, hints.capture_history, sizeof(hints.capture_history)) == 0);

    /* In check, a strongly remembered queen capture must not jump ahead
       of the pawn capture that removes the same checking rook. */
    position = position_from_fen("7k/8/8/Q2r4/2PK4/8/8/8", "w", "-");
    struct Move queen = legal_move_named(position, "a5d5");
    update_capture_history(&hints, &position, queen, 290);
    stats.nodes = 0;
    success = negamax(&position, 0, 0, PV_NODE, -INFINITE_SCORE, 600, -1, NULL, NULL,
                      &hints, &stats, &result);
    assert(success && result.score == 1000);
    expect_move(result, "c4d5");
}

static void test_evasion_ordering(void)
{
    struct Position position = position_from_fen("4r2k/8/8/1B6/8/8/8/4K3", "w", "-");
    clear_move_hints(&hints);
    struct Move block = legal_move_named(position, "b5e2");
    hints.quiet_history[WHITE][block.from][block.to] = 127;
    struct Move *moves = malloc(MAX_MOVES * sizeof(struct Move));
    assert(moves != NULL && is_in_check(&position, WHITE));
    int count = generate_moves(&position, moves);
    assert(count == 6);
    assert(generate_ordered_evasions(&position, moves, &hints, NULL, NULL) == count);
    /* The bishop takes the checker or blocks it. All four king steps
       still follow in their original order, even though their scores tie. */
    const char *expected[] = { "b5e8", "b5e2", "e1d1", "e1f1", "e1d2", "e1f2" };
    for (int i = 0; i < count; i++)
        expect_same_move(moves[i], legal_move_named(position, expected[i]));

    /* Kxd2 jumps over Kd1 and Kf1. The swap leaves Kf1 ahead of Kd1. */
    position = position_from_fen("7k/8/8/8/8/8/3p4/4K3", "w", "-");
    count = generate_ordered_evasions(&position, moves, &hints, NULL, NULL);
    const char *king_replies[] = { "e1d2", "e1f1", "e1d1", "e1e2", "e1f2" };
    assert(count == 5);
    for (int i = 0; i < count; i++)
        expect_same_move(moves[i], legal_move_named(position, king_replies[i]));

    /* A rook on d8 guards the pawn. Kxd2 still makes the same swap
       before the legality test removes it from the search list. */
    position = position_from_fen("3r3k/8/8/8/8/8/3p4/4K3", "w", "-");
    count = generate_ordered_evasions(&position, moves, &hints, NULL, NULL);
    assert(count == 4);
    for (int i = 0; i < count; i++)
        expect_same_move(moves[i], legal_move_named(position, king_replies[i + 1]));

    /* En passant can remove a checking pawn. Its empty destination must
       not put it behind a highly rated king escape. */
    position = position_from_fen("7k/8/8/3pP3/4K3/8/8/8", "w", "d6");
    struct Move ep = legal_move_named(position, "e5d6");
    struct Move step = legal_move_named(position, "e4f4");
    hints.quiet_history[WHITE][step.from][step.to] = 127;
    assert(evasion_score(&position, ep, &hints, NULL) > evasion_score(&position, step, &hints, NULL));
    count = generate_ordered_evasions(&position, moves, &hints, NULL, NULL);
    assert(count == 8);
    expect_same_move(moves[1], ep);
    expect_same_move(moves[2], step);
    /* Promoting on d8 blocks the rook's check along the eighth rank.
       With no victim, choosing a queen adds no capture bonus. */
    position = position_from_fen("r6K/3P4/8/8/8/8/8/7k", "w", "-");
    block = legal_move_named(position, "d7d8q");
    step = legal_move_named(position, "h8g7");
    hints.quiet_history[WHITE][step.from][step.to] = 1;
    assert(evasion_score(&position, block, &hints, NULL) < evasion_score(&position, step, &hints, NULL));
    const char *blocks[] = { "h8g7", "d7d8r", "d7d8b", "d7d8n", "d7d8q", "h8h7" };
    count = generate_ordered_evasions(&position, moves, &hints, NULL, NULL);
    assert(count == 6);
    for (int i = 0; i < count; i++)
        expect_same_move(moves[i], legal_move_named(position, blocks[i]));
    free(moves);
}

static void test_evasions_after_saved_block(void)
{
    struct Position position = position_from_fen("4r2k/8/8/8/8/8/3B4/4K3", "w", "-");
    struct Move block = legal_move_named(position, "d2e3");
    struct Move kd1 = legal_move_named(position, "e1d1");
    struct Move kf1 = legal_move_named(position, "e1f1");
    struct Move kf2 = legal_move_named(position, "e1f2");
    clear_move_hints(&hints);
    /* A history entry can come from a different board. Ke2 has two
       points here, even though the checking rook makes e2 unsafe. */
    int e2 = 12;
    hints.quiet_history[WHITE][kd1.from][e2] = 2;
    struct Move *moves = malloc(MAX_MOVES * sizeof(struct Move));
    assert(moves != NULL);
    int count = generate_ordered_evasions(&position, moves, &hints, NULL, &block);
    assert(count == 4);
    expect_same_move(moves[0], block);
    expect_same_move(moves[1], kd1);
    expect_same_move(moves[2], kf1);
    expect_same_move(moves[3], kf2);
    free(moves);

    /* Searching Be3 first lowers Kd1 and Kf2 to -2. On return Kf1
       still has zero and becomes the first of the three king moves. */
    struct SearchStats stats = { 0 };
    struct SearchResult result;
    assert(negamax(&position, 4, 0, PV_NODE, -2000, 2000, -1, &block,
                   NULL, &hints, &stats, &result));
    expect_same_move(result.pv[0], kf1);
    assert(result.score == -200 && stats.nodes == 24);
}

static void test_previous_move_evasions(void)
{
    /* Both checks lead to the same board: Rh1+ arrives on the file;
       Nf3+ uncovers the rook already on h1. Black can play Kg7 or Kg8. */
    struct Position rook = position_from_fen("7k/8/8/8/8/5N2/8/K5R1", "w", "-");
    struct Position knight = position_from_fen("7k/8/8/8/8/8/7N/K6R", "w", "-");
    struct Move rh1 = legal_move_named(rook, "g1h1");
    struct Move nf3 = legal_move_named(knight, "h2f3");
    struct Position checked = rook;
    assert(apply_move(&checked, rh1));
    struct Move kg7 = legal_move_named(checked, "h8g7");
    struct Move kg8 = legal_move_named(checked, "h8g8");
    struct SearchStats stats = { 0 };
    struct SearchResult result;
    clear_move_hints(&hints);

    /* Favor Kg8 in ordinary history for one training search. It beats
       Black's beta of -1000 by 200, increasing the depth-one bonus. */
    hints.quiet_history[BLACK][kg8.from][kg8.to] = 100;
    assert(negamax(&rook, 2, 0, SCOUT_NODE, 1000, 1001, -1, &rh1, NULL, &hints, &stats, &result));
    struct ReplyHistory *after_rook = &hints.continuation[WHITE_ROOK][rh1.to];
    struct ReplyHistory *after_knight = &hints.continuation[WHITE_KNIGHT][nf3.to];
    assert(after_rook->score[BLACK_KING][kg8.to] == 2);
    assert(after_knight->score[BLACK_KING][kg8.to] == 0);

    /* Tie the ordinary entries. Now only the preceding move distinguishes
       the two quiescence nodes, and neither horizon search teaches a reply. */
    hints.quiet_history[BLACK][kg8.from][kg8.to] = 0;
    hints.quiet_history[BLACK][kg7.from][kg7.to] = 0;
    assert(negamax(&rook, 1, 0, PV_NODE, 799, 801, -1, &rh1, NULL, &hints, &stats, &result));
    assert(result.score == 800 && result.pv_length >= 2);
    expect_same_move(result.pv[1], kg8);
    assert(negamax(&knight, 1, 0, PV_NODE, 799, 801, -1, &nf3, NULL, &hints, &stats, &result));
    assert(result.score == 800 && result.pv_length >= 2);
    expect_same_move(result.pv[1], kg7);
    assert(after_rook->score[BLACK_KING][kg8.to] == 2);
    assert(after_knight->score[BLACK_KING][kg7.to] == 0);
    /* Suppose Kg7 was tried before Kg8. The king is in check, so even
       with three earlier moves only the last two rows learn. */
    clear_move_hints(&hints);
    struct ReplyHistory *after_king = &hints.continuation[BLACK_KING][kg8.from];
    hints.replies_at_ply[1] = after_rook;
    hints.replies_at_ply[2] = after_king;
    hints.replies_at_ply[3] = after_knight;
    record_quiet_results(&hints, &checked, 3, 1, 2, kg8, &kg7, 1);
    assert(after_knight->score[BLACK_KING][kg7.to] == -4);
    assert(after_knight->score[BLACK_KING][kg8.to] == 2);
    assert(after_king->score[BLACK_KING][kg7.to] == -4);
    assert(after_king->score[BLACK_KING][kg8.to] == 2);
    assert(after_rook->score[BLACK_KING][kg7.to] == 0);
    assert(after_rook->score[BLACK_KING][kg8.to] == 0);
    clear_move_hints(&hints);
    assert(after_knight->score[BLACK_KING][kg8.to] == 0);
}

static void test_previous_move_quiets(void)
{
    struct Position start;
    set_start_position(&start);
    struct Move e4 = legal_move_named(start, "e2e4");
    struct Move d4 = legal_move_named(start, "d2d4");
    struct Position black = start;
    assert(apply_move(&black, e4));
    struct Move a6 = legal_move_named(black, "a7a6");
    struct Move h6 = legal_move_named(black, "h7h6");

    /* General history favors a6 by three points. Only after e4, two
       reply points give h6 four points instead. No killer or countermove
       is set. Every leaf scores zero, so in a narrow PV window the first
       reply raises alpha and keeps its place in the line. A scout would
       report no continuation. */
    struct Move first[] = { d4, e4 };
    struct Move expected[] = { a6, h6 };
    for (int i = 0; i < 2; i++) {
        clear_move_hints(&hints);
        hints.quiet_history[BLACK][a6.from][a6.to] = 3;
        hints.continuation[WHITE_PAWN][e4.to].score[BLACK_PAWN][h6.to] = 2;
        struct SearchStats stats = { 0 };
        struct SearchResult result;
        assert(negamax(&start, 2, 0, PV_NODE, -1, 1, -1, &first[i], NULL, &hints, &stats, &result));
        assert(result.score == 0 && result.pv_length >= 2);
        expect_same_move(result.pv[0], first[i]);
        expect_same_move(result.pv[1], expected[i]);
    }
}

static void test_two_plies_back(void)
{
    struct Position start;
    set_start_position(&start);
    struct Move e4 = legal_move_named(start, "e2e4");
    struct Move d4 = legal_move_named(start, "d2d4");
    struct Position position = start;
    assert(apply_move(&position, e4));
    struct Move a6 = legal_move_named(position, "a7a6");
    assert(apply_move(&position, a6));
    struct Move a3 = legal_move_named(position, "a2a3");
    struct Move h3 = legal_move_named(position, "h2h3");

    /* Keep Black's reply the same. Its row favors a3 by two points;
       only White's earlier e4 gives h3 three points of its own. As above,
       a narrow PV window shows the first equally good move at each ply. */
    struct Move first[] = { d4, e4 };
    struct Move expected[] = { a3, h3 };
    for (int i = 0; i < 2; i++) {
        clear_move_hints(&hints);
        hints.quiet_history[BLACK][a6.from][a6.to] = 127;
        hints.continuation[BLACK_PAWN][a6.to].score[WHITE_PAWN][a3.to] = 1;
        hints.continuation[WHITE_PAWN][e4.to].score[WHITE_PAWN][h3.to] = 3;
        struct SearchStats stats = { 0 };
        struct SearchResult result;
        assert(negamax(&start, 3, 0, PV_NODE, -1, 1, -1, &first[i], NULL, &hints, &stats, &result));
        assert(result.score == 0 && result.pv_length >= 3);
        expect_same_move(result.pv[0], first[i]);
        expect_same_move(result.pv[1], a6);
        expect_same_move(result.pv[2], expected[i]);
    }

    /* A confirmed quiet improvement teaches both rows. At bonus depth
       four the distinct learning weights survive rounding to whole points. */
    clear_move_hints(&hints);
    struct ReplyHistory *last = &hints.continuation[BLACK_PAWN][a6.to];
    struct ReplyHistory *older = &hints.continuation[WHITE_PAWN][e4.to];
    hints.replies_at_ply[1] = older;
    hints.replies_at_ply[2] = last;
    struct SearchStats stats = { 0 };
    stats.move_stat_at_ply[1] = 15075; /* Require a real move so its reply rows can learn. */
    struct SearchResult result;
    assert(negamax(&position, 3, 2, SCOUT_NODE, -201, -200, a6.to, &h3, NULL, &hints, &stats, &result));
    expect_same_move(result.pv[0], h3);
    /* Black's fail-low adds one point to each row before White records h3. */
    assert(last->score[WHITE_PAWN][h3.to] == 7 && older->score[WHITE_PAWN][h3.to] == 8);
    assert(older->score[WHITE_PAWN][a3.to] == 0); /* Never tried after h3 cut off. */
    record_quiet_results(&hints, &position, 2, 0, 4, h3, &a3, 1);
    assert(last->score[WHITE_PAWN][a3.to] == -11 && older->score[WHITE_PAWN][a3.to] == -12);
}

static void test_older_quiet_replies(void)
{
    struct Position position;
    set_start_position(&position);
    clear_move_hints(&hints);
    struct SearchStats stats = { 0 };
    const char *line[] = { "g1f3", "g8f6", "b1c3", "b8c6", "f3g1", "f6g8" };
    struct ReplyHistory *after[6];
    int previous_to = -1;
    for (int ply = 0; ply < 6; ply++) {
        struct Move move = legal_move_named(position, line[ply]);
        int piece = position.board[move.from];
        after[ply] = &hints.continuation[piece][move.to];
        struct Position child = position;
        assert(apply_move(&child, move));
        assert(enter_search_child(&position, move, &child, ply, NULL, &hints, &stats));
        position = child;
        previous_to = move.to;
    }
    struct Move a3 = legal_move_named(position, "a2a3");
    struct Move h3 = legal_move_named(position, "h2h3");
    int threats[64];
    find_enemy_threats(&position, threats);

    /* The two recent moves favor a3. The third and fifth moves back
       have large entries so an accidental read would change the winner. */
    after[5]->score[WHITE_PAWN][a3.to] = 2;
    after[4]->score[WHITE_PAWN][a3.to] = 1;
    after[3]->score[WHITE_PAWN][a3.to] = 100;
    after[1]->score[WHITE_PAWN][a3.to] = 100;
    after[2]->score[WHITE_PAWN][h3.to] = 3;
    assert(ordinary_quiet_score(&position, a3, &hints, 6, threats) == 640);
    assert(ordinary_quiet_score(&position, h3, &hints, 6, threats) == 384);
    struct Move pair[] = { h3, a3 };
    order_quiet_moves(&position, pair, 2, &hints, 6, 1);
    expect_same_move(pair[0], a3);

    /* Nf3 six plies ago supplies the extra three points for h3. */
    after[0]->score[WHITE_PAWN][h3.to] = 3;
    assert(ordinary_quiet_score(&position, h3, &hints, 6, threats) == 768);
    /* A missing last row costs two points. The older rows still count. */
    hints.replies_at_ply[6] = NULL;
    assert(ordinary_quiet_score(&position, a3, &hints, 6, threats) == -128);
    assert(ordinary_quiet_score(&position, h3, &hints, 6, threats) == 512);
    hints.replies_at_ply[6] = after[5];

    /* With equal material the first quiet move reaches beta. */
    struct SearchResult result;
    assert(negamax(&position, 1, 6, SCOUT_NODE, -1, 0, previous_to, NULL,
                   NULL, &hints, &stats, &result));
    assert(result.score == 0);
    expect_move(result, "h2h3");
}

static void test_quiet_result_learning(void)
{
    struct Position position;
    set_start_position(&position);
    struct Move h3 = legal_move_named(position, "h2h3");
    struct Move a3 = legal_move_named(position, "a2a3");
    /* Each earlier move has a distinct row. Play through the same update
       again with a null move as the most recent move on the path. */
    const int reward[] = { 9, 9, 5, 9, 1, 9 };
    const int penalty[] = { -13, -14, -8, -14, -1, -13 };
    for (int null_move = 0; null_move <= 1; null_move++) {
        struct ReplyHistory rows[6] = { 0 };
        clear_move_hints(&hints);
        for (int i = 0; i < 6; i++)
            hints.replies_at_ply[6 - i] = &rows[i];
        if (null_move)
            hints.replies_at_ply[6] = NULL;
        record_quiet_results(&hints, &position, 6, 0, 5, h3, &a3, 1);
        for (int i = 0; i < 6; i++) {
            int skipped = null_move && i == 0;
            assert(rows[i].score[WHITE_PAWN][h3.to] == (skipped ? 0 : reward[i]));
            assert(rows[i].score[WHITE_PAWN][a3.to] == (skipped ? 0 : penalty[i]));
        }
    }
    clear_move_hints(&hints);
}

static void test_quiet_escape_bonus(void)
{
    /* ...e5 attacks the knight on d4. Nb3 steps into the a4 pawn's
       attack, whereas Nf3 leaves both pawn attacks behind. */
    struct Position position = position_from_fen("7k/8/8/4p3/p2N4/8/8/K7", "w", "-");
    struct Move b3 = legal_move_named(position, "d4b3");
    struct Move f3 = legal_move_named(position, "d4f3");
    struct Move moves[] = { b3, f3 };
    clear_move_hints(&hints);
    /* 112 history points are worth 14336; 113 are worth 14464.
       The escape bonus falls between them and is not a forced priority. */
    hints.quiet_history[WHITE][b3.from][b3.to] = 112;
    order_quiet_moves(&position, moves, 2, &hints, 0, 1);
    expect_same_move(moves[0], f3);
    hints.quiet_history[WHITE][b3.from][b3.to] = 113;
    order_quiet_moves(&position, moves, 2, &hints, 0, 1);
    expect_same_move(moves[0], b3);

    assert(escape_bonus(BLACK_QUEEN, ROOK_THREAT, NO_THREAT) == 51700);
    assert(escape_bonus(BLACK_QUEEN, PAWN_THREAT, ROOK_THREAT) == 14450);
    assert(escape_bonus(WHITE_ROOK, MINOR_THREAT, ROOK_THREAT) == 25600);
    assert(escape_bonus(WHITE_ROOK, MINOR_THREAT, MINOR_THREAT) == 14450);
    assert(escape_bonus(WHITE_ROOK, ROOK_THREAT, NO_THREAT) == 0);
    assert(escape_bonus(WHITE_BISHOP, NO_THREAT, NO_THREAT) == 0);

    /* The white rook on d1 attacks the black queen on d5. On the current
       board the queen blocks its line to d6, so Qd6 gets the full bonus
       even though the rook could capture it there after the move. */
    position = position_from_fen("7k/8/8/3q4/8/8/8/K2R4", "b", "-");
    struct Move d6 = legal_move_named(position, "d5d6");
    int threats[64];
    find_enemy_threats(&position, threats);
    assert(ordinary_quiet_score(&position, d6, NULL, 0, threats) == 51700 - 5 * 128);
}

static void test_killer_ordering(void)
{
    clear_move_hints(&hints);
    struct Position position;
    set_start_position(&position);
    struct Move a = legal_move_named(position, "e2e4");
    struct Move b = legal_move_named(position, "d2d4");
    struct Move c = legal_move_named(position, "g1f3");
    remember_killer(&hints, 5, a);
    remember_killer(&hints, 5, b);
    remember_killer(&hints, 5, b); /* Repeating the newest keeps the older. */
    expect_same_move(hints.killers[5][0], b);
    expect_same_move(hints.killers[5][1], a);
    remember_killer(&hints, 5, a); /* Reusing the older swaps their order. */
    expect_same_move(hints.killers[5][0], a);
    expect_same_move(hints.killers[5][1], b);
    remember_killer(&hints, 5, c);
    expect_same_move(hints.killers[5][0], c);
    expect_same_move(hints.killers[5][1], a);
    remember_killer(&hints, MAX_SEARCH_PLY - 1, b);
    assert(hints.killers[4][0].from == -1);
    expect_same_move(hints.killers[5][0], c);
    clear_move_hints(&hints);
    for (int ply = 0; ply < MAX_SEARCH_PLY; ply++) {
        assert(hints.killers[ply][0].from == -1);
        assert(hints.killers[ply][1].from == -1);
    }

    position = position_from_fen("7k/8/4p3/3r4/8/8/8/K2Q4", "w", "-");
    a = legal_move_named(position, "d1b1");
    b = legal_move_named(position, "a1b2");
    struct Move capture = legal_move_named(position, "d1d5");
    struct Move *moves = malloc(MAX_MOVES * sizeof(struct Move));
    struct Move *original = malloc(MAX_MOVES * sizeof(struct Move));
    assert(moves != NULL && original != NULL);
    int count = generate_moves(&position, moves);
    assert(count > 3);
    order_captures_first(&position, moves, count, NULL);
    for (int i = 0; i < count; i++)
        original[i] = moves[i];
    remember_killer(&hints, 0, b);
    remember_killer(&hints, 0, a);
    order_quiet_replies(&position, moves, count, hints.killers[0], NULL);
    expect_same_move(moves[0], capture);
    expect_same_move(moves[1], a);
    expect_same_move(moves[2], b);
    int next = 3;
    for (int i = 1; i < count; i++) {
        if (!same_move(original[i], a) && !same_move(original[i], b))
            expect_same_move(moves[next++], original[i]);
    }
    assert(next == count);
    c = legal_move_named(position, "a1a2");
    search_move_first(moves, count, &c); /* Completed root PV has first say. */
    expect_same_move(moves[0], c);
    expect_same_move(moves[1], capture);
    expect_same_move(moves[2], a);
    expect_same_move(moves[3], b);

    /* A hint can be illegal here or become a capture. Neither belongs in
       the quiet suffix; the complete list and its stable order survive. */
    struct Move illegal = { 0, 16, EMPTY, -1, -1, -1 }; /* a1a3 */
    hints.killers[0][0] = illegal;
    hints.killers[0][1] = capture;
    for (int i = 0; i < count; i++)
        moves[i] = original[i];
    order_quiet_replies(&position, moves, count, hints.killers[0], NULL);
    for (int i = 0; i < count; i++)
        expect_same_move(moves[i], original[i]);
    order_quiet_replies(&position, moves, 0, hints.killers[0], NULL);

    /* A remembered castle goes first when castling is legal here. */
    position = position_from_fen("7k/8/8/8/8/8/8/R3K3", "w", "-");
    position.castling[WHITE_QUEENSIDE] = 1;
    a = legal_move_named(position, "e1c1");
    hints.killers[0][0] = a;
    hints.killers[0][1] = illegal;
    count = generate_moves(&position, moves);
    order_captures_first(&position, moves, count, NULL);
    order_quiet_replies(&position, moves, count, hints.killers[0], NULL);
    expect_same_move(moves[0], a);
    assert(is_quiet_move(&position, a));

    /* On this board e1c1 moves a rook. Remembering a castle with the
       same UCI spelling must leave the quiet moves in their usual order. */
    position = position_from_fen("7k/8/8/8/8/8/8/4R1K1", "w", "-");
    struct Move rook_slide = legal_move_named(position, "e1c1");
    count = generate_moves(&position, moves);
    order_captures_first(&position, moves, count, NULL);
    assert(move_index(moves, count, &rook_slide) > 0);
    for (int i = 0; i < count; i++)
        original[i] = moves[i];
    const struct Move no_killers[2] = { empty_move, empty_move };
    order_quiet_replies(&position, moves, count, no_killers, &a);
    for (int i = 0; i < count; i++)
        expect_same_move(moves[i], original[i]);
    free(original);
    free(moves);
}

static void test_killer_search(void)
{
    struct Position position;
    set_start_position(&position);
    struct Move preferred = legal_move_named(position, "e2e4");
    clear_move_hints(&hints);
    struct SearchStats stats = { 0 };
    struct SearchResult result;
    int success = negamax(&position, 1, 5, SCOUT_NODE, -1, 0, -1, &preferred, NULL, &hints, &stats, &result);
    assert(success && stats.nodes == 1);
    expect_same_move(hints.killers[5][0], preferred);
    assert(hints.killers[4][0].from == -1 && hints.killers[6][0].from == -1);
    stats.nodes = 0;
    success = negamax(&position, 1, 5, SCOUT_NODE, -1, 0, -1, NULL, NULL, &hints, &stats, &result);
    assert(success && stats.nodes == 1);
    expect_move(result, "e2e4"); /* Reused without an explicit preference. */

    char *boards[] = { "7k/8/4p3/3r4/8/8/8/K2Q4", "7k/8/8/3pP3/8/8/8/K7",
                       "7k/4P3/8/8/8/8/8/7K" };
    char *names[] = { "d1d5", "e5d6", "e7e8q" };
    for (int i = 0; i < 3; i++) {
        position = position_from_fen(boards[i], "w", i == 1 ? "d6" : "-");
        preferred = legal_move_named(position, names[i]);
        assert(!is_quiet_move(&position, preferred));
        clear_move_hints(&hints);
        stats.nodes = 0;
        success = negamax(&position, 1, 0, PV_NODE, -INFINITE_SCORE, -5000,
                          -1, &preferred, NULL, &hints, &stats, &result);
        assert(success && result.score >= -5000);
        expect_move(result, names[i]);
        assert(hints.killers[0][0].from == -1 && hints.killers[0][1].from == -1);
        assert(hints.quiet_history[WHITE][preferred.from][preferred.to] == 0);
    }

    /* Quiescence neither uses nor records killers. Two quiet evasions
       tie; the saved h8g8 must not displace the generated first h8g7. */
    position = position_from_fen("7k/8/8/8/8/8/8/K6R", "b", "-");
    clear_move_hints(&hints);
    preferred = legal_move_named(position, "h8g8");
    remember_killer(&hints, 0, preferred);
    stats.nodes = 0;
    success = negamax(&position, 0, 0, PV_NODE, -600, -500, -1, NULL, NULL, &hints, &stats, &result);
    assert(success && result.score == -500);
    expect_move(result, "h8g7");
    expect_same_move(hints.killers[0][0], preferred);
    assert(hints.killers[0][1].from == -1);
    /* Now quiet history breaks the tie, at normal depth and at the horizon.
       Even a conflicting killer must not reverse this order in check. */
    remember_killer(&hints, 0, legal_move_named(position, "h8g7"));
    hints.quiet_history[BLACK][preferred.from][preferred.to] = 100;
    success = negamax(&position, 0, 0, PV_NODE, -600, -500, -1, NULL, NULL, &hints, &stats, &result);
    assert(success && result.score == -500);
    expect_move(result, "h8g8");
    assert(hints.quiet_history[BLACK][63][62] == 100); /* h8g8 */
    assert(hints.quiet_history[BLACK][63][54] == 0);   /* h8g7 */
    success = negamax(&position, 1, 0, PV_NODE, -600, -500, -1, NULL, NULL, &hints, &stats, &result);
    assert(success && result.score == -500);
    expect_move(result, "h8g8");

    /* A quiet move that raises alpha also becomes a killer in a full window. */
    set_start_position(&position);
    clear_move_hints(&hints);
    stats.nodes = 0;
    success = negamax(&position, 1, 0, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                      -1, NULL, NULL, &hints, &stats, &result);
    assert(success && stats.nodes == 20);
    expect_same_move(hints.killers[0][0], result.pv[0]);
    assert(hints.quiet_history[WHITE][result.pv[0].from][result.pv[0].to] == 0);

    /* Failure before a child result cannot invent a quiet cutoff. */
    clear_move_hints(&hints);
    set_start_position(&position);
    stats.nodes = ULLONG_MAX;
    success = negamax(&position, 1, 0, SCOUT_NODE, -1, 0, -1, NULL, NULL, &hints, &stats, &result);
    assert(!success && hints.killers[0][0].from == -1);
    assert(hints.quiet_history[WHITE][1][16] == 0); /* b1a3 */
    /* At the hard cap there is no killer row for the current ply. */
    stats.nodes = 0;
    success = negamax(&position, 1, MAX_SEARCH_PLY, SCOUT_NODE, -1, 0,
                      -1, NULL, NULL, &hints, &stats, &result);
    assert(success && stats.nodes == 0 && result.pv_length == 0);
}

static void test_killer_lifetime(void)
{
    struct Position e4;
    set_start_position(&e4);
    assert(play_uci_move(&e4, "e2e4"));
    struct Position branch = e4;
    assert(play_uci_move(&branch, "e7e5"));
    assert(play_uci_move(&branch, "a2a3"));
    struct Move g6 = legal_move_named(branch, "g7g6");
    struct Move h6 = legal_move_named(branch, "h7h6");
    struct SearchStats stats = { 0 };
    struct SearchResult result;
    clear_move_hints(&hints);

    /* Black learns two quiet moves at ply three under 1.e4. */
    assert(negamax(&branch, 1, 3, SCOUT_NODE, -1, 0, -1, &g6, NULL, &hints, &stats, &result));
    assert(negamax(&branch, 1, 3, SCOUT_NODE, -1, 0, -1, &h6, NULL, &hints, &stats, &result));
    expect_same_move(hints.killers[3][0], h6);
    expect_same_move(hints.killers[3][1], g6);

    branch = e4;
    assert(play_uci_move(&branch, "c7c5"));
    struct Move a3 = legal_move_named(branch, "a2a3");
    assert(negamax(&branch, 1, 2, SCOUT_NODE, -1, 0, -1, &a3, NULL, &hints, &stats, &result));
    assert(play_uci_move(&branch, "a2a3"));
    assert(negamax(&branch, 1, 3, SCOUT_NODE, -1, 0, -1, NULL, NULL, &hints, &stats, &result));
    expect_move(result, "h7h6");

    /* Switch to 1.d4. A horizon visit leaves both moves available. A
       main-search visit clears them even if the table answers at once. */
    struct Position d4;
    set_start_position(&d4);
    assert(play_uci_move(&d4, "d2d4"));
    clear_search_table(&table);
    stats.table = &table;
    seed_table_entry(&d4, 0, 0, 1, 1, BOUND_EXACT, 0, NULL);
    remember_killer(&hints, 1, g6);
    stats.nodes = 0;
    assert(negamax(&d4, 0, 1, SCOUT_NODE, -1, 0, -1, NULL, NULL, &hints, &stats, &result));
    expect_same_move(hints.killers[3][0], h6);
    expect_same_move(hints.killers[3][1], g6);
    assert(negamax(&d4, 1, 1, SCOUT_NODE, -1, 0, -1, NULL, NULL, &hints, &stats, &result));
    assert(stats.nodes == 0);
    expect_same_move(hints.killers[1][0], g6);
    expect_same_move(hints.killers[2][0], a3);
    expect_same_move(hints.killers[3][0], empty_move);
    expect_same_move(hints.killers[3][1], empty_move);
}

static void test_countermoves(void)
{
    struct Position position;
    set_start_position(&position);
    assert(play_uci_move(&position, "e2e4"));
    int e4 = 28;
    struct Move reply = legal_move_named(position, "h7h5");
    struct Move alternative = legal_move_named(position, "a7a6");
    clear_move_hints(&hints);
    struct SearchStats stats = { 0 };
    struct SearchResult result;

    /* Force a quiet cutoff after e2e4, then look for the same reply at
       a different ply where the killer slots are empty. */
    assert(negamax(&position, 1, 1, PV_NODE, -INFINITE_SCORE, -5000,
                   e4, &reply, NULL, &hints, &stats, &result));
    expect_same_move(hints.countermove[WHITE_PAWN][e4], reply);
    assert(hints.countermove[BLACK_PAWN][e4].from == -1);
    assert(hints.countermove[WHITE_KNIGHT][e4].from == -1);
    assert(hints.countermove[WHITE_PAWN][e4 + 1].from == -1);
    hints.quiet_history[BLACK][alternative.from][alternative.to] = 127;
    assert(negamax(&position, 1, 3, PV_NODE, -INFINITE_SCORE, -5000,
                   e4, NULL, NULL, &hints, &stats, &result));
    expect_move(result, "h7h5");

    /* A killer takes priority and replaces the old reply on cutoff. */
    remember_killer(&hints, 3, alternative);
    assert(negamax(&position, 1, 3, PV_NODE, -INFINITE_SCORE, -5000,
                   e4, NULL, NULL, &hints, &stats, &result));
    expect_move(result, "a7a6");
    expect_same_move(hints.countermove[WHITE_PAWN][e4], alternative);
    clear_move_hints(&hints);
    assert(hints.countermove[WHITE_PAWN][e4].from == -1);
}

static void test_history_from_evaluation(void)
{
    signed char entry = 0;
    learn_from_evaluation(&entry, 79, -182);
    assert(entry == 25); /* First e4 visit at depth two in both engines. */
    learn_from_evaluation(&entry, 0, 300);
    assert(entry == -13); /* Capped penalty, including decay of the old 25. */
    entry = 0;
    learn_from_evaluation(&entry, 0, -300);
    assert(entry == 31);

    /* Give only the preferred move a visit. The parent and child have
       saved evaluations of 79 and -182, independent of material. */
    struct {
        char *board, *ep, *move;
        int depth, expected;
    } cases[] = {
        { "7k/8/8/8/8/8/P7/K7", "-", "a2a3", 2, 25 },
        { "7k/8/8/8/8/8/P7/K7", "-", "a2a3", 1, 0 }, /* Horizon only. */
        { "7k/8/8/8/8/1p6/P7/K7", "-", "a2b3", 2, 0 },
        { "7k/8/8/3pP3/8/8/8/K7", "d6", "e5d6", 2, 0 },
        { "7k/8/8/8/8/8/8/K6r", "-", "a1a2", 2, 0 }, /* Escape check. */
        { "7k/8/8/8/8/8/R7/K7", "-", "a2h2", 2, 0 }, /* Give check. */
        { "7k/P7/8/8/8/8/8/K7", "-", "a7a8n", 2, 25 },
        { "7k/8/8/8/8/8/8/R3K3", "-", "e1c1", 2, 25 }
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        struct Position parent = position_from_fen(cases[i].board, "w", cases[i].ep);
        if (strcmp(cases[i].move, "e1c1") == 0)
            parent.castling[WHITE_QUEENSIDE] = 1;
        struct Move move = legal_move_named(parent, cases[i].move);
        struct Position child = parent;
        assert(apply_move(&child, move));
        clear_move_hints(&hints);
        clear_search_table(&table);
        seed_table_entry(&parent, 79, 0, EVAL_ONLY_DEPTH, 0, BOUND_NONE, 0, NULL);
        seed_table_entry(&child, -182, 0, EVAL_ONLY_DEPTH, 0, BOUND_NONE, 0, NULL);
        struct SearchStats stats = { 0 };
        stats.table = &table;
        stats.nodes = ULLONG_MAX - 1;
        struct SearchResult result;
        assert(!negamax(&parent, cases[i].depth, 0, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                        -1, &move, NULL, &hints, &stats, &result));
        assert(hints.quiet_history[WHITE][move.from][history_destination(move)] == cases[i].expected);
    }
}

static void test_fail_low_history(void)
{
    struct SearchStats stats = { 0 };
    stats.static_eval_at_ply[0] = 89;
    stats.static_eval_at_ply[1] = -182;
    stats.move_stat_at_ply[0] = -2907;
    assert(fail_low_weight(&stats, 1, 1, PV_NODE, -364) == 298); /* Opening node 58. */

    /* Zero evaluations put the two score margins at -83 and -108. */
    stats.static_eval_at_ply[0] = stats.static_eval_at_ply[1] = 0;
    stats.move_stat_at_ply[0] = 0;
    stats.move_number_at_ply[0] = 8;
    assert(fail_low_weight(&stats, 1, 5, SCOUT_NODE, -82) == 0);
    assert(fail_low_weight(&stats, 1, 5, SCOUT_NODE, -83) == 119);
    assert(fail_low_weight(&stats, 1, 5, SCOUT_NODE, -107) == 119);
    assert(fail_low_weight(&stats, 1, 5, SCOUT_NODE, -108) == 234);
    stats.in_check_at_ply[1] = 1;
    assert(fail_low_weight(&stats, 1, 5, SCOUT_NODE, -108) == 119);
    stats.in_check_at_ply[0] = 1;
    stats.move_number_at_ply[0] = 9;
    stats.move_stat_at_ply[0] = -34013; /* 301 becomes 300. */
    assert(fail_low_weight(&stats, 1, 6, CUT_NODE, -108) == 117 + 39 + 168 + 300);
    stats.move_stat_at_ply[0] = 34013;
    assert(fail_low_weight(&stats, 1, 5, CUT_NODE, -108) == 0);

    /* Black is a pawn down and every reply falls below alpha. Seed the
       path as if White had just played a2a3, optionally escaping check. */
    struct Position child = position_from_fen("7k/8/8/8/8/P7/8/K7", "b", "-");
    int a2 = 8, a3 = 16, ply = 4;
    for (int trial = 0; trial < 4; trial++) {
        clear_move_hints(&hints);
        struct SearchStats visit = { 0 };
        visit.in_check_at_ply[ply - 1] = trial == 1;
        visit.static_eval_at_ply[ply - 1] = 100;
        visit.move_stat_at_ply[ply - 1] = -33900;
        visit.move_number_at_ply[ply - 1] = 9;
        signed char *entry = &hints.quiet_history[WHITE][a2][a3];
        if (trial != 2) /* A previous capture leaves the slot empty. */
            hints.noncapture_history[ply - 1] = entry;
        int previous_to = trial == 3 ? NULL_MOVE_TO : a3;
        struct ReplyHistory rows[3] = { 0 };
        for (int back = 0; back < 3; back++)
            hints.replies_at_ply[ply - 1 - back] = &rows[back];
        struct SearchResult result;
        assert(negamax(&child, 2, ply, PV_NODE, 0, 1, previous_to, NULL,
                       NULL, &hints, &visit, &result));
        assert(result.score == -100);
        assert(*entry == (trial < 2 ? 9 : 0));
        assert(rows[0].score[WHITE_PAWN][a3] == (trial < 2 ? 8 : 0));
        assert(rows[1].score[WHITE_PAWN][a3] == (trial < 2 ? 8 : 0));
        assert(rows[2].score[WHITE_PAWN][a3] == (trial == 0 ? 5 : 0));
    }
}

static void test_refuted_previous_move(void)
{
    /* Force ...Kg7 first. White can raise alpha after each king move.
       Start the reply entries at 20 so even a depth-one penalty is visible. */
    struct {
        char *board;
        int table_hit, kg7_killer_slot;
        int kg7_score, kh7_score;
    } cases[] = {
        { "7k/8/8/8/8/8/8/K7", 0, 0, 19, 20 }, /* Miss selects the first move. */
        { "7k/8/8/8/8/8/8/K7", 1, 0, 20, 15 }, /* Eval-only hit selects the second. */
        { "7k/8/8/8/8/8/8/K7", 1, 1, 19, 15 }, /* Kg7 is the newest killer. */
        { "7k/8/8/8/8/8/8/K7", 1, 2, 20, 15 }, /* Kg7 is the older killer. */
        { "7k/6P1/8/8/8/8/8/K7", 0, 0, 20, 20 }, /* ...Kxg7 took a pawn. */
        { "7k/8/8/8/8/8/p7/K7", 0, 0, 19, 20 }  /* White's reply is Kxa2. */
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        struct Position parent = position_from_fen(cases[i].board, "b", "-");
        struct Move kg7 = legal_move_named(parent, "h8g7");
        clear_move_hints(&hints);
        struct ReplyHistory *row = &hints.continuation[WHITE_KING][0]; /* After Ka1. */
        hints.replies_at_ply[1] = row;
        for (int to = 0; to < 64; to++)
            row->score[BLACK_KING][to] = 20;
        if (cases[i].kg7_killer_slot > 0)
            remember_killer(&hints, 1, kg7);
        if (cases[i].kg7_killer_slot == 2)
            remember_killer(&hints, 1, legal_move_named(parent, "h8h7"));
        clear_search_table(&table);
        if (cases[i].table_hit)
            seed_table_entry(&parent, 0, 0, EVAL_ONLY_DEPTH, 0, BOUND_NONE, 0, NULL);
        struct SearchStats stats = { 0 };
        stats.table = &table;
        struct SearchResult result;
        assert(negamax(&parent, 3, 1, PV_NODE, 10, 11, 0, &kg7, NULL, &hints, &stats, &result));
        assert(result.score == 0);
        assert(row->score[BLACK_KING][54] == cases[i].kg7_score);
        assert(row->score[BLACK_KING][55] == cases[i].kh7_score);
        assert(row->score[BLACK_KING][62] == 20); /* ...Kg8 was never selected for a penalty. */
    }

    /* White also finds a reply inside a wide window. The improvement
       shortens depth two to one, so the old entry loses one point. */
    struct Position child = position_from_fen("8/7k/8/8/8/8/P7/K7", "w", "-");
    clear_move_hints(&hints);
    struct ReplyHistory *row = &hints.continuation[WHITE_KING][0];
    row->score[BLACK_KING][55] = 20; /* ...Kh7 after Ka1. */
    hints.replies_at_ply[1] = row;
    hints.penalize_if_refuted[1] = 1;
    hints.noncapture_history[1] = &hints.quiet_history[BLACK][63][55];
    struct SearchStats stats = { 0 };
    stats.static_eval_at_ply[1] = -100;
    struct SearchResult result;
    assert(negamax(&child, 2, 2, PV_NODE, -200, 200, 55, NULL, NULL, &hints, &stats, &result));
    assert(result.score == 100 && row->score[BLACK_KING][55] == 19);
    assert(hints.quiet_history[BLACK][63][55] == 0);
}

static void test_quiet_history(void)
{
    clear_move_hints(&hints);
    struct Position position;
    set_start_position(&position);
    struct Move pawn = legal_move_named(position, "e2e4");
    signed char *entry = &hints.quiet_history[WHITE][12][28];
    update_quiet_history(entry, 63);
    assert(*entry == 0);
    update_quiet_history(entry, 302);
    assert(*entry == 4);
    update_quiet_history(entry, 302);
    assert(*entry == 8);
    assert(hints.quiet_history[BLACK][12][28] == 0);
    /* The two completed searches between nodes 36 and 57 both keep e4. */
    *entry = 25;
    record_quiet_results(&hints, &position, 0, 0, 2, pawn, NULL, 0);
    assert(*entry == 28);
    record_quiet_results(&hints, &position, 0, 0, 1, pawn, NULL, 0);
    assert(*entry == 27);
    /* Clearing a new go resets every entry, including both colors. */
    hints.quiet_history[BLACK][63][0] = 17;
    clear_move_hints(&hints);
    for (int color = 0; color < 2; color++) {
        for (int from = 0; from < 64; from++) {
            for (int to = 0; to < 64; to++)
                assert(hints.quiet_history[color][from][to] == 0);
        }
    }

    /* A cutoff at ply three helps at ply five, which has no killer yet. */
    struct SearchStats stats = { 0 };
    struct SearchResult result;
    int success = negamax(&position, 1, 3, PV_NODE, -201, -200, -1, &pawn, NULL, &hints, &stats, &result);
    assert(success && hints.quiet_history[WHITE][12][28] == 4);
    assert(hints.killers[5][0].from == -1);
    stats.nodes = 0;
    success = negamax(&position, 1, 5, PV_NODE, -201, -200, -1, NULL, NULL, &hints, &stats, &result);
    assert(success && stats.nodes == 1 && hints.quiet_history[WHITE][12][28] == 8);
    expect_move(result, "e2e4");

    /* Black's own table is used when Black moves. */
    position.side_to_move = BLACK;
    pawn = legal_move_named(position, "e7e5");
    hints.quiet_history[BLACK][pawn.from][pawn.to] = 4;
    assert(hints.quiet_history[WHITE][52][36] == 0);
    stats.nodes = 0;
    success = negamax(&position, 1, 0, SCOUT_NODE, -1, 0, -1, NULL, NULL, &hints, &stats, &result);
    assert(success && stats.nodes == 1 && hints.quiet_history[BLACK][52][36] == 3);
    expect_move(result, "e7e5");

    /* History scores affect only the quiet suffix, with stable ties.
       Even maximum credit for an absent move cannot add it to the list. */
    position = position_from_fen("7k/8/4p3/3n4/8/8/8/K2Q4", "w", "-");
    struct Move capture = legal_move_named(position, "d1d5");
    struct Move best_quiet = legal_move_named(position, "d1b1");
    struct Move tie_a = legal_move_named(position, "a1b1");
    struct Move tie_b = legal_move_named(position, "a1a2");
    clear_move_hints(&hints);
    hints.quiet_history[WHITE][best_quiet.from][best_quiet.to] = 127;
    hints.quiet_history[WHITE][tie_b.from][tie_b.to] = 4;
    hints.quiet_history[WHITE][tie_a.from][tie_a.to] = 4;
    hints.quiet_history[WHITE][0][16] = 127; /* Illegal a1a3. */
    struct Move *moves = malloc(MAX_MOVES * sizeof(struct Move));
    assert(moves != NULL);
    int count = generate_moves(&position, moves);
    assert(count > 4);
    order_captures_first(&position, moves, count, NULL);
    order_quiet_moves(&position, moves, count, &hints, 0, 1);
    expect_same_move(moves[0], capture);
    expect_same_move(moves[1], best_quiet);
    expect_same_move(moves[2], tie_a);
    expect_same_move(moves[3], tie_b);
    /* Unscored queen moves precede the remaining king move. */
    const char *remaining[] = {
        "d1c1", "d1e1", "d1f1", "d1g1", "d1h1", "d1c2", "d1d2", "d1e2",
        "d1b3", "d1d3", "d1f3", "d1a4", "d1d4", "d1g4", "d1h5", "a1b2"
    };
    assert(count == 4 + (int)(sizeof remaining / sizeof remaining[0]));
    for (int i = 4; i < count; i++)
        expect_same_move(moves[i], legal_move_named(position, remaining[i - 4]));
    remember_killer(&hints, 0, tie_b);
    order_quiet_replies(&position, moves, count, hints.killers[0], NULL);
    expect_same_move(moves[0], capture);
    expect_same_move(moves[1], tie_b);
    expect_same_move(moves[2], best_quiet);
    search_move_first(moves, count, &tie_a);
    expect_same_move(moves[0], tie_a);
    expect_same_move(moves[1], capture);
    expect_same_move(moves[2], tie_b);
    expect_same_move(moves[3], best_quiet);
    order_quiet_moves(&position, moves, 0, &hints, 0, 1);
    free(moves);

    /* Castling uses the king's and rook's starting squares in move history. */
    position = position_from_fen("7k/8/8/8/8/8/8/R3K3", "w", "-");
    position.castling[WHITE_QUEENSIDE] = 1;
    position.halfmove_clock = 99;
    struct Move castle = legal_move_named(position, "e1c1");
    clear_move_hints(&hints);
    stats.nodes = 0;
    success = negamax(&position, 1, 0, SCOUT_NODE, -201, -200, -1, &castle, NULL, &hints, &stats, &result);
    assert(success && stats.nodes == 1 && hints.quiet_history[WHITE][4][0] == 4);
    check_pv(position, result, 0);
}

static void expect_empty_quiet_history(const struct MoveHints *hints)
{
    for (int color = 0; color < 2; color++) {
        for (int from = 0; from < 64; from++) {
            for (int to = 0; to < 64; to++)
                assert(hints->quiet_history[color][from][to] == 0);
        }
    }
}

static void test_history_penalties(void)
{
    clear_move_hints(&hints);
    struct Position position;
    set_start_position(&position);
    struct Move pawn = legal_move_named(position, "e2e4");
    /* At depth two, a failed quiet costs 634 units. A positive old
       score loses more than a negative old score gains in magnitude. */
    signed char entry = 50;
    update_quiet_history(&entry, -634);
    assert(entry == 35);
    entry = -50;
    update_quiet_history(&entry, -634);
    assert(entry == -55);

    /* Negative scores sort after untried zero-score moves, with stable ties. */
    clear_move_hints(&hints);
    struct Move a = legal_move_named(position, "b1a3");
    struct Move b = legal_move_named(position, "b1c3");
    hints.quiet_history[WHITE][a.from][a.to] = -4;
    hints.quiet_history[WHITE][b.from][b.to] = -4;
    hints.quiet_history[WHITE][pawn.from][pawn.to] = 1;
    struct Move *moves = malloc(MAX_MOVES * sizeof(struct Move));
    assert(moves != NULL);
    int count = generate_moves(&position, moves);
    assert(count == 20);
    order_captures_first(&position, moves, count, NULL);
    order_quiet_moves(&position, moves, count, &hints, 0, 1);
    expect_same_move(moves[0], pawn);
    expect_same_move(moves[1], legal_move_named(position, "a2a3"));
    expect_same_move(moves[count - 2], a);
    expect_same_move(moves[count - 1], b);
    free(moves);
    clear_move_hints(&hints);
    expect_empty_quiet_history(&hints);

    /* Force Qxd5 first with a root hint. It fails, then two killer king moves fail. Qb1 cuts off.
       Only those two quiet alternatives lose credit; later moves and
       the earlier capture keep zero, as does the other color's table. */
    position = position_from_fen("7k/8/4p3/3r4/8/8/8/K2Q4", "w", "-");
    struct Move preferred = legal_move_named(position, "d1d5");
    struct Move kb1 = legal_move_named(position, "a1b1");
    struct Move ka2 = legal_move_named(position, "a1a2");
    remember_killer(&hints, 0, ka2);
    remember_killer(&hints, 0, kb1);
    struct SearchStats stats = { 0 };
    struct SearchResult result;
    int success = negamax(&position, 1, 0, PV_NODE, -INFINITE_SCORE, 200,
                          -1, &preferred, NULL, &hints, &stats, &result);
    assert(success && result.score == 300 && stats.nodes == 22);
    expect_move(result, "d1b1");
    for (int color = 0; color < 2; color++) {
        for (int from = 0; from < 64; from++) {
            for (int to = 0; to < 64; to++) {
                int expected = 0;
                if (color == WHITE && from == 0 && (to == 1 || to == 8))
                    expected = -2;
                assert(hints.quiet_history[color][from][to] == expected);
            }
        }
    }

    /* A quiet improvement inside the window also trains failed alternatives. */
    clear_move_hints(&hints);
    stats.nodes = 0;
    success = negamax(&position, 1, 0, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                      -1, &preferred, NULL, &hints, &stats, &result);
    assert(success && result.score == 300);
    expect_move(result, "d1b1");
    assert(hints.quiet_history[WHITE][3][2] == -2); /* Qc1 tied the best. */

    /* Start alpha just below beta so the earlier moves cannot raise it
       and shorten the search. At depth two the alternatives lose nine points each.
       Black may learn its own replies, but cannot change White's entries. */
    clear_move_hints(&hints);
    stats.nodes = 0;
    remember_killer(&hints, 0, ka2);
    remember_killer(&hints, 0, kb1);
    success = negamax(&position, 2, 0, PV_NODE, 199, 200,
                      -1, &preferred, NULL, &hints, &stats, &result);
    assert(success && result.score == 300);
    expect_move(result, "d1b1");
    assert(hints.quiet_history[WHITE][0][1] == -9);
    assert(hints.quiet_history[WHITE][0][8] == -9);
    assert(hints.quiet_history[WHITE][0][9] == 0);
    assert(hints.quiet_history[WHITE][3][1] == 4);
    assert(hints.quiet_history[WHITE][3][2] == 0); /* Unsearched Qc1. */

    /* Exhaust the move budget around the improving quiet move.
       An unfinished root search establishes no cutoff or penalty. */
    struct PositionHistory history;
    history.count = 0;
    remember_position(&history, &position);
    prepare_repetition_history(&history);
    for (int allowed = 9; allowed <= 10; allowed++) {
        clear_move_hints(&hints);
        remember_killer(&hints, 0, ka2);
        remember_killer(&hints, 0, kb1);
        stats.nodes = ULLONG_MAX - allowed;
        success = negamax(&position, 1, 0, PV_NODE, -INFINITE_SCORE, 301,
                          -1, &preferred, &history, &hints, &stats, &result);
        assert(!success && history.count == 1);
        expect_empty_quiet_history(&hints);
    }

    /* A capture cutoff does not trigger this quiet-history policy, even
       when a quiet alternative was deliberately searched before it. */
    position = position_from_fen("7k/8/8/8/8/2n5/8/KN6", "w", "-");
    struct Move quiet = legal_move_named(position, "a1b2");
    clear_move_hints(&hints);
    stats.nodes = 0;
    success = negamax(&position, 1, 0, PV_NODE, -INFINITE_SCORE, 100,
                      -1, &quiet, NULL, &hints, &stats, &result);
    assert(success && result.score == 300);
    expect_move(result, "b1c3");
    expect_empty_quiet_history(&hints);
}

int main(void)
{
    init_position_keys();
    struct SearchStats stats = { 0 };
    struct Position position;
    struct SearchResult result;

    /* A quiet horizon plays no moves. */
    set_start_position(&position);
    result = search_at_horizon(position, 0, -INFINITE_SCORE, INFINITE_SCORE, 0, &stats);
    assert(stats.nodes == 0 && result.pv_length == 0);

    /* Qxd5 fails the exchange test. A lower beta also permits a stand-pat cutoff. */
    position = position_from_fen("7k/8/4p3/3r4/8/8/8/K2Q4", "w", "-");
    result = search_at_horizon(position, 0, -INFINITE_SCORE, INFINITE_SCORE, 300, &stats);
    assert(stats.nodes == 0 && result.pv_length == 0);
    result = search_at_horizon(position, 0, 0, 200, 300, &stats);
    assert(stats.nodes == 0 && result.pv_length == 0);

    /* After Qxd5, Black must see exd5 instead of accepting the lost rook. */
    position = position_from_fen("7k/8/4p3/3Q4/8/8/8/K7", "b", "-");
    result = search_at_horizon(position, 0, -INFINITE_SCORE, INFINITE_SCORE, 100, &stats);
    expect_move(result, "e6d5");
    assert(stats.nodes == 1);

    position = position_from_fen("7k/8/8/3pP3/8/8/8/K7", "w", "d6");
    result = search_at_horizon(position, 0, -INFINITE_SCORE, INFINITE_SCORE, 100, &stats);
    expect_move(result, "e5d6");
    assert(stats.nodes == 1);

    /* A non-capturing promotion belongs in quiescence, for either color. */
    position = position_from_fen("7k/4P3/8/8/8/8/8/7K", "w", "-");
    result = search_at_horizon(position, 0, -INFINITE_SCORE, INFINITE_SCORE, 900, &stats);
    expect_move(result, "e7e8q");
    position = position_from_fen("7k/8/8/8/8/8/4p3/7K", "b", "-");
    result = search_at_horizon(position, 0, -INFINITE_SCORE, INFINITE_SCORE, 900, &stats);
    expect_move(result, "e2e1q");

    /* c8=Q stalemates Black, but Black's unchecked horizon visit
       stands pat with a queen less. */
    position = position_from_fen("8/k1P5/2K5/8/8/8/8/8", "w", "-");
    result = search_at_horizon(position, 0, -INFINITE_SCORE, INFINITE_SCORE, 900, &stats);
    expect_move(result, "c7c8q");

    /* Only Kg8 evades check. Even a favorable stand-pat cutoff is forbidden. */
    position = position_from_fen("7k/2p5/5K2/8/8/8/8/7R", "b", "-");
    result = search_at_horizon(position, 0, -600, -500, -400, &stats);
    expect_move(result, "h8g8");
    assert(stats.nodes == 1);

    /* One ply short of the limit, Black can still play the only escape. */
    result = search_at_horizon(position, MAX_SEARCH_PLY - 1,
                               -INFINITE_SCORE, INFINITE_SCORE, -400, &stats);
    expect_move(result, "h8g8");
    assert(stats.nodes == 1);
    result = search_at_horizon(position, MAX_SEARCH_PLY,
                               -INFINITE_SCORE, INFINITE_SCORE, 0, &stats);
    assert(stats.nodes == 0 && result.pv_length == 0);

    /* An unchecked horizon keeps its evaluation even with no legal move. */
    position = position_from_fen("k7/8/1QK5/8/8/8/8/8", "b", "-");
    result = search_at_horizon(position, 0, -2000, -1000, -900, &stats);
    assert(stats.nodes == 0 && result.pv_length == 0);
    result = search_at_horizon(position, MAX_SEARCH_PLY, -2000, -1000, -900, &stats);
    assert(stats.nodes == 0 && result.pv_length == 0);
    position.halfmove_clock = 100;
    result = search_at_horizon(position, 1, -2000, -1000, 0, &stats);
    assert(stats.nodes == 0 && result.pv_length == 0);

    /* The last searchable board can establish mate. At the limit the
       same checked board returns immediately, without examining escapes. */
    position = position_from_fen("k7/1Q6/2K5/8/8/8/8/8", "b", "-");
    result = search_at_horizon(position, MAX_SEARCH_PLY - 1, -INFINITE_SCORE, INFINITE_SCORE,
                               -MATE_SCORE + MAX_SEARCH_PLY - 1, &stats);
    assert(stats.nodes == 0 && result.pv_length == 0);
    result = search_at_horizon(position, MAX_SEARCH_PLY, -INFINITE_SCORE, INFINITE_SCORE, 0, &stats);
    assert(stats.nodes == 0 && result.pv_length == 0);

    /* Qxg7 mates during quiescence, beyond the normal maximum depth. */
    position = position_from_fen("7k/6r1/5KQ1/8/8/8/8/8", "w", "-");
    result = search_at_horizon(position, 4, -INFINITE_SCORE, INFINITE_SCORE,
                               MATE_SCORE - 5, &stats);
    expect_move(result, "g6g7");

    /* Ordinary search builds a full line. Near the recursion limit only
       the remaining plies fit, and reusing the result must discard old moves. */
    set_start_position(&position);
    stats.nodes = 0;
    stats.deepest_pv_ply = 0;
    int success = negamax(&position, 4, 0, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE, -1, NULL, NULL, NULL, &stats, &result);
    assert(success && result.pv_length == 4 && stats.nodes == 153);
    check_pv(position, result, 0);
    stats.nodes = 0;
    stats.deepest_pv_ply = 0;
    success = negamax(&position, 4, MAX_SEARCH_PLY - 2, PV_NODE,
                      -INFINITE_SCORE, INFINITE_SCORE, -1, NULL, NULL, NULL, &stats, &result);
    assert(success && result.pv_length == 2);
    check_pv(position, result, MAX_SEARCH_PLY - 2);
    stats.nodes = 0;
    stats.deepest_pv_ply = 0;
    success = negamax(&position, 4, MAX_SEARCH_PLY, PV_NODE,
                      -INFINITE_SCORE, INFINITE_SCORE, -1, NULL, NULL, NULL, &stats, &result);
    assert(success && result.pv_length == 0 && stats.nodes == 0);

    position = position_from_fen("7k/P7/8/8/8/8/8/7K", "w", "-");
    check_special_move_preference(position, "a7a8n");
    position = position_from_fen("7k/8/8/3pP3/8/8/8/K7", "w", "d6");
    check_special_move_preference(position, "e5d6");
    position = position_from_fen("7k/8/8/8/8/8/8/R3K3", "w", "-");
    position.castling[WHITE_QUEENSIDE] = 1;
    check_special_move_preference(position, "e1c1");

    /* A preferred quiet move wins a root tie. Black's reply still follows
       ordinary generation order, and a later search with NULL starts fresh. */
    set_start_position(&position);
    struct Move preferred = { 12, 28, EMPTY, -1, -1, -1 }; /* e2e4 */
    stats.nodes = 0;
    stats.deepest_pv_ply = 0;
    success = negamax(&position, 2, 0, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                      -1, &preferred, NULL, NULL, &stats, &result);
    assert(success && result.score == 0 && result.pv_length == 2);
    expect_move(result, "e2e4");
    char reply[6];
    move_to_string(result.pv[1], reply);
    assert(strcmp(reply, "a7a6") == 0);
    check_pv(position, result, 0);
    stats.nodes = 0;
    stats.deepest_pv_ply = 0;
    success = negamax(&position, 2, 0, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                      -1, NULL, NULL, NULL, &stats, &result);
    assert(success && result.score == 0 && stats.nodes == 41);
    expect_move(result, "a2a3");

    /* Below the root, 100 halfmoves is a draw even when material is unequal.
       Test the quiescence horizon and the hard ply limit as well. */
    position = position_from_fen("7k/8/8/8/8/8/8/K2Q4", "w", "-");
    for (int clock = 98; clock <= 101; clock++) {
        position.halfmove_clock = clock;
        int expected = clock >= 100 ? 0 : 900;
        result = search_at_horizon(position, 1, -INFINITE_SCORE, INFINITE_SCORE,
                                   expected, &stats);
        assert(stats.nodes == 0 && result.pv_length == 0);
    }
    /* At the limit an unchecked king uses the evaluation even at clock 100. */
    position.halfmove_clock = 100;
    result = search_at_horizon(position, MAX_SEARCH_PLY,
                               -INFINITE_SCORE, INFINITE_SCORE, 900, &stats);
    assert(stats.nodes == 0 && result.pv_length == 0);
    position.halfmove_clock = INT_MAX;
    result = search_at_horizon(position, MAX_SEARCH_PLY - 1,
                               -INFINITE_SCORE, INFINITE_SCORE, 0, &stats);
    assert(stats.nodes == 0 && result.pv_length == 0);

    /* Being in check does not prevent a draw if a legal evasion exists. */
    position = position_from_fen("7k/2p5/5K2/8/8/8/8/7R", "b", "-");
    position.halfmove_clock = 100;
    result = search_at_horizon(position, 1, -600, -500, 0, &stats);
    assert(stats.nodes == 0 && result.pv_length == 0);

    /* Below the limit, checkmate still wins over the fifty-move counter. */
    position = position_from_fen("k7/1Q6/2K5/8/8/8/8/8", "b", "-");
    position.halfmove_clock = 100;
    result = search_at_horizon(position, MAX_SEARCH_PLY - 1, -INFINITE_SCORE, INFINITE_SCORE,
                               -MATE_SCORE + MAX_SEARCH_PLY - 1, &stats);
    assert(stats.nodes == 0 && result.pv_length == 0);

    /* Captures, en passant, and promotions reset the counter before the
       next quiescence node tests for a draw. */
    position = position_from_fen("7k/8/4p3/3Q4/8/8/8/K7", "b", "-");
    position.halfmove_clock = 99;
    result = search_at_horizon(position, 1, -INFINITE_SCORE, INFINITE_SCORE, 100, &stats);
    expect_move(result, "e6d5");
    position = position_from_fen("7k/8/8/3pP3/8/8/8/K7", "w", "d6");
    position.halfmove_clock = 99; /* Synthetic clock to isolate the reset. */
    result = search_at_horizon(position, 1, -INFINITE_SCORE, INFINITE_SCORE, 100, &stats);
    expect_move(result, "e5d6");
    position = position_from_fen("7k/4P3/8/8/8/8/8/7K", "w", "-");
    position.halfmove_clock = 99;
    result = search_at_horizon(position, 1, -INFINITE_SCORE, INFINITE_SCORE, 900, &stats);
    expect_move(result, "e7e8q");

    /* Castling is a king move without a capture, so it does not reset the
       clock. A root preference lets us inspect that drawn line directly. */
    position = position_from_fen("7k/8/8/8/8/8/8/R3K3", "w", "-");
    position.castling[WHITE_QUEENSIDE] = 1;
    position.halfmove_clock = 99;
    struct Move castle = { 4, 2, EMPTY, -1, 0, 3 }; /* e1c1, rook a1d1 */
    stats.nodes = 1; /* The castled child is node two, giving White +1. */
    stats.deepest_pv_ply = 0;
    success = negamax(&position, 2, 0, PV_NODE, -INFINITE_SCORE, INFINITE_SCORE,
                      -1, &castle, NULL, NULL, &stats, &result);
    assert(success && result.score == 1 && result.pv_length == 1);
    expect_move(result, "e1c1");
    check_pv(position, result, 0);

    test_nnue_output();
    test_repetition();
    test_checked_king_at_ply_limit();
    test_upcoming_repetition();
    test_cycle_piece_color_and_path();
    test_null_move();
    test_repetition_after_null_move();
    test_selective_depth();
    test_principal_variation_search();
    test_root_scout_at_beta();
    test_pv_line_updates();
    test_late_move_scout();
    test_first_root_cutoff();
    test_root_generation_order();
    test_root_ranking_ties();
    test_aspiration_windows();
    test_promotion_averages();
    test_quiescence_bounds();
    test_quiescence_pv();
    test_quiescence_move_selection();
    test_quiescence_capture_order();
    test_quiescence_futility();
    test_main_capture_futility();
    test_quiescence_exchange_threshold();
    test_position_corrections();
    test_rook_correction();
    test_stand_pat_score();
    test_first_stand_pat_cutoff();
    test_saved_static_eval();
    test_table_groups();
    test_transposition_entry();
    test_table_group_replacement();
    test_parent_saves_to_its_original_slot();
    test_table_replacement();
    test_scout_table_cutoff();
    test_checked_capture_cutoff();
    test_table_move_history();
    test_razoring();
    test_reverse_futility();
    test_null_move_pruning();
    test_null_move_verification();
    test_table_mate_distance();
    test_table_on_checkmated_board();
    test_table_move_ordering();
    test_capture_hint_from_another_position();
    test_pv_depth_reduction();
    test_cut_node_depth_without_table_move();
    test_depth_after_alpha_improves();
    test_mate_distance_pruning();
    test_scout_mate_distance();
    test_capture_ordering();
    test_probcut_capture_history();
    test_probcut_verification();
    test_probcut_live_slot();
    test_excluded_move_keys();
    test_excluded_move_search();
    test_singular_search_target();
    test_single_singular_extension();
    test_static_eval_after_verification();
    test_multiple_singular_extensions();
    test_singular_verification_cutoff();
    test_shorter_saved_move_search();
    test_deep_check_extension();
    test_promotion_stages();
    test_deferred_captures();
    test_main_capture_stages();
    test_partial_quiet_order();
    test_quiet_stage_reads_current_history();
    test_quiet_move_limit();
    test_reply_history_pruning();
    test_quiet_futility();
    test_quiet_exchange_pruning();
    test_capture_history_after_saved_move();
    test_capture_history();
    test_quiescence_capture_history();
    test_evasion_ordering();
    test_evasions_after_saved_block();
    test_previous_move_evasions();
    test_previous_move_quiets();
    test_two_plies_back();
    test_older_quiet_replies();
    test_quiet_result_learning();
    test_quiet_escape_bonus();
    test_killer_ordering();
    test_killer_search();
    test_killer_lifetime();
    test_countermoves();
    test_quiet_history();
    test_history_from_evaluation();
    test_fail_low_history();
    test_refuted_previous_move();
    test_history_penalties();
    puts("Search checks passed");
    return 0;
}
