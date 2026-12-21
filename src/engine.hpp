#pragma once

#include "board.hpp"
#include "movegen.hpp"
#include "utils.hpp"

#include <atomic>
#include <cstring>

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

enum Node_Type {
    NON_PV,
    PV
};

struct PV_Moves {
    Move moves[MAX_PLY + 1];
    size_t movecount = 0;

    void clear() {movecount = 0;}

    void push_back(Move& move) {
        moves[movecount++] = move;
    }

    void update(Move& move, const PV_Moves* child_pv) {
        assert(child_pv == nullptr || child_pv->movecount <= MAX_PLY);
        movecount = child_pv ? child_pv->movecount : 0;

        if (child_pv)
            std::memcpy(moves + 1, child_pv->moves, movecount * sizeof(Move));

        moves[0] = move;
        ++movecount;
    }

    PV_Moves& operator=(const PV_Moves&) = default;
};

struct Search_Stack {
    PV_Moves pv;
    BB64 threats[NUM_COLORS]{};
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
    Score static_exchange_eval(const Board& board, const Move& move);
    void set_killers(const Move& move, Search_Stack* stack);
    void update_history(const Board& board, Search_Stack* stack, const Move& move, Move_Generator& mg, size_t i, Depth d);
    void update_quiet_history(const Board& board, Search_Stack* stack, const Move& move, int bonus);

    Score search_iterate(Board& board);
    Score search_widen(Board& board, Move_Generator& root_mg, Search_Stack* stack, Depth depth, Score prev_score);
    Score search_root(Board& board, Move_Generator& root_mg, Search_Stack* stack, Score alpha, Score beta, Depth depth);
    template <Node_Type node_type>
    Score search(Board& board, Search_Stack* stack, Score alpha, Score beta, Depth depth);
    template <Node_Type node_type>
    Score q_search(Board& board, Search_Stack* stack, Score alpha, Score beta);
    
    bool do_move(Board& board, Search_Stack* stack, const Move& move);
    void undo_move(Board& board, Search_Stack* stack, const Move& move);

    void extend_pv(Board& board, PV_Moves& pv);

    inline void set_search_cancelled() {
        if ((nodes_traversed & 4095) == 0)
            search_cancelled = (get_time() - start_time > time_limit) || external_cancel.load(std::memory_order::relaxed);
    }

    inline bool in_check(const Board& board, eColor c, Search_Stack* stack) {
        return !(stack->threats[!c] & board.bbs.king_sq(c)).empty();
    }
};