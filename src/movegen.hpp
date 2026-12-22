#pragma once

#include "board.hpp"
#include "move.hpp"

#include <array>
#include <cstdint>
#include <vector>

const int MAX_MOVES = 218;

template <ePieceType pt>
class Magic_Table {
private:
    static_assert(pt == BISHOP || pt == ROOK);
    static const size_t num_attacks = pt == BISHOP ? 512 : 4096;
    BB64 attacks[num_attacks];
    BB64 mask;
    U64 magic;
    int shift;

    static BB64 rel_occupancy_bits(eSquare s);
    static BB64 attack_bb(eSquare s, BB64 occupied);
    static BB64 blocker_index_mask(BB64 occupancy_bits, int blocker_index);

    size_t blockers_to_index(BB64 blockers);

public:
    Magic_Table() : attacks{}, mask(0), magic(0), shift(0) {}
    
    void init(eSquare s);
    BB64 moves(BB64 occupied) {
        return attacks[blockers_to_index(occupied & mask)];
    }
};

extern std::array<Magic_Table<BISHOP>, 64> bishop_magics;
extern std::array<Magic_Table<ROOK>, 64> rook_magics;

constexpr std::array<BB64, 64> init_knight_moves() {
    std::array<BB64, 64> result;
    for (int s = 0; s < NULL_SQUARE; s++) {
        BB64 knight = BB64(eSquare(s));
        BB64 valid_moves = knight.shift<NORTH, 2>().shift<EAST>();
        valid_moves |= knight.shift<NORTH, 2>().shift<WEST>();

        valid_moves |= knight.shift<SOUTH, 2>().shift<EAST>();
        valid_moves |= knight.shift<SOUTH, 2>().shift<WEST>();

        valid_moves |= knight.shift<EAST, 2>().shift<NORTH>();
        valid_moves |= knight.shift<EAST, 2>().shift<SOUTH>();
        
        valid_moves |= knight.shift<WEST, 2>().shift<NORTH>();
        valid_moves |= knight.shift<WEST, 2>().shift<SOUTH>();

        result[s] = valid_moves;
    }
    return result;
}

constexpr std::array<BB64, 64> init_king_moves() {
    std::array<BB64, 64> result;
    for (int s = 0; s < NULL_SQUARE; s++) {
        BB64 king = BB64(eSquare(s));
        BB64 valid_moves = king.shift<NORTH>();
        valid_moves |= king.shift<NORTHEAST>();
        valid_moves |= king.shift<EAST>();
        valid_moves |= king.shift<SOUTHEAST>();
        valid_moves |= king.shift<SOUTH>();
        valid_moves |= king.shift<SOUTHWEST>();
        valid_moves |= king.shift<WEST>();
        valid_moves |= king.shift<NORTHWEST>();
        result[s] = valid_moves;
    }
    return result;
}

constexpr std::array<BB64, 64> knight_moves = init_knight_moves();
constexpr std::array<BB64, 64> king_moves = init_king_moves();


class Move_Generator {
public:
    std::array<Move, MAX_MOVES> movelist;
    U8 movecount = 0;

    Move_Generator(const Board& board) : movecount(0), board(board), bbs(board.bbs) {
        if (board.stm() == WHITE)
            gen_moves<WHITE>();
        else
            gen_moves<BLACK>();
    }

    Move& next_move(int start) {
        int move_index = start;
        int best_score = movelist[move_index].score;

        for (size_t i = move_index+1; i < movecount; i++) {
            if (movelist[i].score > best_score) {
                best_score = movelist[i].score;
                move_index = i;
            }
        }

        std::swap(movelist[start], movelist[move_index]);
        return movelist[start];
    }

    Move& next_move(int start, Score (&root_movescores)[MAX_MOVES]) {
        int move_index = start;
        int best_score = movelist[move_index].score + root_movescores[movelist[move_index].id];

        for (size_t i = move_index+1; i < movecount; i++) {
            if (movelist[i].score + root_movescores[movelist[i].id] > best_score) {
                best_score = movelist[i].score + root_movescores[movelist[i].id];
                move_index = i;
            }
        }

        std::swap(movelist[start], movelist[move_index]);
        return movelist[start];
    }

    constexpr Move& operator[](U8 index) {
        assert(index < movecount);
        return movelist[index];
    }

    static bool is_attacked(const Board& board, eColor attackers, BB64 bb);
    static BB64 attacks(const Board& board, eColor attackers);
    static BB64 attacks_to(const BB64 pieces[NUM_COLORS][NUM_PIECE_TYPES], BB64 occupied, eSquare s);
    static BB64 attacks_to(const BB64 pieces[NUM_PIECE_TYPES], BB64 occupied, BB64 attacked, eColor attackers);
    
    static inline BB64 knight_attacks(eSquare knight) {
        return knight_moves[knight];
    }
    static inline BB64 bishop_attacks(eSquare bishop, BB64 occupied) {
        return bishop_magics[bishop].moves(occupied);
    }
    static inline BB64 rook_attacks(eSquare rook, BB64 occupied) {
        return rook_magics[rook].moves(occupied);
    }
    static inline BB64 queen_attacks(eSquare queen, BB64 occupied) {
        return bishop_magics[queen].moves(occupied) | rook_magics[queen].moves(occupied);
    }
    static inline BB64 king_attacks(eSquare king) {
        return king_moves[king];
    }
    static inline BB64 piece_attacks(eSquare s, ePieceType pt, BB64 occupied) {
        switch (pt) {
            case KNIGHT:
                return knight_attacks(s);
            case BISHOP:
                return bishop_attacks(s, occupied);
            case ROOK:
                return rook_attacks(s, occupied);
            case QUEEN:
                return queen_attacks(s, occupied);
            default:
                assert(false);
        }
    }

    template <eColor C>
    static BB64 pawn_attacks(BB64 pawns);
    static BB64 knight_attacks(BB64 knights);
    static BB64 bishop_attacks(BB64 bishops, BB64 occupied);
    static BB64 rook_attacks(BB64 rooks, BB64 occupied);
    static BB64 queen_attacks(BB64 queens, BB64 occupied);
    static BB64 king_attacks(BB64 kings);


private:
    const Board& board;
    const Bitboards& bbs;

    template<eColor C>
    void gen_moves();

    void write_moves(ePieceType piece_from, ePieceType piece_to, eSquare from, BB64 to, eSpecialMoveFlags flag);

    template<eColor C>
    void gen_pawn_moves();

    void gen_bishop_moves();
    void gen_knight_moves();
    void gen_rook_moves();
    void gen_queen_moves();
    void gen_king_moves();

    template<Direction D>
    static BB64 sliding_threats(BB64 pieces, const Board& board, eColor color);

};

void init_magics();