#ifndef CHESSLIB_BOARD_0X88_HPP
#define CHESSLIB_BOARD_0X88_HPP

#include <array>
#include <utility>

#include "chesslib/chesslib_export.hpp"
#include "chesslib/core/zobrist.hpp"
#include "chesslib/util/fen.hpp"
#include "encoding.hpp"

namespace me = magic_enum;

namespace chesslib
{

using namespace encoding;

struct board_state
{
    side_to_move side {side_to_move::white};
    castling_rights castling {0b1111};
    square enpassant {square::none};
    square white_king {square::e1};
    square black_king {square::e8};
    u8 halfmove_clock {0};
    u16 fullmove_number {1};

    auto operator==(board_state const& s) const -> bool
    {
        return std::tie(side,
                        castling,
                        enpassant,
                        white_king,
                        black_king,
                        halfmove_clock,
                        fullmove_number)
            == std::tie(s.side,
                        s.castling,
                        s.enpassant,
                        s.white_king,
                        s.black_king,
                        s.halfmove_clock,
                        s.fullmove_number);
    }
};

class board
{
    template<piece P>
    static constexpr bool is_sliding_v =
        (is<piece::bishop, piece::rook, piece::queen>(P));

    template<piece... Pieces>
        requires(is_sliding_v<Pieces> && ...) || (!is_sliding_v<Pieces> && ...)
    static auto attacked_by(auto const& offsets, int square_idx, side_to_move side, auto const& at)
        -> bool
    {
        if (!coord::valid(square_idx)) {
            return false;
        }
        auto const c = static_cast<color>(side);

        for (auto const i : offsets) {
            if constexpr ((is_sliding_v<Pieces> && ...)) {
                for (auto j = square_idx + i; coord::valid(j); j += i) {
                    auto const [p, occupant] = at(j);
                    if (p == piece::none) {
                        continue;
                    }
                    if (!(c == occupant && is<Pieces...>(p))) {
                        break;
                    }
                    return true;
                }
            } else {
                if (auto j = square_idx + i; coord::valid(j)) {
                    auto const [p, occupant] = at(j);
                    if (!(c == occupant && is<Pieces...>(p))) {
                        continue;
                    }
                    return true;
                }
            }
        }
        return false;
    }

    // Use either the real occupancy or the three changed squares of an EP capture.
    static auto is_attacked_with(int i, side_to_move s, auto const& at) -> bool
    {
        using enum piece;
        auto const pawn_capture_offsets = s == side_to_move::white
            ? std::array {coord::sw, coord::se}
            : std::array {coord::nw, coord::ne};
        return attacked_by<pawn>(pawn_capture_offsets, i, s, at)
            || attacked_by<knight>(knight_offsets, i, s, at)
            || attacked_by<bishop, queen>(bishop_offsets, i, s, at)
            || attacked_by<rook, queen>(rook_offsets, i, s, at)
            || attacked_by<king>(king_offsets, i, s, at);
    }

    // private state
    board_state state_;

  public:
    static constexpr std::array pawn_offsets {+15, +16, +17, +32};
    static constexpr std::array knight_offsets {
        -33, -31, -18, -14, +14, +18, +31, +33};
    static constexpr std::array bishop_offsets {-17, -15, +15, +17};
    static constexpr std::array rook_offsets {-16, -1, +1, +16};
    static constexpr std::array queen_offsets {
        -17, -16, -15, -1, +1, +15, +16, +17};
    static constexpr std::array king_offsets {
        -17, -16, -15, -1, +1, +15, +16, +17};

    board() { hash_ = zobrist::hasher::recompute(*this); }

    explicit board(std::string_view fen) { *this = fen::read_or_throw(fen); }

    auto operator==(board const& b) const -> bool
    {
        return state_ == b.state_ && pieces_ == b.pieces_
            && colors_ == b.colors_ && hash_ == b.hash_;
    }

    auto reset() -> void
    {
        pieces_ = encoding::default_pieces();
        colors_ = encoding::default_colors();
        state_ = board_state {};
        hash_ = zobrist::hasher::recompute(*this);
    }

    auto clear() -> void
    {
        for (auto i = 0UL; i < encoding::length; ++i) {
            pieces_[i] = piece::none;
            colors_[i] = color::none;
        }
        state_ = board_state {
            .side = side_to_move::white,
            .castling = static_cast<castling_rights>(0),
            .enpassant = square::none,
            .white_king = square::none,
            .black_king = square::none,
            .halfmove_clock = 0,
            .fullmove_number = 1,
        };
        hash_ = zobrist::hasher::recompute(*this);
    }

    auto is_attacked(int i, side_to_move s) const -> bool
    {
        return is_attacked_with(i, s, [this](int j) { return (*this)[j]; });
    }

    auto is_attacked(square sq, side_to_move s) const -> bool
    {
        return is_attacked(me::enum_integer(sq), s);
    }

    // Is the king of side s currently in check (or in an adjacent-kings
    // position)?
    auto is_king_in_check(side_to_move s) const -> bool
    {
        auto const [a, b] = coord::file_rank(state_.white_king);
        auto const [c, d] = coord::file_rank(state_.black_king);
        // Adjacent kings constitute an illegal position. Returning true here
        // causes move_maker::check() to reject any move that would bring the
        // kings within one square of each other — correct behaviour, since such
        // a position can never arise from legal play.
        if (std::abs(a - c) <= 1 && std::abs(b - d) <= 1) {
            return true;
        }
        return s == side_to_move::white
            ? is_attacked(state_.white_king, side_to_move::black)
            : is_attacked(state_.black_king, side_to_move::white);
    }

    // Is the side to move's king currently in check?
    auto is_king_in_check() const -> bool
    {
        return is_king_in_check(state_.side);
    }

    auto operator[](int i) const -> std::tuple<piece, color>
    {
        return {pieces_[static_cast<size_t>(i)],
                colors_[static_cast<size_t>(i)]};
    }

    auto operator[](square sq) const -> std::tuple<piece, color>
    {
        return (*this)[me::enum_integer(sq)];
    }

    auto piece_at(int sq) const -> piece
    {
        return pieces_[static_cast<size_t>(sq)];
    }
    auto color_at(int sq) const -> color
    {
        return colors_[static_cast<size_t>(sq)];
    }
    auto piece_at(square sq) const -> piece
    {
        return piece_at(me::enum_integer(sq));
    }
    auto color_at(square sq) const -> color
    {
        return color_at(me::enum_integer(sq));
    }

    auto import_fen(std::string_view fen) -> void
    {
        *this = fen::read_or_throw(fen);
    }
    auto export_fen() const -> std::string { return fen::write(*this); }

    auto state() const -> board_state const& { return state_; }
    auto side() const -> side_to_move { return state_.side; }
    auto enpassant() const -> square { return state_.enpassant; }
    // Returns true only if a pawn can capture en passant and leave its king out of check.
    // When setting state manually, use square::none or an empty target square:
    // with White to move, rank 6 with a black pawn on rank 5 of the same file;
    // with Black to move, rank 3 with a white pawn on rank 4 of the same file.
    // Such a target is valid even if no pawn can capture it; only a legal capture affects position identity.
    CHESSLIB_EXPORT auto has_legal_enpassant() const -> bool;
    auto castling() const -> castling_rights { return state_.castling; }

    auto white_to_move() const -> bool
    {
        return state_.side == side_to_move::white;
    }
    auto black_to_move() const -> bool
    {
        return state_.side == side_to_move::black;
    }

    // Low-level mutation used by move_maker. No invariant checking; caller is
    // responsible.
    auto place(square sq, piece p, color c) -> void
    {
        auto const i = static_cast<size_t>(me::enum_integer(sq));
        pieces_[i] = p;
        colors_[i] = c;
    }
    auto remove(square sq) -> void
    {
        auto const i = static_cast<size_t>(me::enum_integer(sq));
        pieces_[i] = piece::none;
        colors_[i] = color::none;
    }
    auto move_piece(square src, square tgt) -> void
    {
        auto const s = static_cast<size_t>(me::enum_integer(src));
        auto const t = static_cast<size_t>(me::enum_integer(tgt));
        pieces_[t] = std::exchange(pieces_[s], piece::none);
        colors_[t] = std::exchange(colors_[s], color::none);
    }
    auto swap_squares(square a, square b) -> void
    {
        auto const ai = static_cast<size_t>(me::enum_integer(a));
        auto const bi = static_cast<size_t>(me::enum_integer(b));
        std::swap(pieces_[ai], pieces_[bi]);
        std::swap(colors_[ai], colors_[bi]);
    }
    auto set_state(board_state const& s) -> void { state_ = s; }
    auto hash() const -> u64 { return hash_; }
    auto set_hash(u64 h) -> void { hash_ = h; }

    // printing functions
    CHESSLIB_EXPORT auto print(std::string indent = "") const -> void;

    // debugging functions
    CHESSLIB_EXPORT static auto diff(board const& a, board const& b) -> void;

  private:
    std::array<piece, encoding::length> pieces_ {encoding::default_pieces()};
    std::array<color, encoding::length> colors_ {encoding::default_colors()};
    u64 hash_ {0};

    friend struct move_generator;
    friend struct zobrist::hasher;
    friend auto fen::read(std::string_view fen)
        -> tl::expected<board, fen::parse_error>;
    friend auto fen::write(board const& b) -> std::string;
};  // board

// Position identity for repetition: ignore move counters and uncapturable EP targets.
CHESSLIB_EXPORT auto same_position(board const& a, board const& b) -> bool;

struct move_maker
{
    explicit move_maker(board& b, move m)
        : board_ {b}
        , state_ {board_.state()}
        , move_ {m}
    {
    }

    CHESSLIB_EXPORT auto make() -> void;
    CHESSLIB_EXPORT auto undo() -> void;
    CHESSLIB_EXPORT auto check() -> bool;
    auto captured() const -> piece { return std::get<1>(capture_info_); }

  private:
    board& board_;
    board_state state_;
    hash hash_ {};
    move move_;
    std::tuple<u8, piece, color> capture_info_ {
        square::none, piece::none, color::none};
};

}  // namespace chesslib

#endif
