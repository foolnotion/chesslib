#ifndef CHESSLIB_CORE_TYPES_HPP
#define CHESSLIB_CORE_TYPES_HPP

#include <array>
#include <cctype>
#include <cstdint>
#include <magic_enum/magic_enum.hpp>
#include <magic_enum/magic_enum_utility.hpp>
#include <magic_enum/magic_enum_flags.hpp>
#include <ankerl/unordered_dense.h>

#include "chesslib/core/static_vector.hpp"

namespace chesslib {
// signed types
using i8 = std::int8_t;
using i16 = std::int16_t;
using i32 = std::int32_t;
using i64 = std::int64_t;

// unsigned types
using u8  = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

// hash type (as used by e.g. zobrist hashing)
using hash = u64;

// use a bit-field struct to encode a chess move
struct move {
    u8 source_square : 7;
    u8 target_square : 7;
    u8 promotion     : 3;
    u8 capture       : 1;
    u8 double_pawn   : 1;
    u8 enpassant     : 1;
    u8 castling      : 1;
};

// A fixed-capacity vector holding the moves of one position, with inline
// element storage (no heap allocation for the moves). 256 exceeds the 218 legal
// moves of any reachable position; a position that needs more entries (only
// possible for illegal, hand-written FENs) makes move generation throw
// std::length_error (reporting which may allocate) instead of growing or
// truncating.
static constexpr std::size_t move_list_capacity{256};
using move_list = static_vector<move, move_list_capacity>;

// pieces
enum class piece : u8 {
    pawn = 0, knight, bishop, rook, queen, king, none
};

template<piece... P>
constexpr auto is(piece p) { return ((p == P) || ...); }

static constexpr auto char2piece(char c) {
    switch(c) {
        case 'k': return piece::king;
        case 'q': return piece::queen;
        case 'r': return piece::rook;
        case 'b': return piece::bishop;
        case 'n': return piece::knight;
        case 'p': return piece::pawn;
        default:  return piece::none;
    }
}

// colors
enum class color : u8 {
    white, black, none
};

// squares
enum square : u8 {
    a1 =   0, b1, c1, d1, e1, f1, g1, h1, // 1st row
    a2 =  16, b2, c2, d2, e2, f2, g2, h2, // 2nd row
    a3 =  32, b3, c3, d3, e3, f3, g3, h3, // 3rd row
    a4 =  48, b4, c4, d4, e4, f4, g4, h4, // 4th row
    a5 =  64, b5, c5, d5, e5, f5, g5, h5, // 5th row
    a6 =  80, b6, c6, d6, e6, f6, g6, h6, // 6th row
    a7 =  96, b7, c7, d7, e7, f7, g7, h7, // 7th row
    a8 = 112, b8, c8, d8, e8, f8, g8, h8, // 8th row
    none
};

// valid squares
constexpr std::array<u8, 64> valid_squares = {
    a1, b1, c1, d1, e1, f1, g1, h1,
    a2, b2, c2, d2, e2, f2, g2, h2,
    a3, b3, c3, d3, e3, f3, g3, h3,
    a4, b4, c4, d4, e4, f4, g4, h4,
    a5, b5, c5, d5, e5, f5, g5, h5,
    a6, b6, c6, d6, e6, f6, g6, h6,
    a7, b7, c7, d7, e7, f7, g7, h7,
    a8, b8, c8, d8, e8, f8, g8, h8
};

// castling rights
enum class castling_rights : u8 {
    wk = 1U << 0U, // => 0001 white can castle king side
    wq = 1U << 1U, // => 0010 white can castle queen side
    bk = 1U << 2U, // => 0100 black can castle king side
    bq = 1U << 3U  // => 1000 black can castle queen side
};

// side to move
enum class side_to_move : u8 {
    white = 0, black
};

// ascii pieces for printing
static constexpr std::array piece_symbols = {
    std::array{"♙" ,"♘" ,"♗" ,"♖" ,"♕" ,"♔", " "}, // white
    std::array{"♟" ,"♞" ,"♝" ,"♜" ,"♛" ,"♚", " "}  // black
};

static constexpr std::array piece_letters = {
    std::array{'P', 'N', 'B', 'R', 'Q', 'K', ' '},
    std::array{'p', 'n', 'b', 'r', 'q', 'k', ' '}
};

template <class Key,
          class T,
          class Hash = ankerl::unordered_dense::hash<Key>,
          class KeyEqual = std::equal_to<Key>,
          class Allocator = std::allocator<std::pair<Key, T>>>
using map = ankerl::unordered_dense::map<Key, T, Hash, KeyEqual, Allocator>;

template <class Key,
          class T,
          class Hash = ankerl::unordered_dense::hash<Key>,
          class KeyEqual = std::equal_to<Key>,
          class Allocator = std::allocator<std::pair<Key, T>>>
using segmented_map = ankerl::unordered_dense::segmented_map<Key, T, Hash, KeyEqual, Allocator>;

template <class Key,
          class Hash = ankerl::unordered_dense::hash<Key>,
          class KeyEqual = std::equal_to<Key>,
          class Allocator = std::allocator<Key>>
using set = ankerl::unordered_dense::set<Key, Hash, KeyEqual, Allocator>;

template <class Key,
          class Hash = ankerl::unordered_dense::hash<Key>,
          class KeyEqual = std::equal_to<Key>,
          class Allocator = std::allocator<Key>>
using segmented_set = ankerl::unordered_dense::segmented_set<Key, Hash, KeyEqual, Allocator>;

} // namespace chesslib

// specializations for the magic_enum library
template<>
struct magic_enum::customize::enum_range<chesslib::castling_rights> {
    static constexpr bool is_flags = true;
};

#endif
