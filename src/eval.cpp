#include "eval.hpp"

#include "movegen.hpp"

constexpr BB64 big_center = BB64(C3) | D3 | E3 | F3
                          | C4 | D4 | E4 | F4
                          | C5 | D5 | E5 | F5
                          | C6 | D6 | E6 | F6;

constexpr BB64 small_center = BB64(D4) | E4 | D5 | E5;

constexpr BB64 edges = ROWS[0] | ROWS[7] | COLS[0] | COLS[7];

constexpr Score mid_king_safety_table[64] {
     8,  8,  5,  2,  2,  5,  8,  8,
     4,  3,  0,  0,  0,  0,  3,  4,
     0,  0, -3, -3, -3, -3,  0,  0,
    -3, -5, -5, -5, -5, -5, -5, -3,
    -5, -5, -6, -7, -7, -6, -5, -5,
    -7, -7, -7, -7, -7, -7, -7, -7,
    -8, -8, -8, -8, -8, -8, -8, -8,
    -8, -8, -8, -8, -8, -8, -8, -8,
};

constexpr Score end_king_safety_table[64] {
    -8, -7, -6, -5, -5, -6, -7, -8,
    -7, -6, -4, -3, -3, -4, -6, -7,
    -6, -4, -2, -1, -1, -2, -4, -6,
    -5, -3, -1,  0,  0, -1, -3, -5,
    -5, -3, -1,  0,  0, -1, -3, -5,
    -6, -4, -2, -1, -1, -2, -4, -6,
    -7, -6, -4, -3, -3, -4, -6, -7,
    -8, -7, -6, -5, -5, -6, -7, -8,
};

constexpr Score attacking_king_table[100] = {
    0,  0,   1,   2,   3,   5,   7,   9,  12,  15,
  18,  22,  26,  30,  35,  39,  44,  50,  56,  62,
  68,  75,  82,  85,  89,  97, 105, 113, 122, 131,
 140, 150, 169, 180, 191, 202, 213, 225, 237, 248,
 260, 272, 283, 295, 307, 319, 330, 342, 354, 366,
 377, 389, 401, 412, 424, 436, 448, 459, 471, 483,
 494, 500, 500, 500, 500, 500, 500, 500, 500, 500,
 500, 500, 500, 500, 500, 500, 500, 500, 500, 500,
 500, 500, 500, 500, 500, 500, 500, 500, 500, 500,
 500, 500, 500, 500, 500, 500, 500, 500, 500, 500
};

class Eval_Data {
    const Board& board;
    BB64 pawn_control[NUM_COLORS]{};
    BB64 king_zone[NUM_COLORS]{};
    BB64 attacking[NUM_COLORS]{};
    Score final_scores[NUM_COLORS]{};
    Score endgame_scores[NUM_COLORS]{};
    Score midgame_scores[NUM_COLORS]{};
    Score threat_scores[NUM_COLORS]{};
    Score king_attacker_weight[NUM_COLORS]{};
    U8 king_attacker_count[NUM_COLORS]{};

public:
    Eval_Data(const Board& board) : board(board) {}
    
    Score eval_all();

private:
    template <eColor C>
    void init();
    template <eColor C>
    void pawn_eval();
    template <eColor C>
    void piece_eval();
    template <eColor C>
    void king_eval();
    template <eColor C>
    void threat_score(ePieceType pt, BB64 attacks);
    template <eColor C>
    void king_attack_score(ePieceType pt, BB64 attacks);
    template <eColor C>
    Score hanging_pieces_penalty();
    template <eColor C>
    Score king_shield();

    int game_phase();
};

Score Eval_Data::eval_all() {
    init<WHITE>();
    init<BLACK>();

    pawn_eval<WHITE>();
    pawn_eval<BLACK>();

    piece_eval<WHITE>();
    piece_eval<BLACK>();

    king_eval<WHITE>();
    king_eval<BLACK>();

    Score result = board.bbs.material[WHITE] - board.bbs.material[BLACK];

    midgame_scores[WHITE] += (board.bbs[WHITE] & small_center).bitcount() * 10 + (board.bbs[WHITE] & big_center).bitcount() * 5;
    midgame_scores[BLACK] += (board.bbs[BLACK] & small_center).bitcount() * 10 + (board.bbs[BLACK] & big_center).bitcount() * 5;

    result += (threat_scores[WHITE] - threat_scores[BLACK]) / 100;
    result += hanging_pieces_penalty<WHITE>() - hanging_pieces_penalty<BLACK>();

    int phase = std::min(24, game_phase());
    int midgame_weight = phase;
    int endgame_weight = 24 - phase;

    Score midgame_score = midgame_scores[WHITE] - midgame_scores[BLACK];
    Score endgame_score = endgame_scores[WHITE] - endgame_scores[BLACK];

    result += ((midgame_score * midgame_weight) + (endgame_score * endgame_weight)) / 24;
    result += final_scores[WHITE] - final_scores[BLACK];

    if (!board.bbs.has_mating_material(WHITE))
        result = std::min(0, result);
    if (!board.bbs.has_mating_material(BLACK))
        result = std::max(0, result);

    if (board.stm() == BLACK)
        result = -result;
    return result;
}

int Eval_Data::game_phase() {
    return board.bbs.piece_counts[WHITE][BISHOP] + board.bbs.piece_counts[WHITE][KNIGHT] + 2*board.bbs.piece_counts[WHITE][ROOK] + 4*board.bbs.piece_counts[WHITE][QUEEN]
         + board.bbs.piece_counts[BLACK][BISHOP] + board.bbs.piece_counts[BLACK][KNIGHT] + 2*board.bbs.piece_counts[BLACK][ROOK] + 4*board.bbs.piece_counts[BLACK][QUEEN];
}

template <eColor C>
void Eval_Data::init() {
    pawn_control[C] = Move_Generator::pawn_attacks<C>(board.bbs[C, PAWN]);
    king_zone[C] = Move_Generator::king_attacks(board.bbs[C, KING]);
    attacking[C] = pawn_control[C] | king_zone[C];
    if (relative_row<C>(square_row(board.bbs.king_sq(C))) == 0)
        king_zone[C] |= king_zone[C].shift<dir_forward<C>()>();
}

template <eColor C>
void Eval_Data::pawn_eval() {
    constexpr Direction forward = dir_forward<C>();
    BB64 our_pawns = board.bbs[C, PAWN];
    BB64 opp_pawns = board.bbs[!C, PAWN];
    BB64 passed = opp_pawns.shift<!forward>().template smear<!forward>();
    passed = ~(passed | passed.shift<EAST>() | passed.shift<WEST>());

    midgame_scores[C] += pawn_control[C].bitcount() * 4;
    endgame_scores[C] += pawn_control[C].bitcount() * 4;

    threat_score<C>(PAWN, pawn_control[C]);

    while (our_pawns) {
        eSquare s = our_pawns.pop();
        U8 row = relative_row<C>(square_row(s));
        if ((COLS[square_col(s)] & pawn_control[C]).empty())
            final_scores[C] -= big_center.filled(s) ? 8 : 6;
        if (passed.filled(s))
            endgame_scores[C] += row * row * 4;
        else if (row > 3)
            endgame_scores[C] += (row - 3) * 5;
    }
}

template <eColor C>
void Eval_Data::piece_eval() {
    constexpr Score midgame_control_value[NUM_PIECE_TYPES] = {0, 8, 6, 3, 2, 0};
    constexpr Score endgame_control_value[NUM_PIECE_TYPES] = {0, 6, 6, 6, 4, 0};
    Score mid_control_score = 0;
    Score end_control_score = 0;
    for (ePieceType pt = KNIGHT; pt <= QUEEN; pt++) {
        BB64 pieces = board.bbs[C, pt];
        while (pieces) {
            eSquare s = pieces.pop();
            BB64 occ = board.bbs.all();
            if ((pt == BISHOP) || (pt == ROOK))
                occ ^= board.bbs[C, pt] | board.bbs[C, QUEEN];

            BB64 attacks = Move_Generator::piece_attacks(s, pt, occ);
            attacking[C] |= attacks;

            BB64 controlled_squares = attacks & ~pawn_control[!C] & ~board.bbs[C];
            Score control_count = controlled_squares.bitcount();
            mid_control_score += control_count * midgame_control_value[pt];
            end_control_score += control_count * endgame_control_value[pt];
            if (pt == ROOK)
                mid_control_score += (controlled_squares & COLS[square_col(s)]).bitcount() * midgame_control_value[pt] / 2;

            threat_score<C>(pt, attacks);
            king_attack_score<C>(pt, attacks);
        }
    }
    midgame_scores[C] += mid_control_score;
    endgame_scores[C] += end_control_score;
}

template <eColor C>
void Eval_Data::threat_score(ePieceType pt, BB64 attacks) {
    BB64 threatening = attacks & board.bbs[!C];
    while (threatening) {
        ePieceType threat_pt = board.bbs.piece_at(threatening.pop()).pt;
        threat_scores[C] += 1000 + (mat_val(threat_pt) - mat_val(pt));
    }
}

template <eColor C>
void Eval_Data::king_attack_score(ePieceType pt, BB64 attacks) {
    constexpr Score king_attack_value[NUM_PIECE_TYPES] = {0, 2, 2, 3, 4, 0};
    BB64 king_zone_attacks = king_zone[!C] & attacks;
    if (king_zone_attacks) {
        king_attacker_count[C]++;
        king_attacker_weight[C] += king_zone_attacks.bitcount() * king_attack_value[pt];
    }
}

template <eColor C>
void Eval_Data::king_eval() {
    if (C == WHITE) {
        midgame_scores[C] += mid_king_safety_table[board.bbs.king_sq(C)] * 2;
        endgame_scores[C] += end_king_safety_table[board.bbs.king_sq(C)];
    }
    else {
        midgame_scores[C] += mid_king_safety_table[63 - board.bbs.king_sq(C)] * 2;
        endgame_scores[C] += end_king_safety_table[63 - board.bbs.king_sq(C)];
    }
    midgame_scores[C] += king_shield<C>();
    
    if (board.bbs.piece_counts[C][QUEEN])
        king_attacker_weight[C] = king_attacker_weight[C] * 3 / 2;

    king_attacker_weight[C] = std::clamp(king_attacker_weight[C], 0, 99);
    
    if (king_attacker_count[C] > (1 - board.bbs.piece_counts[C][QUEEN]))
        final_scores[C] += attacking_king_table[king_attacker_weight[C]] / 2;
}

template <eColor C>
Score Eval_Data::king_shield() {
    constexpr Score shield_1 = 16;
    constexpr Score shield_2 = 12;
    constexpr Score open_file[8] = {14, 14, 12, 0, 0, 12, 14, 14};

    constexpr BB64 row_1 = ROWS[relative_row<C>(1)];
    constexpr BB64 row_2 = ROWS[relative_row<C>(2)];
    constexpr BB64 kside = COLS[FILE_F] | COLS[FILE_G] | COLS[FILE_H];
    constexpr BB64 qside = COLS[FILE_A] | COLS[FILE_B] | COLS[FILE_C];

    eSquare king_sq = board.bbs.king_sq(C);
    U8 king_file = square_col(king_sq);
    BB64 pawns = board.bbs[C, PAWN];
    Score result = 0;
    if (relative_row<C>(square_row(king_sq)) == 0) {
        if (king_file > FILE_F) {
            result += (pawns & row_1 & kside).bitcount() * shield_1;
            result += (pawns & row_2 & kside).bitcount() * shield_2;
            for (int col = FILE_H; col >= FILE_F; col--)
                if ((pawns & COLS[col] & (row_1 | row_2)).empty())
                    result -= open_file[col];
        }
        else if (king_file < FILE_D) {
            result += (pawns & row_1 & qside).bitcount() * shield_1;
            result += (pawns & row_2 & qside).bitcount() * shield_2;
            for (int col = FILE_A; col <= FILE_C; col++)
                if ((pawns & COLS[col] & (row_1 | row_2)).empty())
                    result -= open_file[col];
        }
    }
    return result * board.non_pawn_mat(!C) / (starting_material - 8*mat_val(PAWN));
}

template <eColor C>
Score Eval_Data::hanging_pieces_penalty() {
    BB64 hanging = (attacking[!C] & ~attacking[C]) & board.bbs[C];

    Score scalar = (board.stm() == C) ? (hanging.bitcount() > 1 ? 8 : 16) : 4;

    Score result = 0;
    while (hanging) {
        eSquare s = hanging.pop();
        Piece p = board.bbs.piece_at(s);
        result -= p.value() / scalar;
    }
    return result;
}

Score eval(const Board& board) {
    return Eval_Data(board).eval_all();
}