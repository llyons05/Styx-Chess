#pragma once

#include "board.hpp"
#include "movegen.hpp"
#include "utils.hpp"

#include <atomic>

constexpr int TT_ORDERING_VAL       = 100000;
constexpr int ROOT_ORDERING_VAL     = 100000;
constexpr int PROMO_ORDERING_VAL    = 50000;
constexpr int CAPTURE_ORDERING_VAL  = 25000;
constexpr int KILLER_ORDERING_VAL   = 10000;
constexpr int HISTORY_ORDERING_VAL  = 4096;
constexpr int CAPTURE_HIST_ORDERING_VAL = 4096;

template<typename T, int D, size_t... Sizes>
using Stats = MultiArray<Clamped_Stat<T, D>, Sizes...>;

using History_Table = Stats<int16_t, HISTORY_ORDERING_VAL, NUM_COLORS, 64, 64>;
using Piece_To_Table = Stats<int16_t, HISTORY_ORDERING_VAL, NUM_PIECE_TYPES, 64>;
using Capture_History = Stats<int16_t, CAPTURE_HIST_ORDERING_VAL, NUM_COLORS, NUM_PIECE_TYPES, 64, NUM_PIECE_TYPES>;
using Continuation_History = MultiArray<Piece_To_Table, NUM_COLORS, NUM_PIECE_TYPES, 64>;

struct Eval_Data {
    Score final_score = 0;
    Score midgame_score = 0;
    Score endgame_score = 0;
    Score game_phase = 0;
    Score threat_score[NUM_COLORS]{};
    Score safety_score[NUM_COLORS]{};
    U8 king_attackers[NUM_COLORS]{};
    BB64 hanging_pieces[NUM_COLORS]{};
    BB64 pawn_control[NUM_COLORS]{};
    BB64 king_zone[NUM_COLORS]{};

    void reset() {
        final_score = 0;
        midgame_score = 0;
        endgame_score = 0;
        game_phase = 0;

        for (int c = 0; c < NUM_COLORS; c++) {
            hanging_pieces[c] = 0;
            threat_score[c] = 0;
            pawn_control[c] = 0;
            king_zone[c] = 0;
            king_attackers[c] = 0;
            safety_score[c] = 0;
        }
    }
};

enum Node_Type {
    NonPV,
    PV
};

struct Search_Stack {
    BB64 threats[NUM_COLORS]{};
    Eval_Data eval_data;
    BB_State_Info state_info;
    Piece_To_Table* cont_hist;
    Move current_move = Move::none();
    Depth reduction = 0;
    int ply = 0;
};

struct Histories {
    History_Table history_table{};
    Continuation_History cont_hist{};
    Capture_History cap_hist{};
};

class Engine {
public:
    bool search_cancelled = false;
    std::atomic_bool external_cancel{false};
    U64 nodes_traversed  = 0;
    TimePoint time_limit = 0;
    TimePoint start_time = 0;

    Engine(U64 tt_size) : 
        tt(tt_size), 
        hist_ptr(std::make_unique<Histories>()),
        history_table(hist_ptr.get()->history_table),
        cont_history(hist_ptr.get()->cont_hist),
        cap_history(hist_ptr.get()->cap_hist) {}
    void clear_hash(U64 bytes);
    void new_game();

    Move find_move(Board& board, const Time_Info& tc_info);
    
private:
    Transposition_Table tt;
    Move killer_moves[MAX_PLY+1][2];
    std::unique_ptr<Histories> hist_ptr;
    History_Table& history_table;
    Continuation_History& cont_history;
    Capture_History& cap_history;
    Move best_move = Move::none();

    void prepare_for_search(const Board& board, const Time_Info& tc_info);
    TimePoint get_searchtime(const Board& board, const Time_Info& tc_info);
    void init_stack(const Board& board, Search_Stack* stack_base);
    void update_stack(const Board& board, Search_Stack* stack);
    void set_movescores(Board& board, Move_Generator& mg, Search_Stack* stack, U8 tt_move_id);
    void set_killers(const Move& move, Search_Stack* stack);
    void update_history(const Board& board, Search_Stack* stack, const Move& move, Move_Generator& mg, size_t i, Depth d);
    void update_quiet_history(const Board& board, Search_Stack* stack, const Move& move, int bonus);


    Score search_iterate(Board& board);
    Score search_widen(Board& board, Move_Generator& root_mg, Search_Stack* stack, Depth depth, Score prev_score);
    Score search_root(Board& board, Move_Generator& root_mg, Search_Stack* stack, Score alpha, Score beta, Depth depth);
    template <Node_Type node_type>
    Score search(Board& board, Search_Stack* stack, Score alpha, Score beta, Depth depth);
    Score q_search(Board& board, Search_Stack* stack, Score alpha, Score beta);
    
    bool do_move(Board& board, Search_Stack* stack, const Move& move);
    void undo_move(Board& board, Search_Stack* stack, const Move& move);
    
    Score eval(const Board& board, Search_Stack* stack);
    Score static_exchange_eval(const Board& board, const Move& move);

    void pawn_eval(const Board& board, Search_Stack* stack);
    void piece_eval(const Board& board, Search_Stack* stack);
    void king_eval(const Board& board, Search_Stack* stack);
    Score king_shield(const Board& board);
    void threat_score(const Board& board, Search_Stack* stack, ePieceType pt, eColor c, BB64 attacks);
    void safety_score(Search_Stack* stack, ePieceType pt, eColor c, BB64 attacks);
    Score hanging_pieces_eval(const Board& board, Search_Stack* stack);

    inline void set_search_cancelled() {
        if ((nodes_traversed & 4095) == 0)
            search_cancelled = (get_time() - start_time > time_limit) || external_cancel.load(std::memory_order::relaxed);
    }

    inline bool in_check(const Board& board, eColor c, Search_Stack* stack) {
        return !(stack->threats[!c] & board.bbs.king_sq(c)).empty();
    }
};

constexpr BB64 big_center = BB64(C3) | D3 | E3 | F3
                          | C4 | D4 | E4 | F4
                          | C5 | D5 | E5 | F5
                          | C6 | D6 | E6 | F6;

constexpr BB64 small_center = BB64(D4) | E4 | D5 | E5;

constexpr BB64 edges = ROWS[FILE_A] | ROWS[FILE_H] | COLS[0] | COLS[7];

constexpr Score king_safety_table[64] {
     8,  8,  5,  2,  2,  5,  8,  8,
     4,  3,  0,  0,  0,  0,  3,  4,
     0,  0, -3, -3, -3, -3,  0,  0,
    -3, -5, -5, -5, -5, -5, -5, -3,
    -5, -5, -6, -7, -7, -6, -5, -5,
    -7, -7, -7, -7, -7, -7, -7, -7,
    -8, -8, -8, -8, -8, -8, -8, -8,
    -8, -8, -8, -8, -8, -8, -8, -8,
};