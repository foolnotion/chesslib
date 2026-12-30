#include <cctype>
#include <optional>
#include <string>
#include <string_view>

#include <tl/expected.hpp>

#include "chesslib/board/board.hpp"
#include "chesslib/board/encoding.hpp"
#include "chesslib/board/move_generator.hpp"
#include "chesslib/core/scope_exit.hpp"
#include "chesslib/core/types.hpp"
#include "chesslib/util/san.hpp"

namespace chesslib::san {

using namespace encoding;

namespace {

constexpr auto piece_letter(piece p) -> char {
    constexpr char letters[] = {'P', 'N', 'B', 'R', 'Q', 'K', '?'};
    return letters[static_cast<int>(p)];
}

constexpr auto ascii_upper(char c) -> char {
    return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
}

constexpr auto char_to_piece(char c) -> piece {
    switch (ascii_upper(c)) {
        case 'N': return piece::knight;
        case 'B': return piece::bishop;
        case 'R': return piece::rook;
        case 'Q': return piece::queen;
        case 'K': return piece::king;
        default:  return piece::none;
    }
}

static_assert(char_to_piece('N') == piece::knight && char_to_piece('n') == piece::knight);
static_assert(char_to_piece('K') == piece::king && char_to_piece('k') == piece::king);
static_assert(char_to_piece('P') == piece::none && char_to_piece('x') == piece::none);
static_assert(char_to_piece(static_cast<char>(0xE9)) == piece::none);

constexpr auto is_promo_letter(char c) -> bool {
    return c == 'Q' || c == 'R' || c == 'B' || c == 'N';
}

constexpr auto is_rank_digit(char c) -> bool { return c >= '1' && c <= '8'; }
constexpr auto is_file_letter(char c) -> bool { return c >= 'a' && c <= 'h'; }

auto has_any_legal_move(board const& b) -> bool {
    auto& mutable_board = const_cast<board&>(b);
    move_list pseudo;
    move_generator{mutable_board}.moves(pseudo);
    for (auto const& candidate : pseudo) {
        auto const moving_piece = b.piece_at(candidate.source_square);
        if (detail::is_move_legal(mutable_board, candidate, moving_piece)) {
            return true;
        }
    }
    return false;
}

struct disambiguation_info {
    bool any_ambig{false};
    bool same_file{false};
    bool same_rank{false};
};

auto disambiguation_flags(board& b, move current, piece p) -> disambiguation_info {
    disambiguation_info info;

    auto const candidates = detail::enumerate_candidates(
        b, p, static_cast<int>(current.target_square), 0, -1, -1);

    for (auto const& candidate : candidates) {
        if (candidate.source_square == current.source_square) { continue; }
        if (!detail::is_move_legal(b, candidate, p)) { continue; }

        info.any_ambig = true;
        if (coord::file(candidate.source_square) == coord::file(current.source_square)) { info.same_file = true; }
        if (coord::rank(candidate.source_square) == coord::rank(current.source_square)) { info.same_rank = true; }
        if (info.same_file && info.same_rank) { break; }
    }

    return info;
}

auto find_san_move(board const& b, auto&& predicate) -> tl::expected<move, error> {
    auto& mutable_board = const_cast<board&>(b);
    move_list pseudo;
    move_generator{mutable_board}.moves(pseudo);

    move const* found = nullptr;
    for (auto const& candidate : pseudo) {
        if (!predicate(candidate)) { continue; }
        auto const moving_piece = b.piece_at(candidate.source_square);
        if (!detail::is_move_legal(mutable_board, candidate, moving_piece)) { continue; }
        if (found != nullptr) {
            return tl::unexpected{error::ambiguous};
        }
        found = &candidate;
    }

    if (found == nullptr) {
        return tl::unexpected{error::no_matching_move};
    }
    return *found;
}

auto find_san_move_targeted(board& b, piece p, int tgt_sq, u8 promo,
                            int disambig_file, int disambig_rank) -> tl::expected<move, error>
{
    auto candidates = detail::enumerate_candidates(b, p, tgt_sq, promo,
                                                   disambig_file, disambig_rank);

    move const* found = nullptr;
    for (int i = 0; i < candidates.size(); ++i) {
        if (!detail::is_move_legal(b, candidates[i], p)) { continue; }
        if (found != nullptr) { return tl::unexpected{error::ambiguous}; }
        found = &candidates[i];
    }

    return found ? tl::expected<move, error>{*found} : tl::unexpected{error::no_matching_move};
}

// RAII lightweight mutation/restoration for non-king, non-castling moves.
// Does not touch board::state() or board::hash().
struct lightweight_move_guard {
    board& b;
    square src;
    square tgt;
    piece moving_piece;
    color mover_color;
    bool is_promotion;
    square capture_sq{square::none};
    piece captured_piece{piece::none};
    color captured_color{color::none};

    lightweight_move_guard(board& board_ref, move m, piece p)
        : b(board_ref)
        , src(static_cast<square>(m.source_square))
        , tgt(static_cast<square>(m.target_square))
        , moving_piece(p)
        , mover_color(board_ref.color_at(src))
        , is_promotion(m.promotion != 0)
    {
        if (m.enpassant) {
            auto const offset = b.side() == side_to_move::white ? coord::so : coord::no;
            capture_sq = static_cast<square>(me::enum_integer(b.enpassant()) + offset);
        } else if (m.capture) {
            capture_sq = tgt;
        }

        if (capture_sq != square::none) {
            captured_piece = b.piece_at(capture_sq);
            captured_color = b.color_at(capture_sq);
            b.remove(capture_sq);
        }

        b.move_piece(src, tgt);
        if (is_promotion) {
            b.place(tgt, static_cast<piece>(m.promotion), mover_color);
        }
    }

    ~lightweight_move_guard() {
        if (is_promotion) {
            b.remove(tgt);
            b.place(src, moving_piece, mover_color);
        } else {
            b.move_piece(tgt, src);
        }
        if (capture_sq != square::none) {
            b.place(capture_sq, captured_piece, captured_color);
        }
    }

    lightweight_move_guard(lightweight_move_guard const&) = delete;
    auto operator=(lightweight_move_guard const&) -> lightweight_move_guard& = delete;
};

struct parsed_canonical_san {
    bool is_castle{false};
    bool kingside{false};
    piece moving_piece{piece::pawn};
    int disambig_file{-1};
    int disambig_rank{-1};
    bool has_capture{false};
    u8 tgt_sq{0};
    u8 promo{0};
    char suffix{'\0'};
};

constexpr auto parse_canonical_syntax(std::string_view san) noexcept
    -> std::optional<parsed_canonical_san>
{
    if (san.empty()) {
        return std::nullopt;
    }

    parsed_canonical_san out;
    if (san.back() == '+' || san.back() == '#') {
        out.suffix = san.back();
        san.remove_suffix(1U);
        if (san.empty()) {
            return std::nullopt;
        }
    }

    if (san == "O-O") {
        out.is_castle = true;
        out.kingside = true;
        return out;
    }
    if (san == "O-O-O") {
        out.is_castle = true;
        out.kingside = false;
        return out;
    }

    char const front = san.front();
    if (front == 'K') {
        san.remove_prefix(1U);
        if (!san.empty() && san.front() == 'x') {
            out.has_capture = true;
            san.remove_prefix(1U);
        }
        if (san.size() != 2U || !is_file_letter(san[0]) || !is_rank_digit(san[1])) {
            return std::nullopt;
        }
        out.moving_piece = piece::king;
        out.tgt_sq = static_cast<u8>(coord::square_index(san[1] - '1', san[0] - 'a'));
        return out;
    }

    if (front == 'N' || front == 'B' || front == 'R' || front == 'Q') {
        out.moving_piece = char_to_piece(front);
        san.remove_prefix(1U);
        if (san.size() < 2U) {
            return std::nullopt;
        }
        char const dst_file = san[san.size() - 2U];
        char const dst_rank = san[san.size() - 1U];
        if (!is_file_letter(dst_file) || !is_rank_digit(dst_rank)) {
            return std::nullopt;
        }
        out.tgt_sq = static_cast<u8>(coord::square_index(dst_rank - '1', dst_file - 'a'));
        san.remove_suffix(2U);

        if (!san.empty() && san.back() == 'x') {
            out.has_capture = true;
            san.remove_suffix(1U);
        }

        if (san.empty()) {
            return out;
        }
        if (san.size() == 1U) {
            if (is_file_letter(san[0])) {
                out.disambig_file = san[0] - 'a';
                return out;
            }
            if (is_rank_digit(san[0])) {
                out.disambig_rank = san[0] - '1';
                return out;
            }
            return std::nullopt;
        }
        if (san.size() == 2U && is_file_letter(san[0]) && is_rank_digit(san[1])) {
            out.disambig_file = san[0] - 'a';
            out.disambig_rank = san[1] - '1';
            return out;
        }
        return std::nullopt;
    }

    if (san.size() >= 2U && is_file_letter(san[0]) && san[1] == 'x') {
        out.has_capture = true;
        out.disambig_file = san[0] - 'a';
        san.remove_prefix(2U);
    }

    if (san.size() < 2U || !is_file_letter(san[0]) || !is_rank_digit(san[1])) {
        return std::nullopt;
    }
    int const dst_file = san[0] - 'a';
    int const dst_rank = san[1] - '1';
    if (out.has_capture) {
        int const file_diff = out.disambig_file - dst_file;
        if (file_diff != 1 && file_diff != -1) {
            return std::nullopt;
        }
    }
    out.moving_piece = piece::pawn;
    out.tgt_sq = static_cast<u8>(coord::square_index(dst_rank, dst_file));
    san.remove_prefix(2U);

    if (dst_rank == 0 || dst_rank == 7) {
        if (san.size() != 2U || san[0] != '=' || !is_promo_letter(san[1])) {
            return std::nullopt;
        }
        out.promo = static_cast<u8>(char_to_piece(san[1]));
        return out;
    }
    if (!san.empty()) {
        return std::nullopt;
    }
    return out;
}

auto matches_minimal_disambiguation(board& b, move m, piece p, int disambig_file, int disambig_rank)
    -> bool
{
    auto const info = disambiguation_flags(b, m, p);
    if (!info.any_ambig) {
        return disambig_file < 0 && disambig_rank < 0;
    }
    if (!info.same_file) {
        return disambig_file >= 0 && disambig_rank < 0;
    }
    if (!info.same_rank) {
        return disambig_file < 0 && disambig_rank >= 0;
    }
    return disambig_file >= 0 && disambig_rank >= 0;
}

auto verify_suffix_after_make(board& b, char expected_suffix) -> bool
{
    if (!b.is_king_in_check()) {
        return expected_suffix == '\0';
    }
    if (expected_suffix == '\0') {
        return false;
    }
    bool const has_reply = has_any_legal_move(b);
    return expected_suffix == (has_reply ? '+' : '#');
}

auto verify_canonical_move_suffix(board& b, move m, char expected_suffix, bool already_gives_check)
    -> bool
{
    if (!already_gives_check) {
        return expected_suffix == '\0';
    }
    if (expected_suffix == '\0') {
        return false;
    }
    move_maker mm{b, m};
    mm.make();
    auto const undo = scope_exit{[&]() -> void { mm.undo(); }};
    bool const has_reply = has_any_legal_move(b);
    return expected_suffix == (has_reply ? '+' : '#');
}

auto from_canonical_parsed(board& b, parsed_canonical_san const& parsed)
    -> tl::expected<move, canonical_failure>
{
    if (parsed.is_castle) {
        auto resolved = detail::parse_castle_move(b, parsed.kingside);
        if (!resolved) {
            return tl::unexpected{canonical_failure{canonical_error::no_matching_move, std::nullopt}};
        }
        move_maker mm{b, *resolved};
        mm.make();
        auto const undo = scope_exit{[&]() -> void { mm.undo(); }};
        if (!verify_suffix_after_make(b, parsed.suffix)) {
            return tl::unexpected{canonical_failure{canonical_error::noncanonical, *resolved}};
        }
        return *resolved;
    }

    auto const candidates = detail::enumerate_candidates(
        b, parsed.moving_piece, parsed.tgt_sq, parsed.promo,
        parsed.disambig_file, parsed.disambig_rank);

    if (candidates.size() == 0) {
        return tl::unexpected{canonical_failure{canonical_error::no_matching_move, std::nullopt}};
    }

    if (parsed.moving_piece == piece::king && candidates.size() == 1) {
        move const m = candidates[0];
        auto const mover_side = b.side();
        move_maker mm{b, m};
        mm.make();
        auto const undo = scope_exit{[&]() -> void { mm.undo(); }};
        if (b.is_king_in_check(mover_side)) {
            return tl::unexpected{canonical_failure{canonical_error::no_matching_move, std::nullopt}};
        }
        if (static_cast<bool>(m.capture != 0) != parsed.has_capture) {
            return tl::unexpected{canonical_failure{canonical_error::noncanonical, m}};
        }
        if (!verify_suffix_after_make(b, parsed.suffix)) {
            return tl::unexpected{canonical_failure{canonical_error::noncanonical, m}};
        }
        return m;
    }

    bool const needs_disambig_check =
        parsed.moving_piece != piece::pawn &&
        parsed.moving_piece != piece::king &&
        (parsed.disambig_file >= 0 || parsed.disambig_rank >= 0);

    if (candidates.size() == 1 && !needs_disambig_check && parsed.moving_piece != piece::king) {
        move const m = candidates[0];
        bool const capture_ok = (static_cast<bool>(m.capture != 0) == parsed.has_capture);
        auto const saved_side = b.side();
        bool legal = false;
        bool gives_check = false;
        {
            lightweight_move_guard const guard{b, m, parsed.moving_piece};
            legal = !b.is_king_in_check(saved_side);
            if (legal && capture_ok) {
                auto const enemy_king = saved_side == side_to_move::white
                    ? b.state().black_king
                    : b.state().white_king;
                gives_check = b.is_attacked(enemy_king, saved_side);
            }
        }
        if (!legal) {
            return tl::unexpected{canonical_failure{canonical_error::no_matching_move, std::nullopt}};
        }
        if (!capture_ok) {
            return tl::unexpected{canonical_failure{canonical_error::noncanonical, m}};
        }
        if (!verify_canonical_move_suffix(b, m, parsed.suffix, gives_check)) {
            return tl::unexpected{canonical_failure{canonical_error::noncanonical, m}};
        }
        return m;
    }

    move const* found = nullptr;
    for (int i = 0; i < candidates.size(); ++i) {
        if (!detail::is_move_legal(b, candidates[i], parsed.moving_piece)) {
            continue;
        }
        if (found != nullptr) {
            return tl::unexpected{canonical_failure{canonical_error::ambiguous, std::nullopt}};
        }
        found = &candidates[i];
    }

    if (found == nullptr) {
        return tl::unexpected{canonical_failure{canonical_error::no_matching_move, std::nullopt}};
    }

    move const m = *found;
    if (static_cast<bool>(m.capture != 0) != parsed.has_capture) {
        return tl::unexpected{canonical_failure{canonical_error::noncanonical, m}};
    }

    if (needs_disambig_check &&
        !matches_minimal_disambiguation(b, m, parsed.moving_piece, parsed.disambig_file, parsed.disambig_rank)) {
        return tl::unexpected{canonical_failure{canonical_error::noncanonical, m}};
    }

    if (parsed.moving_piece == piece::king) {
        move_maker mm{b, m};
        mm.make();
        auto const undo = scope_exit{[&]() -> void { mm.undo(); }};
        if (!verify_suffix_after_make(b, parsed.suffix)) {
            return tl::unexpected{canonical_failure{canonical_error::noncanonical, m}};
        }
        return m;
    }

    auto const saved_side = b.side();
    bool gives_check = false;
    {
        lightweight_move_guard const guard{b, m, parsed.moving_piece};
        auto const enemy_king = saved_side == side_to_move::white
            ? b.state().black_king
            : b.state().white_king;
        gives_check = b.is_attacked(enemy_king, saved_side);
    }
    if (!verify_canonical_move_suffix(b, m, parsed.suffix, gives_check)) {
        return tl::unexpected{canonical_failure{canonical_error::noncanonical, m}};
    }

    return m;
}

} // namespace

// ---- detail implementations (exposed for san_replay) ----

namespace detail {

auto is_move_legal(board& b, move current, piece p) -> bool {
    if (p == piece::king || current.castling) {
        move_maker mm{b, current};
        return !mm.check();
    }

    auto const saved_side = b.side();
    lightweight_move_guard const guard{b, current, p};
    return !b.is_king_in_check(saved_side);
}

auto enumerate_candidates(board& b, piece p, int tgt_sq, u8 promo,
                          int disambig_file, int disambig_rank)
    -> candidate_list
{
    auto const white    = b.white_to_move();
    auto const my_color = white ? color::white : color::black;

    auto matches_disambig = [&](int src_sq) -> bool {
        if (disambig_file >= 0 && coord::file(src_sq) != disambig_file) { return false; }
        if (disambig_rank >= 0 && coord::rank(src_sq) != disambig_rank) { return false; }
        return true;
    };

    auto is_our_piece = [&](int src_sq) -> bool {
        return coord::valid(src_sq)
            && b.piece_at(src_sq) == p
            && b.color_at(src_sq) == my_color
            && matches_disambig(src_sq);
    };

    candidate_list candidates;
    if (p != piece::pawn && promo != 0) {
        return candidates;
    }

    auto push_cand = [&](int src_sq, u8 cap, u8 dbl, u8 enp) {
        candidates.push_back(move{
            .source_square = static_cast<u8>(src_sq),
            .target_square = static_cast<u8>(tgt_sq),
            .promotion     = promo,
            .capture       = cap,
            .double_pawn   = dbl,
            .enpassant     = enp,
            .castling      = 0,
        });
    };

    if (p == piece::pawn) {
        bool const is_promo_rank = white ? (coord::rank(tgt_sq) == 7) : (coord::rank(tgt_sq) == 0);
        if (is_promo_rank != (promo != 0)) {
            return candidates;
        }

        int const push1 = white ? -coord::no  : coord::no;
        int const push2 = white ? -coord::nn  : coord::nn;
        int const cap_l = white ? -coord::nw : -coord::sw;
        int const cap_r = white ? -coord::ne : -coord::se;

        if (b.piece_at(tgt_sq) == piece::none) {
            int const src1 = tgt_sq + push1;
            if (is_our_piece(src1)) {
                push_cand(src1, 0, 0, 0);
            }
            int const src2 = tgt_sq + push2;
            int const mid  = tgt_sq + push1;
            bool const on_start = white ? (src2 >= square::a2 && src2 <= square::h2)
                                        : (src2 >= square::a7 && src2 <= square::h7);
            if (on_start && coord::valid(src2) && coord::valid(mid)
                    && b.piece_at(mid) == piece::none && is_our_piece(src2)) {
                push_cand(src2, 0, 1, 0);
            }
        }

        auto const ep     = static_cast<int>(b.enpassant());
        bool const has_ep = static_cast<square>(ep) != square::none;
        for (int o : {cap_l, cap_r}) {
            int const src = tgt_sq + o;
            if (!coord::valid(src)) { continue; }
            if (!is_our_piece(src)) { continue; }
            bool const normal_cap = b.piece_at(tgt_sq) != piece::none && b.color_at(tgt_sq) != my_color;
            bool const ep_cap     = has_ep && ep == tgt_sq;
            if (!normal_cap && !ep_cap) { continue; }
            push_cand(src, 1, 0, ep_cap ? 1u : 0u);
        }

    } else {
        if (b.color_at(tgt_sq) == my_color) {
            return candidates;
        }
        if (b.piece_at(tgt_sq) == piece::king) {
            return candidates;
        }
        u8 const cap = b.piece_at(tgt_sq) != piece::none ? 1u : 0u;

        auto try_src = [&](int src_sq) {
            if (is_our_piece(src_sq)) { push_cand(src_sq, cap, 0, 0); }
        };

        auto slide = [&](auto const& offsets) {
            for (auto o : offsets) {
                for (int j = tgt_sq + o; coord::valid(j); j += o) {
                    if (b.piece_at(j) != piece::none) { try_src(j); break; }
                }
            }
        };

        auto jump = [&](auto const& offsets) {
            for (auto o : offsets) { try_src(tgt_sq + o); }
        };

        switch (p) {
            case piece::knight: jump(board::knight_offsets);  break;
            case piece::bishop: slide(board::bishop_offsets); break;
            case piece::rook:   slide(board::rook_offsets);   break;
            case piece::queen:  slide(board::queen_offsets);  break;
            case piece::king:   jump(board::king_offsets);    break;
            default: break;
        }
    }

    return candidates;
}

auto parse_castle_move(board const& b, bool kingside) -> tl::expected<move, error> {
    auto const white = b.white_to_move();
    auto const my_color = white ? color::white : color::black;
    auto const enemy = white ? side_to_move::black : side_to_move::white;

    auto const king_src = white ? square::e1 : square::e8;
    auto const king_tgt = kingside
        ? (white ? square::g1 : square::g8)
        : (white ? square::c1 : square::c8);
    auto const rook_sq = kingside
        ? (white ? square::h1 : square::h8)
        : (white ? square::a1 : square::a8);
    auto const required_right = kingside
        ? (white ? castling_rights::wk : castling_rights::bk)
        : (white ? castling_rights::wq : castling_rights::bq);

    if (b.piece_at(king_src) != piece::king || b.color_at(king_src) != my_color) {
        return tl::unexpected{error::no_matching_move};
    }
    if (b.piece_at(rook_sq) != piece::rook || b.color_at(rook_sq) != my_color) {
        return tl::unexpected{error::no_matching_move};
    }
    if (me::enum_integer(b.castling() & required_right) == 0) {
        return tl::unexpected{error::no_matching_move};
    }
    if (b.is_king_in_check()) {
        return tl::unexpected{error::no_matching_move};
    }

    auto const path_clear = kingside
        ? (white ? std::array{square::f1, square::g1}
                 : std::array{square::f8, square::g8})
        : (white ? std::array{square::d1, square::c1}
                 : std::array{square::d8, square::c8});

    for (auto sq : path_clear) {
        if (b.piece_at(sq) != piece::none || b.is_attacked(sq, enemy)) {
            return tl::unexpected{error::no_matching_move};
        }
    }

    if (!kingside) {
        auto const rook_path_sq = white ? square::b1 : square::b8;
        if (b.piece_at(rook_path_sq) != piece::none) {
            return tl::unexpected{error::no_matching_move};
        }
    }

    return move{
        .source_square = static_cast<u8>(king_src),
        .target_square = static_cast<u8>(king_tgt),
        .promotion = 0,
        .capture = 0,
        .double_pawn = 0,
        .enpassant = 0,
        .castling = 1,
    };
}

} // namespace detail

} // namespace chesslib::san

namespace chesslib {

auto find_legal_move(board& b, square source, square target, piece promotion)
    -> std::optional<move>
{
    auto const source_index = static_cast<int>(source);
    auto const target_index = static_cast<int>(target);
    if (!coord::valid(source_index) || !coord::valid(target_index)) {
        return std::nullopt;
    }

    auto const moving_piece = b.piece_at(source);
    auto const moving_color = b.color_at(source);
    auto const side = b.white_to_move() ? color::white : color::black;
    if (moving_piece == piece::none || moving_color != side) {
        return std::nullopt;
    }

    if (promotion != piece::none &&
        promotion != piece::knight && promotion != piece::bishop &&
        promotion != piece::rook && promotion != piece::queen) {
        return std::nullopt;
    }

    // Castling validation is delegated to the full generator. Its legality
    // includes rights, rook placement, path clearance, and attacked squares.
    auto const file_delta = coord::file(source_index) - coord::file(target_index);
    if (moving_piece == piece::king &&
        (file_delta == 2 || file_delta == -2)) {
        if (promotion != piece::none) {
            return std::nullopt;
        }
        for (auto const& candidate : legal_moves(b)) {
            if (candidate.source_square == source &&
                candidate.target_square == target && candidate.promotion == 0) {
                return candidate;
            }
        }
        return std::nullopt;
    }

    auto const promotion_code =
        promotion == piece::none ? u8 {0} : static_cast<u8>(promotion);
    auto candidates = san::detail::enumerate_candidates(
        b, moving_piece, target_index, promotion_code,
        coord::file(source_index), coord::rank(source_index));
    for (auto const& candidate : candidates) {
        if (candidate.source_square == source &&
            candidate.target_square == target &&
            san::detail::is_move_legal(b, candidate, moving_piece)) {
            return candidate;
        }
    }
    return std::nullopt;
}

auto find_legal_move(board const& b, square source, square target,
                     piece promotion) -> std::optional<move>
{
    board copy = b;
    return find_legal_move(copy, source, target, promotion);
}

} // namespace chesslib

namespace chesslib::san {

// ---- public API ----

auto to_string(board& b, move m) -> std::string {
    std::string result;

    if (m.castling) {
        bool const kingside = (m.target_square == square::g1 || m.target_square == square::g8);
        result = kingside ? "O-O" : "O-O-O";
    } else {
        auto const src = static_cast<int>(m.source_square);
        auto const tgt = static_cast<int>(m.target_square);
        auto const p   = b.piece_at(src);

        if (p != piece::pawn) {
            result += piece_letter(p);
        }

        if (p != piece::pawn) {
            auto const info = disambiguation_flags(b, m, p);

            if (info.any_ambig) {
                if (!info.same_file) {
                    result += static_cast<char>('a' + coord::file(src));
                } else if (!info.same_rank) {
                    result += static_cast<char>('1' + coord::rank(src));
                } else {
                    result += static_cast<char>('a' + coord::file(src));
                    result += static_cast<char>('1' + coord::rank(src));
                }
            }
        }

        if (p == piece::pawn && m.capture) {
            result += static_cast<char>('a' + coord::file(src));
        }

        if (m.capture) { result += 'x'; }

        result += static_cast<char>('a' + coord::file(tgt));
        result += static_cast<char>('1' + coord::rank(tgt));

        if (m.promotion) {
            result += '=';
            result += piece_letter(static_cast<piece>(m.promotion));
        }
    }

    move_maker mm{b, m};
    mm.make();
    if (b.is_king_in_check()) {
        result += has_any_legal_move(b) ? '+' : '#';
    }
    mm.undo();

    return result;
}

auto from_string(board& b, std::string_view s) -> tl::expected<move, error> {
    if (s.empty()) {
        return tl::unexpected{error::invalid_syntax};
    }

    if (s.back() == '+' || s.back() == '#') {
        s.remove_suffix(1);
    }

    if (s.empty()) {
        return tl::unexpected{error::invalid_syntax};
    }

    if (s == "O-O-O") {
        return detail::parse_castle_move(b, false);
    }
    if (s == "O-O") {
        return detail::parse_castle_move(b, true);
    }

    u8 promo{0};
    if (s.size() >= 2 && is_promo_letter(s.back())) {
        char const penult = s[s.size() - 2];
        if (penult == '=') {
            promo = static_cast<u8>(char_to_piece(s.back()));
            s.remove_suffix(2);
        } else if (is_rank_digit(penult)) {
            promo = static_cast<u8>(char_to_piece(s.back()));
            s.remove_suffix(1);
        }
    }

    if (s.size() < 2) {
        return tl::unexpected{error::invalid_syntax};
    }
    char const tgt_file = s[s.size() - 2];
    char const tgt_rank = s[s.size() - 1];
    if (!is_file_letter(tgt_file) || !is_rank_digit(tgt_rank)) {
        return tl::unexpected{error::invalid_syntax};
    }
    auto const tgt_sq = static_cast<u8>(coord::square_index(tgt_rank - '1', tgt_file - 'a'));
    s.remove_suffix(2);

    if (!s.empty() && s.back() == 'x') { s.remove_suffix(1); }

    piece p = piece::pawn;
    if (!s.empty() && std::isupper(static_cast<unsigned char>(s.front()))) {
        p = char_to_piece(s.front());
        if (p == piece::none) {
            return tl::unexpected{error::invalid_syntax};
        }
        s.remove_prefix(1);
    }

    if (s.size() > 2) {
        return tl::unexpected{error::invalid_syntax};
    }

    int disambig_file = -1;
    int disambig_rank = -1;

    if (s.size() == 2) {
        if (!is_file_letter(s[0]) || !is_rank_digit(s[1])) {
            return tl::unexpected{error::invalid_syntax};
        }
        disambig_file = s[0] - 'a';
        disambig_rank = s[1] - '1';
    } else if (s.size() == 1) {
        if      (is_file_letter(s[0])) { disambig_file = s[0] - 'a'; }
        else if (is_rank_digit(s[0]))  { disambig_rank = s[0] - '1'; }
        else { return tl::unexpected{error::invalid_syntax}; }
    }

    return find_san_move_targeted(b, p, tgt_sq, promo, disambig_file, disambig_rank);
}

auto to_string(board const& b, move m) -> std::string {
    board tmp = b;
    return to_string(tmp, m);
}

auto from_string(board const& b, std::string_view s) -> tl::expected<move, error> {
    board tmp = b;
    return from_string(tmp, s);
}

auto from_canonical_string(board& b, std::string_view s)
    -> tl::expected<move, canonical_failure>
{
    auto const parsed = parse_canonical_syntax(s);
    if (!parsed) {
        return tl::unexpected{canonical_failure{canonical_error::invalid_syntax, std::nullopt}};
    }
    return from_canonical_parsed(b, *parsed);
}

auto from_canonical_string(board const& b, std::string_view s)
    -> tl::expected<move, canonical_failure>
{
    auto const parsed = parse_canonical_syntax(s);
    if (!parsed) {
        return tl::unexpected{canonical_failure{canonical_error::invalid_syntax, std::nullopt}};
    }
    board tmp = b;
    return from_canonical_parsed(tmp, *parsed);
}

} // namespace chesslib::san
