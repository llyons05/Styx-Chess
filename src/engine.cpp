#include "engine.hpp"

#include "eval.hpp"
#include "uci.hpp"

#include <math.h>

const std::array<int, MAX_MOVES> reductions = [] {
    std::array<int, MAX_MOVES> table{};
    for (size_t i = 1; i < table.size(); ++i)
        table[i] = int(512 * sqrt(float(i)));
    return table;
}();

void Engine::clear_hash(U64 bytes) {
    Transposition_Table new_tt(bytes);
    tt = new_tt;
}

void Engine::new_game() {
    search_cancelled = false;
    external_cancel.store(false, std::memory_order::relaxed);
    nodes_traversed = 0;
    time_limit = INF_TIME;
    start_time = 0;
    best_move = Move::none();
    tt.clear();
    for (int i = 0; i <= MAX_PLY; i++) {
        killer_moves[i][0] = Move::none();
        killer_moves[i][1] = Move::none();
    }
    history_table.fill(0);
    cap_history.fill(0);
    for (int c = 0; c < NUM_COLORS; c++)
        for (int p = 0; p < NUM_PIECE_TYPES; p++)
            for (int s = 0; s < 64; s++)
                cont_history[c][p][s].fill(0);
}

Move Engine::find_move(Board& board, const Time_Info& tc_info) {
    prepare_for_search(board, tc_info);
    search_iterate(board);
    return best_move;
}

void Engine::prepare_for_search(const Board& board, const Time_Info& tc_info) {
    time_limit = get_searchtime(board, tc_info);
    best_move = Move::none();
    nodes_traversed = 0;
    start_time = get_time();
    search_cancelled = false;

    for (int c = 0; c < NUM_COLORS; c++) {
        for (int i = 0; i < NULL_SQUARE; i++)
            for (int j = 0; j < NULL_SQUARE; j++) {
                history_table[c][i][j] /= 2;
            }
        for (int p1 = 0; p1 < NUM_PIECE_TYPES; p1++)
            for (int s1 = 0; s1 < 64; s1++)
                for (int p2 = 0; p2 < NUM_PIECE_TYPES; p2++) {
                    cap_history[c][p1][s1][p2] /= 2;
                    for (int s2 = 0; s2 < 64; s2++)
                        cont_history[c][p1][s1][p2][s2] /= 2;
                }
    }
}

TimePoint Engine::get_searchtime(const Board& board, const Time_Info& tc_info) {
    const TimePoint buffer = 50;
    TimePoint remaining = tc_info.remaining[board.stm()];
    TimePoint inc = tc_info.inc[board.stm()];
    if (remaining > 0) {
        if (tc_info.moves_to_go > 0)
            return (remaining - buffer)/tc_info.moves_to_go + inc;
        return remaining/20 + inc/2;
    }
    return tc_info.movetime;
}

void Engine::init_stack(const Board& board, Search_Stack* stack_base) {
    for (int i = 0; i <= MAX_PLY+1; i++)
        stack_base[i].ply = i-1;
    stack_base[0].current_move = Move::null();
    stack_base[0].cont_hist = &cont_history[WHITE][PAWN][0];
    stack_base[1].cont_hist = &cont_history[WHITE][PAWN][0];
    stack_base[1].state_info = board.bbs.state_info();
    stack_base[1].threats[WHITE] = Move_Generator::attacks(board, WHITE);
    stack_base[1].threats[BLACK] = Move_Generator::attacks(board, BLACK);
}

void Engine::update_stack(const Board& board, Search_Stack* stack) {
    stack->threats[!board.stm()] = Move_Generator::attacks(board, !board.stm());
    stack->state_info = board.bbs.state_info();
}

void Engine::set_movescores(Board& board, Move_Generator& mg, Search_Stack* stack, U8 tt_move_id) {
    BB64 opp_threats = stack->threats[!board.stm()];
    for (std::size_t i = 0; i < mg.movecount; i++) {
        Move& move = mg[i];
        if (move.is_capture()) {
            Score see = mat_val(move.piece_captured);
            if (opp_threats.filled(move.to))
                see = static_exchange_eval(board, move);

            int cap_val = mat_val(move.piece_captured)*7 + cap_history[board.stm()][move.piece_from][move.to][move.piece_captured];
            if (see >= -cap_val/18)
                move.score = CAPTURE_ORDERING_VAL + cap_val;
            else
                move.score = -HISTORY_ORDERING_VAL + cap_val;
        }

        if (move.is_promo()) {
            move.score += PROMO_ORDERING_VAL + move.piece_to;
        }

        if (move.id == tt_move_id)
            move.score = TT_ORDERING_VAL;
        
        if (move.score != 0)
            continue;

        if (move.score < KILLER_ORDERING_VAL) {
            if (move == killer_moves[stack->ply][0])
                move.score = KILLER_ORDERING_VAL;
            else if (move == killer_moves[stack->ply][1])
                move.score = KILLER_ORDERING_VAL - 1;
        }
        if (move.score < KILLER_ORDERING_VAL-1) {
            move.score = history_table[board.stm()][move.from][move.to];
            if (!(stack-1)->current_move.is_nullmove() && (stack-1)->current_move.is_valid())
                move.score += (*(stack-1)->cont_hist)[move.piece_from][move.to];
        }
    }
}

void Engine::update_history(const Board& board, Search_Stack* stack, const Move& m, Move_Generator& mg, size_t i, Depth d) {
    int bonus = 75*d - 60;
    int malus = 100*d - 50;
    if (!m.is_capture() && !m.is_promo()) {
        update_quiet_history(board, stack, m, bonus);
        for (size_t j = 0; j < i; j++)
            if (!(mg[j].is_capture() || mg[j].is_promo()))
                update_quiet_history(board, stack, mg[j], -malus);
    }
    else if (m.is_capture()) {
        cap_history[board.stm()][m.piece_from][m.to][m.piece_captured] << bonus * 4 / 3;
    }
    for (size_t j = 0; j < i; j++)
        if (mg[j].is_capture())
            cap_history[board.stm()][mg[j].piece_from][mg[j].to][mg[j].piece_captured] << -malus * 4 / 3;
}

void Engine::update_quiet_history(const Board& board, Search_Stack* stack, const Move& move, int bonus) {
    history_table[board.stm()][move.from][move.to] << bonus;
    if (!(stack-1)->current_move.is_nullmove() && (stack-1)->current_move.is_valid())
        (*(stack-1)->cont_hist)[move.piece_from][move.to] << bonus * 3/4;
}

eSquare least_val_attacker(const BB64 bbs[NUM_COLORS], BB64 attackers) {
    for (ePieceType p = PAWN; p < NUM_PIECE_TYPES; p++) {
        if (bbs[p] & attackers)
            return (bbs[p] & attackers).lsb();
    }
    return NULL_SQUARE;
}

Score Engine::static_exchange_eval(const Board& board, const Move& move) {
    if (move.piece_from == KING)
        return -mat_val(KING);

    Score gain[32]{};
    int d = 0;
    gain[d] = mat_val(move.piece_captured);
    BB64 occupied = board.bbs.all() & ~BB64(move.from);
    BB64 attacks_to = Move_Generator::attacks_to(board.bbs.piece_bbs, occupied, move.to);
    BB64 causes_xray = (board.bbs[WHITE] ^ board.bbs[WHITE, KING] ^ board.bbs[WHITE, KNIGHT]) | (board.bbs[BLACK] ^ board.bbs[BLACK, KING] ^ board.bbs[BLACK, KNIGHT]);
    eColor curr_color = board.stm();
    eSquare curr_attacker = move.from;
    do {
        d++;
        assert(d < 32);
        ePieceType pt = board.bbs.piece_at(curr_attacker).pt;
        curr_color = !curr_color;
        gain[d] = mat_val(pt) - gain[d-1];
        attacks_to &= ~BB64(curr_attacker);
        occupied &= ~BB64(curr_attacker);
        if (causes_xray.filled(curr_attacker))
            attacks_to = Move_Generator::attacks_to(board.bbs.piece_bbs, occupied, move.to);

        if ((attacks_to != 0) && pt == KING) {
            d++;
            break;
        }
        curr_attacker = least_val_attacker(board.bbs.piece_bbs[curr_color], attacks_to);

        if (std::max(-gain[d-1], gain[d]) < 0) {
            if (curr_attacker != NULL_SQUARE)
                d++;
            break;
        }
    } while (curr_attacker < NULL_SQUARE);

    while (--d)
        gain[d-1] = -std::max(-gain[d-1], gain[d]);
    return gain[0];
}

void Engine::set_killers(const Move& move, Search_Stack* stack) {
    if (!move.is_capture() && !move.is_promo()) {
        if (move != killer_moves[stack->ply][0])
            killer_moves[stack->ply][1] = killer_moves[stack->ply][0];
        killer_moves[stack->ply][0] = move;
    }
}

// Return true if legal move
bool Engine::do_move(Board& board, Search_Stack* stack, const Move& move) {
    board.move(move);
    stack->current_move = move;
    if (!move.is_nullmove() && move.is_valid()) {
        stack->cont_hist = &cont_history[board.stm()][move.piece_from][move.to];
    }
    (stack+1)->threats[board.stm()] = Move_Generator::attacks(board, board.stm());

    return !in_check(board, !board.stm(), stack+1);
}


void Engine::undo_move(Board& board, Search_Stack* stack, const Move& move) {
    board.undo(move, stack->state_info);
}

Score Engine::search_iterate(Board& board) {
    Search_Stack stack_base[MAX_PLY + 2] {};
    init_stack(board, stack_base);
    Search_Stack* root_stack = stack_base+1;
    Move_Generator root_mg(board);
    set_movescores(board, root_mg, root_stack, 255);

    Depth current_depth = 1;
    Score final_val = search_root(board, root_mg, root_stack, -INF_SCORE, INF_SCORE, current_depth++);
    UCI_Command::info(nodes_traversed, 1, start_time, final_val, tt.hashfull(), root_stack->pv);

    while (((abs(final_val) < MAX_SCORE - current_depth)) && !search_cancelled && (current_depth < MAX_PLY)) {
        final_val = search_widen(board, root_mg, root_stack, current_depth, final_val);
        UCI_Command::info(nodes_traversed, current_depth, start_time, final_val, tt.hashfull(), root_stack->pv);
        current_depth++;
    }

    return final_val;
}

Score Engine::search_widen(Board& board, Move_Generator& root_mg, Search_Stack* stack, Depth depth, Score prev_score) {
    assert(depth > 0);
    Score window_size = (depth < 5) ? 50 : 12 + 500/(depth*depth) + abs(prev_score) / 32;
    Score alpha = std::max(prev_score - window_size, -INF_SCORE);
    Score beta  = std::min(prev_score + window_size, INF_SCORE);
    PV_Moves prev_pv = stack->pv;
    Score score = prev_score;
    U8 fails = 0;
    while (true) {
        score = search_root(board, root_mg, stack, alpha, beta, depth);
        if (search_cancelled) {
            if (stack->pv.movecount == 1) {
                if ((prev_pv.movecount > 0) && (prev_pv.moves[0].id == stack->pv.moves[0].id) && ((score >= MIN_WINNING_SCORE) == (prev_score >= MIN_WINNING_SCORE)))
                    stack->pv = prev_pv;
                else
                    extend_pv(board, stack->pv);
            }
            if (score <= -INF_SCORE)
                score = prev_score;
            break;
        }

        if (score <= alpha) {
            beta = alpha;
            alpha = std::max(score - window_size, -INF_SCORE);
        }
        else if (score >= beta) {
            alpha = std::max(beta - window_size, alpha);
            beta = std::min(score + window_size, INF_SCORE);
        }
        else
            break;
        // std::cerr << "RE-SEARCHING\n";
        if (fails > 2)
            window_size = INF_SCORE;
        else
            window_size += window_size / 2;
        fails++;
    }
    return score;
}

Score Engine::search_root(Board& board, Move_Generator& root_mg, Search_Stack* stack, Score alpha, Score beta, Depth depth) {
    nodes_traversed++;
    set_search_cancelled();
    int chosen_move_idx = 0;
    eEntry_Type tt_flag = TT_UPPERBOUND;
    Score best_val = -INF_SCORE;
    int moves_tried = 0;
    for (size_t i = 0; i < root_mg.movecount; i++) {
        Move& m = root_mg.next_move(i);
        Score val = -INF_SCORE;
        // std::cerr << "Playing move " << m << " at depth " << depth << " score=" << m.score << "\n";
        if (!do_move(board, stack, m)) {
            undo_move(board, stack, m);
            m.score = -INF_SCORE;
            continue;
        }
        moves_tried++;
        update_stack(board, stack+1);
        (stack+1)->pv.clear();

        if (moves_tried <= 1) {
            val = -search<PV>(board, stack+1, -beta, -alpha, depth-1);
            if (val <= alpha) {
                undo_move(board, stack, m);
                return val;
            }
        }
        else if (-search<NonPV>(board, stack+1, -alpha - 1, -alpha, depth-1) > alpha)
            val = -search<PV>(board, stack+1, -beta, -alpha, depth-1);
        
        undo_move(board, stack, m);

        if (search_cancelled)
            break;

        // std::cout << "\tScore: " << val << "\n";
        if (val > best_val) {
            best_val = val;
            if (val > alpha) {
                chosen_move_idx = i;
                best_move = m;
                alpha = val;
                stack->pv.update(m, &(stack+1)->pv);
                if (alpha >= beta) {
                    tt_flag = TT_LOWERBOUND;
                    break;
                }
                tt_flag = TT_EXACT;
            }
        }
    }
    if (!search_cancelled) {
        assert(best_val > -INF_SCORE);
        tt.store(board.bbs.hash_key, best_val, depth, stack->ply, best_move.id, tt_flag);
    }
    root_mg[chosen_move_idx].score = depth*ROOT_ORDERING_VAL;
    // std::cout << "Best move chosen at depth " << depth << " " << best_move << "\n";
    return best_val;
}

template <Node_Type node_type>
Score Engine::search(Board& board, Search_Stack* stack, Score alpha, Score beta, Depth depth) {
    assert(stack->ply <= MAX_PLY);
    nodes_traversed++;
    set_search_cancelled();
    if (search_cancelled)
        return 0;
    
    constexpr bool is_pv = node_type == PV;
    bool flag_in_check = in_check(board, board.stm(), stack);
    if (flag_in_check) depth++;

    if (board.is_draw()) {
        return 0;
    }

    if ((depth <= 0) || (stack->ply >= MAX_PLY))
        return q_search<node_type>(board, stack, alpha, beta);
    
    TT_Entry& tt_entry = tt.at(board.bbs.hash_key);
    U8 tt_move_id = 255;
    if (tt_entry.hash == board.bbs.hash_key) {
        tt_move_id = tt_entry.best_move_id;
        if (!is_pv && (tt_entry.depth >= depth)) {
            Score tt_eval = tt_entry.root_relative_eval(stack->ply);
            if (tt_entry.entry_type == TT_EXACT)
                return tt_eval;
            if (tt_entry.entry_type == TT_UPPERBOUND)
                beta = std::min(beta, tt_eval);
            else
                alpha = std::max(alpha, tt_eval);
        }
        if (alpha >= beta)
            return alpha;
    }

    // Mate distance pruning
    Score mate_score = MAX_SCORE - stack->ply;
    if (alpha < -mate_score) alpha = -mate_score;
    if (beta > mate_score - 1) beta = mate_score - 1;
    if (alpha >= beta) return alpha;

    // Null Move pruning
    if (!is_pv
     && !flag_in_check
     && (depth > 2)
     && !(stack-1)->current_move.is_nullmove()
     && (board.non_pawn_mat(board.stm()) > 0)) {
        Score static_eval = eval(board);
        if (static_eval >= beta + 40 - depth*2) {
            int r = 2560 + depth * 342;
            r += std::max(static_eval - beta, 0) * 4;
            stack->reduction = std::clamp(r/1024, 0, depth);
            do_move(board, stack, Move::null());
            update_stack(board, stack+1);
            Score null_score = -search<NonPV>(board, stack+1, -beta, -(beta - 1), depth - stack->reduction);
            undo_move(board, stack, Move::null());
            stack->reduction = 0;
            if ((null_score >= beta) && (null_score < MIN_WINNING_SCORE)) {
                return null_score;
            }
        }
    }

    // Futility Pruning
    bool futility_prune = false;
    if (!is_pv
     && !flag_in_check
     && (depth <= 3)
     && (abs(alpha) < MIN_WINNING_SCORE)
     && (eval(board) + 200*depth <= alpha))
        futility_prune = true;

    Move_Generator mg(board);
    set_movescores(board, mg, stack, tt_move_id);
    eEntry_Type tt_flag = TT_UPPERBOUND;
    Score best_val = -INF_SCORE;
    U8 best_move_id = 255;
    int moves_tried = 0;
    for (size_t i = 0; i < mg.movecount; i++) {
        Move& m = mg.next_move(i);
        Score val = -INF_SCORE;
        if (!do_move(board, stack, m)) {
            undo_move(board, stack, m);
            continue;
        }
        update_stack(board, stack+1);

        if (futility_prune
         && moves_tried
         && !m.is_capture()
         && !m.is_promo()
         && !in_check(board, board.stm(), stack+1)) {
            undo_move(board, stack, m);
            continue;
        }
        moves_tried++;
        if (is_pv)
            (stack+1)->pv.clear();

        stack->reduction = 0;
        Depth new_depth = depth - 1;
        if ((depth >= 2)
         && (moves_tried > 4)
         && (m.score < KILLER_ORDERING_VAL-1)
         && !in_check(board, board.stm(), stack+1)
         && !flag_in_check) {
            int r = reductions[depth-1] + reductions[moves_tried];
            if (m.is_capture())
                r -= mat_val(m.piece_captured)*8;
            else
                r -= m.score/4;
            if (is_pv)
                r -= 1536;
            stack->reduction = std::clamp(r/1024, 0, new_depth);
        }

        if (is_pv && moves_tried <= 1)
            val = -search<node_type>(board, stack+1, -beta, -alpha, new_depth);
        else {
            val = -search<NonPV>(board, stack+1, -alpha-1, -alpha, new_depth - stack->reduction);
            if (val > alpha && stack->reduction)
                val = -search<node_type>(board, stack+1, -alpha-1, -alpha, new_depth);
            if (is_pv && val > alpha)
                val = -search<node_type>(board, stack+1, -beta, -alpha, new_depth);
        }

        undo_move(board, stack, m);

        if (search_cancelled)
            break;

        if (val > best_val) {
            best_val = val;
            if (val > alpha) {
                alpha = val;
                best_move_id = m.id;
                if (is_pv)
                    stack->pv.update(m, &(stack+1)->pv);

                if (alpha >= beta) {
                    tt_flag = TT_LOWERBOUND;
                    set_killers(m, stack);
                    update_history(board, stack, m, mg, i, depth);
                    break;
                }
                tt_flag = TT_EXACT;
            }
        }
    }
    if (moves_tried == 0) {
        if (flag_in_check)
            return -MAX_SCORE + stack->ply;
		else
            return 0;
    }

    if (!search_cancelled) {
        assert(alpha > -INF_SCORE);
        tt.store(board.bbs.hash_key, best_val, depth, stack->ply, best_move_id, tt_flag);
    }

    return alpha;
}


template <Node_Type node_type>
Score Engine::q_search(Board& board, Search_Stack* stack, Score alpha, Score beta) {
    assert(stack->ply <= MAX_PLY);
    nodes_traversed++;
    set_search_cancelled();
    if (search_cancelled)
        return 0;

    constexpr bool is_pv = node_type == PV;
    // The only draws that can happen in quiescence are insufficient material (or stalemate, but we check that too)
    if (!(board.bbs.has_mating_material(WHITE) || board.bbs.has_mating_material(BLACK)))
        return 0;

    TT_Entry& tt_entry = tt.at(board.bbs.hash_key);
    U8 tt_move_id = 255;
    if (tt_entry.hash == board.bbs.hash_key) {
        tt_move_id = tt_entry.best_move_id;
        if (!is_pv && (tt_entry.depth >= 0)) {
            Score tt_eval = tt_entry.root_relative_eval(stack->ply);
            if (tt_entry.entry_type == TT_EXACT)
                return tt_eval;
            if ((tt_entry.entry_type == TT_UPPERBOUND) && (tt_eval <= alpha))
                return tt_eval;
            if ((tt_entry.entry_type == TT_LOWERBOUND) && (tt_eval >= beta))
                return tt_eval;
        }
    }

    if (stack->ply >= MAX_PLY)
        return eval(board);

    eEntry_Type tt_flag = TT_UPPERBOUND;
    bool flag_in_check = in_check(board, board.stm(), stack);
    Score best_val = -INF_SCORE;
    if (!flag_in_check) {
        Score static_eval = eval(board);
        if (static_eval >= beta)
            return static_eval;
        if (static_eval > alpha) {
            alpha = static_eval;
            tt_flag = TT_EXACT;
        }
        best_val = static_eval;
    }
    
    Move_Generator mg(board);
    set_movescores(board, mg, stack, tt_move_id);

    int legal_moves = 0;
    U8 best_move_id = 255;
    for (size_t i = 0; i < mg.movecount; i++) {
        Move& m = mg.next_move(i);
        if (!do_move(board, stack, m)) {
            undo_move(board, stack, m);
            continue;
        }
        legal_moves++;
        if ((best_val > -MIN_WINNING_SCORE) && (!(m.is_capture() || m.is_promo()) || (m.score < KILLER_ORDERING_VAL-1))) {
            undo_move(board, stack, m);
            continue;
        }
        update_stack(board, stack+1);
        if (is_pv)
            (stack+1)->pv.clear();

        Score val = -q_search<node_type>(board, stack+1, -beta, -alpha);
        undo_move(board, stack, m);
        
        if (search_cancelled)
            break;
        if (val > best_val) {
            best_val = val;
            if (is_pv)
                stack->pv.update(m, &(stack+1)->pv);

            if (val > alpha) {
                alpha = val;
                best_move_id = m.id;
                tt_flag = TT_EXACT;
                if (val >= beta) {
                    tt_flag = TT_LOWERBOUND;
                    break;
                }
            }
        }
    }

    if (legal_moves == 0) {
        if (flag_in_check)
            return -MAX_SCORE + stack->ply;
		else
            return 0;
    }

    if (!search_cancelled) {
        assert(alpha > -INF_SCORE);
        tt.store(board.bbs.hash_key, best_val, 0, stack->ply, best_move_id, tt_flag);
    }

    return best_val;
}

void Engine::extend_pv(Board& board, PV_Moves& pv) {
    assert(pv.movecount == 1);
    BB_State_Info state = board.bbs.state_info();
    Move_Generator mg(board);
    size_t i = 0;
    for (; i < mg.movecount; i++)
        if ((mg[i] == pv.moves[0]) && (mg[i].id == pv.moves[0].id)) {
            board.move(mg[i]);
            break;
        }
    
    if (i == mg.movecount)
        return;

    if (board.is_draw()) {
        board.undo(mg[i], state);
        return;
    }

    TT_Entry& tt_entry = tt.at(board.bbs.hash_key);
    if (tt_entry.hash == board.bbs.hash_key) {
        Move_Generator mg2(board);
        for (size_t j = 0; j < mg2.movecount; j++)
            if (mg2[j].id == tt_entry.best_move_id) {
                BB_State_Info state2 = board.bbs.state_info();
                board.move(mg2[j]);
                bool in_check = Move_Generator::is_attacked(board, board.stm(), board.bbs.king_sq(!board.stm()));
                board.undo(mg2[j], state2);
                if (!in_check)
                    pv.push_back(mg2[j]);
                break;
            }
    }
    board.undo(mg[i], state);
}