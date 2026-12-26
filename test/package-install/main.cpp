#include <chesslib/chesslib.hpp>
#include <chesslib/util/perft.hpp>
#include <chesslib/util/san_replay.hpp>

#include <chesslib/core/static_vector.hpp>

#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>

namespace {

auto fail(char const* what) -> int {
    std::cerr << "chesslib package smoke test failed: " << what << '\n';
    return EXIT_FAILURE;
}

}  // namespace

// Exercises the exported ABI surface as seen by an installed consumer: this
// links (and, for shared builds, loads) every out-of-line symbol reached by
// board construction and the public move-lookup API.
int main() {
    using chesslib::piece;
    using chesslib::square;

    // Default construction recomputes the zobrist hash out-of-line.
    chesslib::board board{};
    if (board.hash() != chesslib::zobrist::hasher::recompute(board)) {
        return fail("default board hash");
    }
    if (chesslib::legal_moves(board).size() != 20) {
        return fail("start position move count");
    }

    // The public move list is the header-only chesslib::static_vector; it
    // crosses the library boundary by value, so its layout is part of the ABI.
    static_assert(std::is_same_v<chesslib::move_list, chesslib::static_vector<chesslib::move, 256>>);
    {
        auto moves = chesslib::legal_moves(board);
        if (moves.capacity() != 256 || moves.max_size() != 256 || moves.empty()) {
            return fail("move_list capacity");
        }
        auto copy = moves;
        auto moved = std::move(copy);
        if (moved.size() != 20 || !copy.empty() || moved[0].target_square != moves[0].target_square) {
            return fail("move_list copy/move");
        }
        chesslib::move_list full;
        for (std::size_t i = 0; i < full.capacity(); ++i) {
            full.push_back(moves[i % moves.size()]);
        }
        bool overflowed = false;
        try {
            full.push_back(moves[0]);
        } catch (std::length_error const&) {
            overflowed = true;
        }
        if (!overflowed || full.size() != 256) {
            return fail("move_list overflow");
        }
        // A position with 265 pseudo-legal moves overflows the list whether the
        // generator runs inline in the consumer or inside the library.
        constexpr auto crowded = "QQQQQQNk/Q5RN/Q6Q/Q6Q/Q6Q/Q6Q/Q6Q/KQQQQQQQ w - - 0 1";
        chesslib::board crowded_board{crowded};
        overflowed = false;
        try {
            (void)chesslib::legal_moves(crowded_board);
        } catch (std::length_error const&) {
            overflowed = true;
        }
        if (!overflowed) {
            return fail("inline move generation overflow");
        }
        overflowed = false;
        try {
            (void)chesslib::perft(crowded, 1);
        } catch (std::length_error const&) {
            overflowed = true;
        }
        if (!overflowed) {
            return fail("library move generation overflow");
        }
    }

    // FEN construction/import/export and clear/reset.
    constexpr auto start_fen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";
    chesslib::board from_fen{start_fen};
    if (!(from_fen == board) || from_fen.export_fen() != start_fen) {
        return fail("fen round trip");
    }
    board.clear();
    board.reset();
    if (!(board == from_fen)) {
        return fail("clear/reset");
    }

    // find_legal_move, mutable and const overloads.
    auto const e4 = chesslib::find_legal_move(board, square::e2, square::e4);
    if (!e4.has_value() || !e4->double_pawn) {
        return fail("find_legal_move e2e4");
    }
    auto const& const_board = board;
    if (!chesslib::find_legal_move(const_board, square::g1, square::f3).has_value()) {
        return fail("find_legal_move const g1f3");
    }
    if (chesslib::find_legal_move(board, square::e2, square::e5).has_value()) {
        return fail("find_legal_move accepted illegal move");
    }

    // Promotion and castling take different internal paths.
    chesslib::board promo{"4k3/P7/8/8/8/8/8/4K3 w - - 0 1"};
    auto const queen = chesslib::find_legal_move(promo, square::a7, square::a8, piece::queen);
    if (!queen.has_value() || queen->promotion != static_cast<chesslib::u8>(piece::queen)) {
        return fail("find_legal_move promotion");
    }
    if (chesslib::find_legal_move(promo, square::a7, square::a8).has_value()) {
        return fail("find_legal_move promotion requires piece");
    }
    chesslib::board castle{"r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1"};
    auto const castling = chesslib::find_legal_move(castle, square::e1, square::g1);
    if (!castling.has_value() || !castling->castling) {
        return fail("find_legal_move castling");
    }

    // move_maker, position identity, and the board-bound utility APIs.
    {
        chesslib::board scratch{};
        chesslib::move_maker mm{scratch, *e4};
        if (mm.check()) {
            return fail("move_maker check");
        }
        mm.make();
        if (scratch == board || scratch.hash() != chesslib::zobrist::hasher::recompute(scratch)) {
            return fail("move_maker make");
        }
        mm.undo();
        if (!(scratch == board) || !chesslib::same_position(scratch, board)) {
            return fail("move_maker undo");
        }
    }

    auto const uci_move = chesslib::uci::from_string(board, "e2e4");
    if (!uci_move.has_value() || chesslib::uci::to_string(*uci_move) != "e2e4") {
        return fail("uci");
    }
    if (chesslib::san::to_string(board, *uci_move) != "e4") {
        return fail("san::to_string");
    }
    if (!chesslib::san::from_string(board, "Nf3").has_value()) {
        return fail("san::from_string");
    }

    chesslib::board replayed{};
    chesslib::san::replayer replayer{replayed};
    if (!replayer.play("e4").has_value() || !replayer.play("e5").has_value()) {
        return fail("san::replayer");
    }

    if (chesslib::perft(start_fen, 2) != 400) {
        return fail("perft");
    }

    return EXIT_SUCCESS;
}
