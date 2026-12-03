/* Start at a scout node with the engine's NNUE evaluator and an empty
   search table. This lets us ask for one particular cutoff score. */
#define main uci_main
#include "../main.c"
#undef main
#include <assert.h>

int main(void)
{
    char *fen[6] = { "8/8/8/3pK3/2kP4/6p1/6P1/7B", "w", "-", "-", "0", "1" };
    struct Position position;
    init_position_keys();
    assert(read_fen(&position, fen));

    static struct PositionHistory history;
    remember_position(&history, &position);
    prepare_repetition_history(&history);
    static struct MoveHints hints;
    clear_move_hints(&hints);
    static struct SearchTable table;
    static struct CorrectionHistory corrections[2];
    begin_table_search(&table);
    struct SearchStats stats = { 0 };
    stats.table = &table;
    stats.corrections = corrections;
    stats.root_depth = 14;
    stats.root_window = 1;

    /* The pass reaches 671. Its six-ply verification returns 481,
       so White must continue searching with the original depth. */
    struct SearchResult result;
    int beta = 500;
    assert(negamax(&position, 14, 1, CUT_NODE, beta - 1, beta, -1, NULL,
                   &history, &hints, &stats, &result));
    assert(result.score == 493 && stats.nodes == 599);
    assert(stats.min_null_ply == 0 && history.count == 1);
    puts("Blocked bishop search matched the reference.");
    return 0;
}
