#include <deque>
#include <fstream>
#include <ranges>
#include <stdexcept>
#include <type_traits>

#include <ankerl/unordered_dense.h>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators_all.hpp>
#include <chesslib/chesslib.hpp>
#include <chesslib/core/types.hpp>
#include <chesslib/core/zobrist.hpp>
#include <chesslib/util/perft.hpp>
#include <chesslib/util/san_replay.hpp>
#include <fmt/color.h>
#include <fmt/core.h>
#include <fmt/ranges.h>
#include <libassert/assert.hpp>
#include <nlohmann/json.hpp>

using namespace chesslib::coord;

namespace chesslib::test
{

namespace helpers
{

struct perft_result
{
    u64 count {0};
    u64 capture {0};
    u64 promotion {0};
    u64 enpassant {0};
    u64 check {0};
    u64 mate {0};

    friend auto operator+(perft_result const& a, perft_result const& b)
        -> perft_result
    {
        return {.count = a.count + b.count,
                .capture = a.capture + b.capture,
                .promotion = a.promotion + b.promotion,
                .enpassant = a.enpassant + b.enpassant,
                .check = a.check + b.check,
                .mate = a.mate + b.mate};
    }
};

template<piece P>
static constexpr bool is_sliding_v =
    ((P == piece::bishop) || (P == piece::rook) || (P == piece::queen));

namespace
{
auto print(board const& b, auto&& pred, char const* marker, fmt::color color)
{
    auto constexpr n = coord::nrow;
    for (auto i = n - 1; i >= 0; --i) {
        for (auto j = 0; j < n; ++j) {
            auto const s = coord::square_index(i, j);
            auto const p = me::enum_integer(b.piece_at(s));
            auto const* c =
                piece_symbols[b.color_at(s) == color::white ? 0 : 1][p];
            auto fg = fmt::color::white;
            if (pred(b, s)) {
                if (c == std::string {" "}) {
                    c = marker;
                }
                fg = color;
            }

            fmt::print(fmt::bg((coord::file(s) + coord::rank(s)) % 2 == 0
                                   ? fmt::color::dim_gray
                                   : fmt::color::gray)
                           | fmt::fg(fg),
                       "{} ",
                       c);
        }
        fmt::print("\n");
    }
}

auto format_moves(board const& board, move_list const& moves)
    -> std::vector<std::string>
{
    // group by target square since this changes the notation => Nec3, Nbc3
    ankerl::unordered_dense::map<std::pair<u8, u8>, std::vector<move>> map;

    std::vector<std::string> out;
    out.reserve(moves.size());

    for (auto const& m : moves) {
        auto [p, c] = board[m.source_square];
        auto [it, ok] = map.insert({{static_cast<u8>(p), m.target_square}, {}});
        it->second.push_back(m);
    }

    std::string files = "abcdefgh";
    std::string ranks = "12345678";

    for (auto const& m : moves) {
        auto src = m.source_square;
        auto tgt = m.target_square;

        auto [p, c] = board[src];
        ASSERT(p != piece::none);

        std::string str;

        if (p == piece::pawn) {
            if (m.capture) {
                str.push_back(files[static_cast<size_t>(coord::file(src))]);
                str.push_back('x');
            }
            str += me::enum_name(static_cast<square>(tgt));
            if (m.promotion != 0) {
                str.push_back('=');
                str.push_back(piece_letters[0][m.promotion]);
            }
            out.push_back(str);
        } else if (m.castling) {
            if (tgt == square::g1 || tgt == square::g8) {
                str += "O-O";
            } else if (tgt == square::c1 || tgt == square::c8) {
                str += "O-O-O";
            } else {
                throw std::runtime_error(
                    "castling flag set but target is inconsistent");
            }
            out.push_back(str);
        } else {
            str.push_back(piece_letters[0][me::enum_integer(p)]);
            auto const& moves_to_tgt =
                map.find({static_cast<u8>(p), tgt})->second;
            if (moves_to_tgt.size() > 1) {
                if (std::ranges::count_if(
                        moves_to_tgt,
                        [&](auto const& m)
                        { return coord::same_file(m.source_square, src); })
                    > 1)
                {
                    str.push_back(ranks[static_cast<size_t>(
                        coord::rank(m.source_square))]);
                } else {
                    str.push_back(files[static_cast<size_t>(
                        coord::file(m.source_square))]);
                }
            }
            if (m.capture) {
                str.push_back('x');
            }
            str += me::enum_name(static_cast<square>(tgt));
            out.push_back(str);
        }
    }

    return out;
}

}  // namespace
}  // namespace helpers

TEST_CASE("piece values", "[library]")
{
    namespace me = magic_enum;

    me::enum_for_each<piece>(
        [](auto val)
        {
            constexpr auto p = val();
            fmt::print("{}: {}\t{:08b}\n",
                       me::enum_name(p),
                       me::enum_integer(p),
                       me::enum_integer(p));
        });

    REQUIRE(me::enum_integer(piece::pawn) == 0);
    REQUIRE(me::enum_integer(piece::knight) == 1);
    REQUIRE(me::enum_integer(piece::bishop) == 2);
    REQUIRE(me::enum_integer(piece::rook) == 3);
    REQUIRE(me::enum_integer(piece::queen) == 4);
    REQUIRE(me::enum_integer(piece::king) == 5);
    REQUIRE(me::enum_integer(piece::none) == 6);
}

TEST_CASE("sliding", "[library]")
{
    ASSERT(helpers::is_sliding_v<piece::pawn> == false);
    ASSERT(helpers::is_sliding_v<piece::knight> == false);
    ASSERT(helpers::is_sliding_v<piece::bishop> == true);
    ASSERT(helpers::is_sliding_v<piece::rook> == true);
    ASSERT(helpers::is_sliding_v<piece::queen> == true);
    ASSERT(helpers::is_sliding_v<piece::king> == false);
}

TEST_CASE("fen export", "[library]")
{
    constexpr std::array test_cases = {
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
        "3rr3/1p1kbQ2/p1p1n3/q2p1Bp1/3P4/2N1P1P1/PP4P1/4RRK1 w - - 0 1",
        "rnbqkbnr/pp1ppppp/8/2p5/4P3/8/PPPP1PPP/RNBQKBNR w KQkq - 0 2",
        "8/7p/8/7k/2K1N3/6Q1/5B2/8 w - - 0 1",
        "k7/8/8/8/3K4/8/8/8 w - - 0 1",
        "k4rr1/8/8/8/8/8/q3PP2/R3K2R w - - 0 1",
        "k4rr1/8/8/8/8/5p2/q3PP2/R3K2R w - - 0 1",
        "8/k7/2r3n1/8/4B3/5N2/2R3P1/K7 w - - 0 1",
        "8/k7/2r3n1/8/4B3/5n2/2q3p1/K7 w - - 0 1",
        "8/k7/2r3n1/8/4B3/5n2/2q3p1/K7 b - - 0 1",
        "5R2/k5r1/P2p4/1K1Np3/1P2P1p1/8/8/1r6 w - - 0 1",
        "5R2/k5r1/P2p4/1K1Np3/1P2P1p1/8/8/1r6 b - - 0 1",
        "8/4k3/8/8/8/8/r6r/4K3 w - - 0 1",
        "8/4k3/8/8/8/8/r6r/4K3 b - - 0 1",
        "k7/8/8/8/8/8/8/4K2R w K - 0 1",
        "8/8/8/3K4/8/4k3/8/8 w - - 0 1",
        "8/8/8/3K4/8/4k3/8/8 b - - 0 1",
        "8/4k3/8/8/8/8/r6r/R3K2R w KQ - 0 1"};
    CHECK(board {}.export_fen() == test_cases.front());

    auto const* fen = GENERATE_REF(from_range(test_cases));
    CHECK(fen == board {fen}.export_fen());
}

TEST_CASE("move generator", "[library]")
{
    auto check_test_cases = [](auto const& cases, auto piece)
    {
        for (auto fen : cases) {
            chesslib::board board {fen};
            chesslib::move_generator gen {board};
            chesslib::move_list moves;

            gen.moves(moves);
            ankerl::unordered_dense::map<u8, u8> squares;
            for (auto const& m : moves) {
                auto p = board.piece_at(m.source_square);
                if (p != piece) {
                    continue;
                }
                squares.insert({static_cast<u8>(m.target_square),
                                static_cast<u8>(m.source_square)});
            }

            auto pred = [&]([[maybe_unused]] auto& b, auto s)
            { return squares.contains(static_cast<u8>(s)); };

            helpers::print(board, pred, "▢", fmt::color::blue);
            fmt::print("\n");
        }
    };

    SECTION("pawn moves")
    {
        constexpr std::array cases = {"8/k7/8/8/3pP3/8/8/K7 b - e3 0 1"};

        check_test_cases(cases, piece::pawn);
    }

    SECTION("knight moves")
    {
        constexpr std::array cases = {
            "rnbqkbnr/pp1ppppp/8/2p5/4P3/8/PPPP1PPP/RNBQKBNR w KQkq - 0 2"};
        check_test_cases(cases, piece::knight);
    }

    SECTION("bishop moves")
    {
        constexpr std::array cases = {
            "rnbqkbnr/pp1ppppp/8/2p5/4P3/8/PPPP1PPP/RNBQKBNR w KQkq - 0 2",
            "8/k7/8/3B4/8/8/8/K7 w - - 0 1",
            "P5P1/k7/8/3B4/8/5P2/P7/K7 w - - 0 1",
        };
        check_test_cases(cases, piece::bishop);
    }

    SECTION("rook moves")
    {
        constexpr std::array cases = {"8/k7/8/3R4/8/8/8/K7 w - - 0 1",
                                      "8/4k3/8/8/8/8/r6r/R3K2R w KQ - 0 1"};
        check_test_cases(cases, piece::rook);
    }

    SECTION("queen moves")
    {
        constexpr std::array cases = {
            "rnbqkbnr/pp1ppppp/8/2p5/4P3/8/PPPP1PPP/RNBQKBNR w KQkq - 0 2",
            "8/k7/8/3Q4/8/8/8/K7 w - - 0 1",
            "3P3k/1p3P2/8/P2Q2p1/8/1p3P2/3p4/7K w - - 0 1"};
        check_test_cases(cases, piece::queen);
    }

    SECTION("king moves")
    {
        constexpr std::array cases = {"k7/8/8/8/8/8/8/4K2R w K - 0 1",
                                      "8/8/8/3K4/8/4k3/8/8 w - - 0 1",
                                      "8/8/8/3K4/8/4k3/8/8 b - - 0 1",
                                      "8/4k3/8/8/8/8/r6r/R3K2R w KQ - 0 1"};
        check_test_cases(cases, piece::king);
    }
}

TEST_CASE("attacked squares", "[library]")
{
    auto attacked = [](auto& b, auto s) { return b.is_attacked(s, b.side()); };

    constexpr std::array test_cases = {
        "3rr3/1p1kbQ2/p1p1n3/q2p1Bp1/3P4/2N1P1P1/PP4P1/4RRK1 w - - 0 1",
        "rnbqkbnr/pp1ppppp/8/2p5/4P3/8/PPPP1PPP/RNBQKBNR w KQkq - 0 2",
        "8/7p/8/7k/2K1N3/6Q1/5B2/8 w - - 0 1",
        "k7/8/8/8/3K4/8/8/8 w - - 0 1",
        "k4rr1/8/8/8/8/8/q3PP2/R3K2R w - - 0 1",
        "k4rr1/8/8/8/8/5p2/q3PP2/R3K2R w - - 0 1",
        "8/k7/2r3n1/8/4B3/5N2/2R3P1/K7 w - - 0 1",
        "8/k7/2r3n1/8/4B3/5n2/2q3p1/K7 w - - 0 1",
        "8/k7/2r3n1/8/4B3/5n2/2q3p1/K7 b - - 0 1",
        "5R2/k5r1/P2p4/1K1Np3/1P2P1p1/8/8/1r6 w - - 0 1",
        "5R2/k5r1/P2p4/1K1Np3/1P2P1p1/8/8/1r6 b - - 0 1",
        "8/4k3/8/8/8/8/r6r/4K3 w - - 0 1",
        "8/4k3/8/8/8/8/r6r/4K3 b - - 0 1"};

    for (auto const* fen : test_cases) {
        fmt::print("{}\n", fen);
        chesslib::board board {fen};
        helpers::print(board,
                       attacked,
                       "▢",
                       board.side() == side_to_move::white ? fmt::color::red
                                                           : fmt::color::blue);
        fmt::print("\n");
    }
}

TEST_CASE("king attacks are reported", "[library]")
{
    board b {"8/8/8/8/8/8/4k3/4K3 w - - 0 1"};

    REQUIRE(b.is_attacked(square::d1, side_to_move::black));
    REQUIRE(b.is_attacked(square::e1, side_to_move::black));
    REQUIRE(b.is_attacked(square::f1, side_to_move::black));
    REQUIRE(b.is_attacked(square::d2, side_to_move::black));
    REQUIRE(b.is_attacked(square::f2, side_to_move::black));
    REQUIRE(!b.is_attacked(square::h1, side_to_move::black));
}

TEST_CASE("parse en-passant", "[library]")
{
    constexpr auto* fen =
        "rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq e3 0 1";
    chesslib::board board {fen};
    REQUIRE(board.enpassant() == square::e3);
    board.print();
}

TEST_CASE("king in check", "[library]")
{
    constexpr std::array test_cases = {
        "4k3/8/5P2/p1K4r/Pp5p/6pP/6P1/8 w - - 0 1"};

    for (auto const* fen : test_cases) {
        fmt::print("fen: {}\n", fen);
        board b {fen};
        b.print();
        fmt::print("king positions - white: {}, black: {}\n",
                   me::enum_name(b.state().white_king),
                   me::enum_name(b.state().black_king));
        REQUIRE(b.is_king_in_check());
    }
}

TEST_CASE("rampart", "[library]")
{
    using json = nlohmann::json;

    auto check_case = [&](auto t)
    {
        auto const& s = t["start"];
        auto const fen = s["fen"].template get<std::string>();
        auto const& e = t["expected"];
        std::vector<std::string> expected_moves;

        if (!e.empty()) {
            for (auto const& x : e) {
                auto m = x["move"].template get<std::string>();
                if (m.back() == '+' || m.back() == '#') {
                    m.pop_back();
                }
                expected_moves.push_back(m);
            }
        }
        std::ranges::sort(expected_moves);
        board b {fen};
        move_list moves;
        move_generator gen {b};
        gen.moves(moves);

        auto tmp = b;
        move_list legal;
        for (auto const& m : moves) {
            if (!move_maker {b, m}.check()) {
                legal.push_back(m);
            }
        }
        ASSERT(tmp == b);

        auto computed_moves = helpers::format_moves(b, legal);
        std::ranges::sort(computed_moves);
        auto color = expected_moves == computed_moves ? fmt::color::green
                                                      : fmt::color::red;
        if (expected_moves != computed_moves) {
            fmt::print("fen: {}\n", fen);
            if (auto it = s.find("description"); it != s.end()) {
                fmt::print("description: {}\n",
                           it->template get<std::string>());
            }
            b.print();  // print the board to see if the fen is parsed correctly
            fmt::print("expected moves: {} {}\n",
                       expected_moves,
                       expected_moves.size());
            fmt::print(fmt::fg(color),
                       "computed moves: {} {}\n\n",
                       computed_moves,
                       computed_moves.size());
            fmt::print("\n");
        }
        REQUIRE(expected_moves == computed_moves);
    };

    // test cases involving castling
    SECTION("castling")
    {
        std::ifstream f("./test/testcases/castling.json");
        json data = json::parse(f);
        std::ranges::for_each(data["testCases"], check_case);
    }

    SECTION("checkmates")
    {
        std::ifstream f("./test/testcases/checkmates.json");
        json data = json::parse(f);
        std::ranges::for_each(data["testCases"], check_case);
    }

    SECTION("famous")
    {
        std::ifstream f("./test/testcases/famous.json");
        json data = json::parse(f);
        std::ranges::for_each(data["testCases"], check_case);
    }

    SECTION("pawns")
    {
        std::ifstream f("./test/testcases/pawns.json");
        json data = json::parse(f);
        std::ranges::for_each(data["testCases"], check_case);
    }

    SECTION("promotions")
    {
        std::ifstream f("./test/testcases/promotions.json");
        json data = json::parse(f);
        std::ranges::for_each(data["testCases"], check_case);
    }

    SECTION("stalemates")
    {
        std::ifstream f("./test/testcases/stalemates.json");
        json data = json::parse(f);
        std::ranges::for_each(data["testCases"], check_case);
    }

    SECTION("standard")
    {
        std::ifstream f("./test/testcases/standard.json");
        json data = json::parse(f);
        std::ranges::for_each(data["testCases"], check_case);
    }

    SECTION("taxing")
    {
        std::ifstream f("./test/testcases/taxing.json");
        json data = json::parse(f);
        std::ranges::for_each(data["testCases"], check_case);
    }
}

// recompute() must keep all 64 bits of the keys. `unsigned long` is 32 bits on
// Windows, where a truncated accumulator makes a full recompute disagree with
// the incrementally updated hash after the first move.
TEST_CASE("zobrist recompute keeps 64-bit keys", "[library][zobrist]")
{
    chesslib::board b {};
    REQUIRE((b.hash() >> 32U) != 0U);

    auto const e4 = chesslib::find_legal_move(b, square::e2, square::e4);
    REQUIRE(e4.has_value());
    chesslib::move_maker mm {b, *e4};
    mm.make();
    REQUIRE((b.hash() >> 32U) != 0U);
    REQUIRE(b.hash() == zobrist::hasher::recompute(b));
    mm.undo();
    REQUIRE(b.hash() == zobrist::hasher::recompute(b));
}

TEST_CASE("zobrist", "[library]")
{
    auto const* fen =
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";
    chesslib::board b {fen};
    zobrist::hasher hasher {};

    REQUIRE(hasher(b) == zobrist::hasher::recompute(b));

    auto check_move = [&](auto const m)
    {
        // what is the diff between current board and previous board?
        // how can I use this diff to incrementally update the zobrist hash?
        auto const src = m.source_square;
        auto const tgt = m.target_square;

        auto const [p, c] = b[src];
        auto const i = static_cast<int>(c);
        auto const j = static_cast<int>(p);

        auto h1 = hasher(b);
        h1 ^= zobrist::hasher::piece(
            i, j, src);  // taking the piece from its source square
        h1 ^= zobrist::hasher::piece(
            i, j, tgt);  // putting the piece on its destination square

        // Neither opening push has a legal EP reply, so no EP hash delta is expected.

        auto const tmp = b;  // make a copy of my board

        move_maker mm {b, m};
        mm.make();

        // make() now toggles side-to-move, which the hasher reflects via the
        // side constant. Account for it in the incremental update.
        h1 ^= zobrist::hasher::side_to_move();

        board::diff(tmp, b);

        INFO("Check intermediate state (move made, incremental hash update)");
        REQUIRE(h1 == hasher(b));
        REQUIRE(hasher(b) == zobrist::hasher::recompute(b));

        mm.undo();

        // XOR again to reach previous board hash
        h1 ^= zobrist::hasher::piece(i, j, src);
        h1 ^= zobrist::hasher::piece(i, j, tgt);

        // reverse the side toggle
        h1 ^= zobrist::hasher::side_to_move();

        INFO(
            "Check end state (move made and undone, 2xincremental hash update");
        REQUIRE(h1 == hasher(b));
        REQUIRE(hasher(b) == zobrist::hasher::recompute(b));
    };

    SECTION("a2a4")
    {
        move m {.source_square = square::a2,
                .target_square = square::a4,
                .promotion = 0,
                .capture = 0,
                .double_pawn = 0,
                .enpassant = 0,
                .castling = 0};
        check_move(m);
    }

    SECTION("a2a3")
    {
        move m {.source_square = square::a2,
                .target_square = square::a3,
                .promotion = 0,
                .capture = 0,
                .double_pawn = 0,
                .enpassant = 0,
                .castling = 0};
        check_move(m);
    }

    // For all remaining sections: verify that after make+undo the
    // full-recomputed hash is identical to the hash before the move.  This
    // covers all the state that hasher::operator() inspects: piece placement,
    // castling rights, and the en-passant file.  make() toggles side-to-move
    // and undo() restores it, so the hash after undo() matches the hash before
    // make().
    SECTION("hash round-trip")
    {
        auto check_round_trip = [](std::string_view pos)
        {
            board b {pos};
            zobrist::hasher h {};
            for (auto const& m : legal_moves(b)) {
                auto const before = h(b);
                move_maker mm {b, m};
                mm.make();
                REQUIRE(h(b) == zobrist::hasher::recompute(b));
                mm.undo();
                REQUIRE(h(b) == before);
            }
        };

        SECTION("quiet moves - starting position")
        {
            check_round_trip(
                "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1");
        }
        SECTION("capture")
        {
            // white e-pawn can take the d5 pawn
            check_round_trip(
                "rnbqkbnr/ppp1pppp/8/3p4/4P3/8/PPPP1PPP/RNBQKBNR w KQkq - 0 2");
        }
        SECTION("en-passant capture")
        {
            // white d5-pawn can take e.p. on e6; black e5-pawn just
            // double-pushed
            check_round_trip(
                "rnbqkbnr/pppp1ppp/8/3Pp3/8/8/PPP1PPPP/RNBQKBNR w KQkq e6 0 3");
        }
        SECTION("castling")
        {
            check_round_trip(
                "r3k2r/pppppppp/8/8/8/8/PPPPPPPP/R3K2R w KQkq - 0 1");
            check_round_trip(
                "r3k2r/pppppppp/8/8/8/8/PPPPPPPP/R3K2R b KQkq - 0 1");
        }
        SECTION("promotion")
        {
            check_round_trip("8/P6k/8/8/8/8/8/4K3 w - - 0 1");
        }
    }

    SECTION("position uniqueness")
    {
        // All 20 positions reachable in one move from the starting position
        // must hash distinctly (with make() not toggling side they share the
        // same side flag, so any collision would be a genuine piece-placement
        // collision).
        board start;
        zobrist::hasher h {};
        ankerl::unordered_dense::set<hash> seen;
        seen.insert(h(start));
        for (auto const& m : legal_moves(start)) {
            move_maker mm {start, m};
            mm.make();
            auto const [_, inserted] = seen.insert(h(start));
            REQUIRE(inserted);
            mm.undo();
        }
    }
}

TEST_CASE("en passant position identity", "[library][zobrist]")
{
    struct example { const char* fen; int legal_captures; };
    constexpr example cases[] {
        {"7k/8/8/3p4/8/8/8/K7 w - d6 0 2", 0},     // no neighbouring pawn
        {"7k/8/8/1p6/8/1b6/8/K7 w - b6 0 2", 0},   // placement also contains "b6"
        {"7k/8/8/r4pPK/8/8/8/8 w - f6 0 2", 0},     // removing both pawns opens rank
        {"2r4k/8/8/2Pp4/8/8/8/2K5 w - d6 0 2", 0},  // absolute file pin
        {"2b4k/8/8/3pP3/8/7K/8/8 w - d6 0 2", 0},  // discovered check remains
        {"7k/8/8/3pP3/4K3/8/8/8 w - d6 0 2", 1},   // capturing removes checking pawn
        {"7k/2b5/8/3pP3/5K2/8/8/8 w - d6 0 2", 1}, // e5 is pinned; d6 still blocks bishop
        {"2r4k/8/8/2PpP3/8/8/8/2K5 w - d6 0 2", 1}, // first candidate pinned, second legal
        {"7k/8/8/2PpP3/8/8/8/K7 w - d6 0 2", 2},
        {"8/8/8/8/R4Ppk/8/8/7K b - f3 0 2", 0},     // horizontal discovery for black
        {"8/8/8/4k3/3Pp3/8/8/7K b - d3 0 2", 1},   // black EP evades pawn check
        {"7k/8/8/pP6/8/8/8/K7 w - a6 0 2", 1},     // edge file; second candidate
    };
    for (auto const& [fen, count] : cases) {
        CAPTURE(fen);
        board b {fen};
        auto const raw = b.export_fen();
        REQUIRE(raw == fen);
        auto without = raw;
        std::string::size_type ep_start = 0;
        for (int field = 0; field < 3; ++field) {
            ep_start = without.find(' ', ep_start) + 1;
        }
        without.replace(ep_start, without.find(' ', ep_start) - ep_start, "-");
        board const no_ep {without};
        auto const ep = b.enpassant();
        REQUIRE(no_ep.enpassant() == square::none);
        REQUIRE(b != no_ep);  // Board equality retains even an inert FEN target.
        REQUIRE(b.has_legal_enpassant() == (count != 0));
        REQUIRE((b.hash() != no_ep.hash()) == (count != 0));

        // A null transition is a side flip and an expired EP right; it is not an encoded move.
        // Compare the two independently loaded states without inventing a move for replay.
        auto passed = without;
        passed[passed.find(' ') + 1] = b.white_to_move() ? 'b' : 'w';
        auto const expired = count ? zobrist::hasher::enpassant_file(coord::file(ep)) : 0;
        REQUIRE(board(passed).hash() == (b.hash() ^ zobrist::hasher::side_to_move() ^ expired));

        // Reconstruct the last double push, then compare its incremental hash to FEN setup.
        auto before = b;
        auto const delta = b.white_to_move() ? coord::no : coord::so;
        auto const src = static_cast<square>(ep + delta);
        auto const dst = static_cast<square>(ep - delta);
        before.move_piece(dst, src);
        auto state = before.state();
        state.side = b.white_to_move() ? side_to_move::black : side_to_move::white;
        state.enpassant = square::none;
        if (b.white_to_move()) { --state.fullmove_number; }
        before.set_state(state);
        before.set_hash(zobrist::hasher::recompute(before));
        auto const prior = before;
        move_maker push {before, move {.source_square = src, .target_square = dst, .double_pawn = 1}};
        push.make();
        REQUIRE(before == b);
        push.undo();
        REQUIRE(before == prior);

        int ep_moves = 0;
        for (auto const m : legal_moves(b)) {
            ep_moves += m.enpassant;
            move_maker reply {b, m};
            reply.make();
            REQUIRE(b.hash() == zobrist::hasher::recompute(b));
            reply.undo();
            REQUIRE(b.hash() == zobrist::hasher::recompute(b));
            REQUIRE(b.export_fen() == raw);
        }
        REQUIRE(ep_moves == count);
    }
}

TEST_CASE("same position", "[library]")
{
    SECTION("different move orders transpose")
    {
        board first, second;
        san::replayer a {first}, b {second};
        for (auto move : {"Nf3", "Nf6", "g3", "g6"}) {
            REQUIRE(a.play(move).has_value());
        }
        for (auto move : {"g3", "g6", "Nf3", "Nf6"}) {
            REQUIRE(b.play(move).has_value());
        }
        REQUIRE(chesslib::same_position(first, second));
    }

    SECTION("an inert double push transposes with a knight move")
    {
        board pawn_last, knight_last;
        san::replayer pawn_line {pawn_last}, knight_line {knight_last};
        for (auto move : {"d4", "d5", "Nf3", "e6", "c4"}) {
            REQUIRE(pawn_line.play(move).has_value());
        }
        for (auto move : {"d4", "d5", "c4", "e6", "Nf3"}) {
            REQUIRE(knight_line.play(move).has_value());
        }
        REQUIRE(pawn_last.enpassant() == square::c3);
        REQUIRE_FALSE(pawn_last.has_legal_enpassant());
        REQUIRE(knight_last.enpassant() == square::none);
        REQUIRE(chesslib::same_position(pawn_last, knight_last));
        REQUIRE(pawn_last.hash() == knight_last.hash());
    }

    SECTION("move counters distinguish snapshots but not positions")
    {
        board const base {"7k/8/8/8/8/8/8/K7 w - - 0 12"};
        for (auto fen : {"7k/8/8/8/8/8/8/K7 w - - 7 12",
                         "7k/8/8/8/8/8/8/K7 w - - 0 23"}) {
            CAPTURE(fen);
            board const other {fen};
            REQUIRE(base != other);
            REQUIRE(chesslib::same_position(base, other));
        }
    }

    SECTION("a pinned pawn cannot exercise the en passant right")
    {
        // Capturing on d6 would expose the white king on c1 to the rook on c8.
        board const pinned {"2r4k/8/8/2Pp4/8/8/8/2K5 w - d6 0 2"};
        board const no_ep {"2r4k/8/8/2Pp4/8/8/8/2K5 w - - 0 2"};
        REQUIRE(pinned != no_ep);
        REQUIRE(chesslib::same_position(pinned, no_ep));
        REQUIRE(chesslib::same_position(no_ep, pinned));
    }

    SECTION("the legal en passant target matters, not just its presence")
    {
        // Either black pawn could have just advanced; the white e5 pawn can take either.
        board const d6 {"7k/8/8/3pPp2/8/8/8/K7 w - d6 0 2"};
        board f6 {"7k/8/8/3pPp2/8/8/8/K7 w - f6 0 2"};
        board no_ep {"7k/8/8/3pPp2/8/8/8/K7 w - - 0 2"};
        board const later_d6 {"7k/8/8/3pPp2/8/8/8/K7 w - d6 0 12"};
        REQUIRE(chesslib::same_position(d6, later_d6));
        // A collision must not hide a difference in legal targets.
        f6.set_hash(d6.hash());
        no_ep.set_hash(d6.hash());
        REQUIRE_FALSE(chesslib::same_position(d6, no_ep));
        REQUIRE_FALSE(chesslib::same_position(no_ep, f6));
        REQUIRE_FALSE(chesslib::same_position(d6, f6));
    }

    SECTION("side, blocked castling rights, piece type and color are significant")
    {
        board const base {"4k3/8/8/8/8/8/8/1N2KB1R w K - 0 1"};
        for (auto fen : {"4k3/8/8/8/8/8/8/1N2KB1R b K - 0 1",
                         "4k3/8/8/8/8/8/8/1N2KB1R w - - 0 1",
                         "4k3/8/8/8/8/8/8/1B2KB1R w K - 0 1",
                         "4k3/8/8/8/8/8/8/1n2KB1R w K - 0 1"}) {
            CAPTURE(fen);
            board other {fen};
            // Force a hash collision: equal cached keys cannot establish equality.
            other.set_hash(base.hash());
            REQUIRE_FALSE(chesslib::same_position(base, other));
        }
    }
}

TEST_CASE("legal_moves count", "[library]")
{
    // known perft(1) counts from chessprogramming.org
    constexpr std::array<std::pair<std::string_view, std::size_t>, 6> cases {{
        {"rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1", 20},
        {"r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
         48},
        {"8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1", 14},
        {"r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1", 6},
        {"rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8", 44},
        {"r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - "
         "0 10",
         46},
    }};

    for (auto const& [fen, expected] : cases) {
        board b {fen};
        REQUIRE(legal_moves(b).size() == expected);
    }
}

TEST_CASE("make/undo round-trip", "[library]")
{
    // For every legal move in a position, make then undo must restore the board
    // exactly.
    auto round_trip = [](std::string_view fen)
    {
        board b {fen};
        auto moves = legal_moves(b);
        REQUIRE(!moves.empty());
        for (auto const& m : moves) {
            auto orig = b;
            move_maker mm {b, m};
            mm.make();
            mm.undo();
            REQUIRE(b == orig);
        }
    };

    SECTION("quiet moves - starting position")
    {
        round_trip("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1");
    }
    SECTION("captures")
    {
        // e4 vs d5: white e-pawn can take d5
        round_trip(
            "rnbqkbnr/ppp1pppp/8/3p4/4P3/8/PPPP1PPP/RNBQKBNR w KQkq - 0 2");
    }
    SECTION("en-passant capture")
    {
        // white pawn on d5, black just played e7-e5; white can take e.p. on e6
        round_trip(
            "rnbqkbnr/pppp1ppp/8/3Pp3/8/8/PPP1PPPP/RNBQKBNR w KQkq e6 0 3");
    }
    SECTION("castling")
    {
        round_trip("r3k2r/pppppppp/8/8/8/8/PPPPPPPP/R3K2R w KQkq - 0 1");
        round_trip("r3k2r/pppppppp/8/8/8/8/PPPPPPPP/R3K2R b KQkq - 0 1");
    }
    SECTION("promotion")
    {
        // white pawn on a7, can promote (queen, rook, bishop, knight)
        round_trip("8/P6k/8/8/8/8/8/4K3 w - - 0 1");
    }
}

TEST_CASE("fen errors", "[library]")
{
    using namespace chesslib::fen;

    SECTION("invalid active color")
    {
        auto result =
            read("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR x KQkq - 0 1");
        REQUIRE(!result);
        REQUIRE(result.error().reason == error::invalid_active_color);
        REQUIRE(result.error().input == "x");
    }

    SECTION("active color must be a complete field")
    {
        for (auto const* color : {"white", "bXYZ", "ww", "B", ""}) {
            auto const input =
                std::string {"4k3/8/8/8/8/8/8/4K3 "} + color + " - - 0 1";
            auto result = read(input);
            REQUIRE(!result);
            REQUIRE(result.error().reason == error::invalid_active_color);
            REQUIRE(result.error().input == color);
        }
        REQUIRE(read("4k3/8/8/8/8/8/8/4K3 w - - 0 1"));
        REQUIRE(read("4k3/8/8/8/8/8/8/4K3 b Kq - 0 1"));
    }

    SECTION("empty castling field")
    {
        auto result = read("4k3/8/8/8/8/8/8/4K3 w  - 0 1");
        REQUIRE(!result);
        REQUIRE(result.error().reason == error::invalid_castling_availability);
        REQUIRE(result.error().input.empty());
    }

    SECTION("non-ASCII piece placement")
    {
        auto result = read("4k3/8/8/8/8/8/8/4K2\x80 w - - 0 1");
        REQUIRE(!result);
        REQUIRE(result.error().reason == error::invalid_piece_placement);
    }

    SECTION("malformed piece-placement rank count and width")
    {
        for (auto const* placement : {
                 "4k3/8/8/8/8/8/4K3",
                 "",
                 "4k3/8/8/8/8/8/8/4K3/8",
                 "4k3/8/8/8/8/8/8/4K3/",
                 "4k3/8/8/8/8/8/8/4K3/p7",
                 "4k3/8/8/8/8/8/8/4K3/8/8/8/8/8/8/8/8/p7",
             })
        {
            auto const input = std::string {placement} + " w - - 0 1";
            CAPTURE(input);
            auto result = read(input);
            REQUIRE(!result);
            REQUIRE(result.error().reason == error::invalid_piece_placement);
            REQUIRE(result.error().input == placement);
        }

        for (auto const& [placement, bad_rank] :
             std::initializer_list<std::pair<char const*, char const*>> {
                 {"4k2/8/8/8/8/8/8/4K3", "4k2"},
                 {"/8/8/8/8/8/8/4K3", ""},
                 {"4k03/8/8/8/8/8/8/4K3", "4k03"},
                 {"9/8/8/8/8/8/8/4K2k", "9"},
                 {"4k3p/8/8/8/8/8/8/4K3", "4k3p"},
                 {"4k4/8/8/8/8/8/8/4K3", "4k4"},
                 {"4k3/88P/8/8/8/8/8/4K3", "88P"},
                 {"888888888888888888P/8/8/8/8/8/8/4K2k",
                  "888888888888888888P"},
             })
        {
            auto const input = std::string {placement} + " w - - 0 1";
            CAPTURE(input);
            auto result = read(input);
            REQUIRE(!result);
            REQUIRE(result.error().reason == error::invalid_piece_placement);
            REQUIRE(result.error().input == bad_rank);
        }
    }

    SECTION("invalid halfmove clock")
    {
        auto result =
            read("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - abc 1");
        REQUIRE(!result);
        REQUIRE(result.error().reason == error::invalid_halfmove_clock);
        REQUIRE(result.error().input == "abc");
    }

    SECTION("invalid fullmove number")
    {
        auto result =
            read("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 abc");
        REQUIRE(!result);
        REQUIRE(result.error().reason == error::invalid_fullmove_number);
        REQUIRE(result.error().input == "abc");
    }

    SECTION("invalid en-passant target")
    {
        auto result =
            read("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq z9 0 1");
        REQUIRE(!result);
        REQUIRE(result.error().reason == error::invalid_enpassant_target);
        REQUIRE(result.error().input == "z9");
    }

    SECTION("too few fields")
    {
        auto result =
            read("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq -");
        REQUIRE(!result);
        REQUIRE(result.error().reason == error::too_few_fields);
    }

    SECTION("too many fields")
    {
        auto result = read(
            "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1 extra");
        REQUIRE(!result);
        REQUIRE(result.error().reason == error::too_many_fields);
    }

    SECTION("read_or_throw throws on error")
    {
        REQUIRE_THROWS_AS(
            read_or_throw(
                "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR x - - 0 1"),
            std::runtime_error);
    }
}

TEST_CASE("checkmate and stalemate", "[library]")
{
    SECTION("checkmate - fool's mate")
    {
        // After 1.f3 e5 2.g4 Qh4# white is checkmated
        board b {
            "rnb1kbnr/pppp1ppp/8/4p3/6Pq/5P2/PPPPP2P/RNBQKBNR w KQkq - 1 3"};
        REQUIRE(is_checkmate(b));
        REQUIRE(!is_stalemate(b));
    }

    SECTION("stalemate")
    {
        // Black king a8, white queen c7, white king b6 — black to move,
        // stalemate
        board b {"k7/2Q5/1K6/8/8/8/8/8 b - - 0 1"};
        REQUIRE(is_stalemate(b));
        REQUIRE(!is_checkmate(b));
    }

    SECTION("neither - starting position")
    {
        board b;
        REQUIRE(!is_checkmate(b));
        REQUIRE(!is_stalemate(b));
    }
}

TEST_CASE("const query APIs", "[library]")
{
    board mutable_board;
    board const& b = mutable_board;

    auto const moves = legal_moves(b);
    REQUIRE(moves.size() == 20);

    auto const uci_move = uci::from_string(b, "e2e4");
    REQUIRE(uci_move.has_value());
    REQUIRE(san::to_string(b, *uci_move) == "e4");

    auto const san_move = san::from_string(b, "Nf3");
    REQUIRE(san_move.has_value());
    REQUIRE(san_move->source_square == square::g1);
}

TEST_CASE("uci", "[library]")
{
    SECTION("to_string")
    {
        move m {.source_square = square::e2,
                .target_square = square::e4,
                .promotion = 0,
                .capture = 0,
                .double_pawn = 1,
                .enpassant = 0,
                .castling = 0};
        REQUIRE(uci::to_string(m) == "e2e4");

        // Promotion to queen
        move q {.source_square = square::a7,
                .target_square = square::a8,
                .promotion = static_cast<u8>(piece::queen),
                .capture = 0,
                .double_pawn = 0,
                .enpassant = 0,
                .castling = 0};
        REQUIRE(uci::to_string(q) == "a7a8q");

        // Knight promotion
        move n {.source_square = square::h7,
                .target_square = square::h8,
                .promotion = static_cast<u8>(piece::knight),
                .capture = 0,
                .double_pawn = 0,
                .enpassant = 0,
                .castling = 0};
        REQUIRE(uci::to_string(n) == "h7h8n");
    }

    SECTION("from_string - legal moves")
    {
        board b;
        auto e2e4 = uci::from_string(b, "e2e4");
        REQUIRE(e2e4.has_value());
        REQUIRE(e2e4->double_pawn == 1);
        REQUIRE(e2e4->capture == 0);

        auto g1f3 = uci::from_string(b, "g1f3");
        REQUIRE(g1f3.has_value());
        REQUIRE(g1f3->capture == 0);
    }

    SECTION("from_string - illegal move")
    {
        board b;
        REQUIRE(!uci::from_string(b, "e2e5")
                     .has_value());  // pawn can't jump 3 squares
        REQUIRE(!uci::from_string(b, "e1e2").has_value());  // king blocked
    }

    SECTION("from_string - malformed string")
    {
        board b;
        REQUIRE(!uci::from_string(b, "xyz").has_value());
        REQUIRE(!uci::from_string(b, "").has_value());
        REQUIRE(!uci::from_string(b, "e2e4e5x").has_value());
    }

    SECTION("from_string - promotion suffix validation")
    {
        board b;
        for (auto const* input :
             {"e2e4x", "e2e4!", "e2e4p", "e2e4k", "e2e4q", "e2e4\xff"})
        {
            CAPTURE(input);
            REQUIRE_FALSE(uci::from_string(b, input));
        }

        board promotion {"8/P6k/8/8/8/8/8/4K3 w - - 0 1"};
        for (auto const* input : {"a7a8q",
                                  "a7a8r",
                                  "a7a8b",
                                  "a7a8n",
                                  "a7a8Q",
                                  "a7a8R",
                                  "a7a8B",
                                  "a7a8N"})
        {
            CAPTURE(input);
            REQUIRE(uci::from_string(promotion, input));
        }
        REQUIRE_FALSE(uci::from_string(promotion, "a7a8"));
        REQUIRE_FALSE(uci::from_string(promotion, "a7a8p"));
    }

    SECTION("round-trip - all starting position moves")
    {
        board b;
        for (auto const& m : legal_moves(b)) {
            auto const s = uci::to_string(m);
            auto const result = uci::from_string(b, s);
            REQUIRE(result.has_value());
            REQUIRE(result->source_square == m.source_square);
            REQUIRE(result->target_square == m.target_square);
            REQUIRE(result->promotion == m.promotion);
        }
    }
}

TEST_CASE("coordinate lookup returns fully flagged legal moves", "[library][moves]")
{
    SECTION("ordinary move and wrong side")
    {
        board b;
        auto const found = find_legal_move(b, square::e2, square::e4);
        REQUIRE(found.has_value());
        auto const resolved = found.value_or(chesslib::move {});
        CHECK(resolved.double_pawn == 1);
        CHECK(resolved.capture == 0);
        CHECK_FALSE(find_legal_move(b, square::e7, square::e5));
        CHECK_FALSE(find_legal_move(b, static_cast<square>(8), square::e4));
        CHECK_FALSE(find_legal_move(b, square::e2, square::e4, piece::king));
    }

    SECTION("castling")
    {
        board b {"r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1"};
        auto const found = find_legal_move(b, square::e1, square::g1);
        REQUIRE(found.has_value());
        CHECK(found.value_or(chesslib::move {}).castling == 1);
        CHECK_FALSE(find_legal_move(
            b, square::e1, square::g1, piece::queen));
    }

    SECTION("en passant and pinned en passant")
    {
        board legal {
            "rnbqkbnr/ppp1pppp/8/3pP3/8/8/PPPP1PPP/RNBQKBNR w KQkq d6 0 1"};
        auto const found = find_legal_move(legal, square::e5, square::d6);
        REQUIRE(found.has_value());
        auto const resolved = found.value_or(chesslib::move {});
        CHECK(resolved.enpassant == 1);
        CHECK(resolved.capture == 1);

        board pinned {"4k3/8/8/r4pPK/8/8/8/8 w - f6 0 1"};
        CHECK_FALSE(find_legal_move(pinned, square::g5, square::f6));
    }

    SECTION("promotions and pins")
    {
        board promotion {"1r6/P6k/8/8/8/8/8/4K3 w - - 0 1"};
        auto const found =
            find_legal_move(promotion, square::a7, square::b8, piece::knight);
        REQUIRE(found.has_value());
        auto const resolved = found.value_or(chesslib::move {});
        CHECK(resolved.promotion == static_cast<u8>(piece::knight));
        CHECK(resolved.capture == 1);
        CHECK_FALSE(find_legal_move(promotion, square::a7, square::a8));

        board pinned {"4r1k1/8/8/8/8/8/4R3/4K3 w - - 0 1"};
        CHECK_FALSE(find_legal_move(pinned, square::e2, square::f2));
        REQUIRE(find_legal_move(pinned, square::e2, square::e8));
    }

    SECTION("both overloads preserve board state and hash")
    {
        for (auto const* fen : {
                 "r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1",
                 "rnbqkbnr/ppp1pppp/8/3pP3/8/8/PPPP1PPP/RNBQKBNR w KQkq d6 0 1",
                 "1r6/P6k/8/8/8/8/8/4K3 w - - 0 1",
                 "4r1k1/8/8/8/8/8/4R3/4K3 w - - 0 1",
             }) {
            board b {fen};
            auto const before = b;
            auto const before_hash = b.hash();
            auto const moves = legal_moves(b);
            REQUIRE_FALSE(moves.empty());
            auto const expected = moves[0];
            auto const promotion = expected.promotion == 0
                ? piece::none
                : static_cast<piece>(expected.promotion);
            REQUIRE(find_legal_move(
                b, static_cast<square>(expected.source_square),
                static_cast<square>(expected.target_square), promotion));
            CHECK(b == before);
            CHECK(b.hash() == before_hash);
            CHECK(b.hash() == zobrist::hasher::recompute(b));

            CHECK_FALSE(find_legal_move(
                b, static_cast<square>(8), square::a8));
            CHECK(b == before);
            CHECK(b.hash() == before_hash);
            CHECK(b.hash() == zobrist::hasher::recompute(b));
        }
    }

    SECTION("const board is unchanged")
    {
        board const b;
        auto const initial = b.export_fen();
        REQUIRE(find_legal_move(b, square::g1, square::f3));
        CHECK(b.export_fen() == initial);
    }

    SECTION("matches every full-generator move")
    {
        for (auto const* fen : {
                 "r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1",
                 "rnbqkbnr/ppp1pppp/8/3pP3/8/8/PPPP1PPP/RNBQKBNR w KQkq d6 0 1",
                 "1r6/P6k/8/8/8/8/8/4K3 w - - 0 1",
             }) {
            board b {fen};
            for (auto const& expected : legal_moves(b)) {
                auto const promotion = expected.promotion == 0
                    ? piece::none
                    : static_cast<piece>(expected.promotion);
                auto const found = find_legal_move(
                    b, static_cast<square>(expected.source_square),
                    static_cast<square>(expected.target_square), promotion);
                REQUIRE(found.has_value());
                auto const resolved = found.value_or(chesslib::move {});
                CHECK(resolved.capture == expected.capture);
                CHECK(resolved.double_pawn == expected.double_pawn);
                CHECK(resolved.enpassant == expected.enpassant);
                CHECK(resolved.castling == expected.castling);
                CHECK(resolved.promotion == expected.promotion);
            }
        }
    }
}

TEST_CASE("SAN rejects non-pawn promotions without changing the board",
          "[library][san]")
{
    auto check = [](std::string_view fen,
                    std::string_view invalid,
                    std::string_view valid,
                    square src,
                    square tgt)
    {
        board b {fen};
        auto const original_fen = b.export_fen();
        auto const original_state = b.state();
        auto const original_hash = b.hash();
        auto unchanged = [&]
        {
            REQUIRE(b.export_fen() == original_fen);
            REQUIRE(b.state() == original_state);
            REQUIRE(b.hash() == original_hash);
            REQUIRE(zobrist::hasher::recompute(b) == original_hash);
        };

        auto const mutable_result = san::from_string(b, invalid);
        REQUIRE_FALSE(mutable_result.has_value());
        REQUIRE(mutable_result.error() == san::error::no_matching_move);
        unchanged();

        auto const const_result = san::from_string(std::as_const(b), invalid);
        REQUIRE_FALSE(const_result.has_value());
        REQUIRE(const_result.error() == san::error::no_matching_move);
        unchanged();

        san::replayer replay {b};
        auto const replay_result = replay.play(invalid);
        REQUIRE_FALSE(replay_result.has_value());
        REQUIRE(replay_result.error() == san::error::no_matching_move);
        unchanged();

        auto const legal = san::from_string(b, valid);
        REQUIRE(legal.has_value());
        REQUIRE(legal->source_square == src);
        REQUIRE(legal->target_square == tgt);
        REQUIRE(legal->promotion == 0);
        REQUIRE(san::to_string(b, *legal) == valid);
        unchanged();
    };

    SECTION("knight")
    {
        check("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
              "Nf3=Q",
              "Nf3",
              square::g1,
              square::f3);
    }
    SECTION("king")
    {
        check("4k3/8/8/8/8/8/8/4K3 w - - 7 12",
              "Kd2=Q",
              "Kd2",
              square::e1,
              square::d2);
    }
}

TEST_CASE("SAN legal pawn promotion remains accepted", "[library][san]")
{
    board b {"8/P6k/8/8/8/8/8/4K3 w - - 0 1"};
    auto const initial_fen = b.export_fen();
    auto const initial_state = b.state();
    auto const initial_hash = b.hash();

    for (auto const text : {"a8=Q", "a8Q"}) {
        auto const result = san::from_string(b, text);
        REQUIRE(result.has_value());
        REQUIRE(result->source_square == square::a7);
        REQUIRE(result->target_square == square::a8);
        REQUIRE(result->promotion == static_cast<u8>(piece::queen));
        auto const const_result = san::from_string(std::as_const(b), text);
        REQUIRE(const_result.has_value());
        REQUIRE(const_result->promotion == static_cast<u8>(piece::queen));
        REQUIRE(b.export_fen() == initial_fen);
        REQUIRE(b.state() == initial_state);
        REQUIRE(b.hash() == initial_hash);
    }

    san::replayer replay {b};
    auto const result = replay.play("a8=Q");
    REQUIRE(result.has_value());
    REQUIRE(b.piece_at(square::a8) == piece::queen);
    REQUIRE(b.piece_at(square::a7) == piece::none);
    REQUIRE(b.hash() == zobrist::hasher::recompute(b));
}

TEST_CASE("SAN disambiguation on a high-mobility board", "[library][san]")
{
    // This unreachable FEN has more than 256 pseudo-legal moves. Formatting
    // must inspect only pieces that can reach e6, not generate every move.
    board b {"QQQQQQnk/Q4Qpp/Q5QQ/Q6Q/Q6Q/Q6Q/Q6Q/QQQQKQQQ w - - 0 1"};
    auto const original = b;
    auto const original_hash = b.hash();
    auto const m = find_legal_move(b, square::f7, square::e6);
    REQUIRE(m.has_value());
    REQUIRE(b == original);
    REQUIRE(san::to_string(b, *m) == "Qfe6");
    REQUIRE(b == original);
    REQUIRE(b.hash() == original_hash);
    REQUIRE(b.hash() == zobrist::hasher::recompute(b));

    auto const parsed = san::from_string(b, "Qfe6");
    REQUIRE(parsed.has_value());
    REQUIRE(parsed->source_square == square::f7);
    REQUIRE(parsed->target_square == square::e6);
    REQUIRE(b == original);
    REQUIRE(b.hash() == original_hash);
}

TEST_CASE("san", "[library]")
{
    SECTION("to_string - quiet pawn push")
    {
        board b;
        auto m = uci::from_string(b, "e2e4").value();
        REQUIRE(san::to_string(b, m) == "e4");
    }

    SECTION("to_string - knight move")
    {
        board b;
        auto m = uci::from_string(b, "g1f3").value();
        REQUIRE(san::to_string(b, m) == "Nf3");
    }

    SECTION("to_string - pawn capture")
    {
        // after 1.e4 d5, exd5 is a pawn capture
        board b {
            "rnbqkbnr/ppp1pppp/8/3p4/4P3/8/PPPP1PPP/RNBQKBNR w KQkq d6 0 2"};
        auto m = uci::from_string(b, "e4d5").value();
        REQUIRE(san::to_string(b, m) == "exd5");
    }

    SECTION("to_string - en passant")
    {
        // white pawn on e5, black pawn just pushed d7-d5: en passant exd6
        board b {
            "rnbqkbnr/ppp1pppp/8/3pP3/8/8/PPPP1PPP/RNBQKBNR w KQkq d6 0 1"};
        auto m = uci::from_string(b, "e5d6").value();
        REQUIRE(san::to_string(b, m) == "exd6");
    }

    SECTION("to_string - promotion")
    {
        board b {"8/P6k/8/8/8/8/8/4K3 w - - 0 1"};
        auto m = uci::from_string(b, "a7a8q").value();
        REQUIRE(san::to_string(b, m) == "a8=Q");
    }

    SECTION("to_string - promotion with capture")
    {
        board b {"1r6/P6k/8/8/8/8/8/4K3 w - - 0 1"};
        auto m = uci::from_string(b, "a7b8q").value();
        REQUIRE(san::to_string(b, m) == "axb8=Q");
    }

    SECTION("to_string - kingside castle")
    {
        board b {"r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1"};
        auto m = uci::from_string(b, "e1g1").value();
        REQUIRE(san::to_string(b, m) == "O-O");
    }

    SECTION("to_string - queenside castle")
    {
        board b {"r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1"};
        auto m = uci::from_string(b, "e1c1").value();
        REQUIRE(san::to_string(b, m) == "O-O-O");
    }

    SECTION("to_string - check")
    {
        // Bxf7+ after 1.e4 e5 2.Bc4: bishop captures on f7, checking the king
        // on e8
        board b {
            "rnbqkbnr/pppp1ppp/8/4p3/2B1P3/8/PPPP1PPP/RNBQK1NR w KQkq - 0 1"};
        auto m = uci::from_string(b, "c4f7").value();
        REQUIRE(san::to_string(b, m) == "Bxf7+");
    }

    SECTION("to_string - checkmate")
    {
        // Scholar's mate: Qxf7#
        board b {
            "r1bqkb1r/pppp1ppp/2n2n2/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR w KQkq - 4 "
            "4"};
        auto m = uci::from_string(b, "h5f7").value();
        REQUIRE(san::to_string(b, m) == "Qxf7#");
    }

    SECTION("to_string - disambiguation by file")
    {
        // King on e4 so both rooks (a1, h1) can reach d1 unobstructed
        board b {"4k3/8/8/8/4K3/8/8/R6R w - - 0 1"};
        auto ra = uci::from_string(b, "a1d1").value();
        auto rh = uci::from_string(b, "h1d1").value();
        REQUIRE(san::to_string(b, ra) == "Rad1");
        REQUIRE(san::to_string(b, rh) == "Rhd1");
    }

    SECTION("to_string - disambiguation by rank")
    {
        // Two rooks on a-file (a5, a3); target a4 sits between them
        board b {"4k3/8/8/R7/8/R7/8/4K3 w - - 0 1"};
        auto r5 = uci::from_string(b, "a5a4").value();
        auto r3 = uci::from_string(b, "a3a4").value();
        REQUIRE(san::to_string(b, r5) == "R5a4");
        REQUIRE(san::to_string(b, r3) == "R3a4");
    }

    SECTION("from_string - quiet pawn push")
    {
        board b;
        auto result = san::from_string(b, "e4");
        REQUIRE(result.has_value());
        REQUIRE(result->source_square == square::e2);
        REQUIRE(result->target_square == square::e4);
        REQUIRE(result->double_pawn == 1);
    }

    SECTION("from_string - knight move")
    {
        board b;
        auto result = san::from_string(b, "Nf3");
        REQUIRE(result.has_value());
        REQUIRE(result->source_square == square::g1);
        REQUIRE(result->target_square == square::f3);
    }

    SECTION("from_string - strips check/mate suffix")
    {
        board b {
            "rnbqkbnr/pppp1ppp/8/4p3/2B1P3/8/PPPP1PPP/RNBQK1NR w KQkq - 0 1"};
        REQUIRE(san::from_string(b, "Qh5+").has_value());
        REQUIRE(san::from_string(b, "Qh5").has_value());
    }

    SECTION("from_string - castling")
    {
        board b {"r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1"};
        auto ks = san::from_string(b, "O-O");
        auto qs = san::from_string(b, "O-O-O");
        REQUIRE(ks.has_value());
        REQUIRE(qs.has_value());
        REQUIRE(ks->target_square == square::g1);
        REQUIRE(qs->target_square == square::c1);
    }

    SECTION("from_string - promotion")
    {
        board b {"8/P6k/8/8/8/8/8/4K3 w - - 0 1"};
        auto result = san::from_string(b, "a8=Q");
        REQUIRE(result.has_value());
        REQUIRE(result->promotion == static_cast<u8>(piece::queen));
        // also accept without =
        REQUIRE(san::from_string(b, "a8Q").has_value());
    }

    SECTION("from_string - disambiguation")
    {
        board b {"4k3/8/8/8/4K3/8/8/R6R w - - 0 1"};
        auto ra = san::from_string(b, "Rad1");
        auto rh = san::from_string(b, "Rhd1");
        REQUIRE(ra.has_value());
        REQUIRE(rh.has_value());
        REQUIRE(ra->source_square == square::a1);
        REQUIRE(rh->source_square == square::h1);
    }

    SECTION("from_string - errors")
    {
        board b;
        REQUIRE(san::from_string(b, "").error() == san::error::invalid_syntax);
        REQUIRE(san::from_string(b, "e9").error()
                == san::error::invalid_syntax);
        REQUIRE(san::from_string(b, "e5").error()
                == san::error::no_matching_move);
        REQUIRE(san::from_string(b, "Rd1").error()
                == san::error::no_matching_move);
    }

    SECTION("round-trip - all legal moves from starting position")
    {
        board b;
        for (auto const& m : legal_moves(b)) {
            auto const s = san::to_string(b, m);
            auto const result = san::from_string(b, s);
            REQUIRE(result.has_value());
            REQUIRE(result->source_square == m.source_square);
            REQUIRE(result->target_square == m.target_square);
            REQUIRE(result->promotion == m.promotion);
        }
    }

    SECTION("round-trip - position with promotions and castling")
    {
        board b {"r3k2r/pP4pp/8/8/8/8/PP4PP/R3K2R w KQkq - 0 1"};
        for (auto const& m : legal_moves(b)) {
            auto const s = san::to_string(b, m);
            auto const result = san::from_string(b, s);
            REQUIRE(result.has_value());
            REQUIRE(result->source_square == m.source_square);
            REQUIRE(result->target_square == m.target_square);
            REQUIRE(result->promotion == m.promotion);
        }
    }

    SECTION("from_string - pawn capture")
    {
        // after 1.e4 d5, exd5
        board b {
            "rnbqkbnr/ppp1pppp/8/3p4/4P3/8/PPPP1PPP/RNBQKBNR w KQkq d6 0 2"};
        auto result = san::from_string(b, "exd5");
        REQUIRE(result.has_value());
        REQUIRE(result->source_square == square::e4);
        REQUIRE(result->target_square == square::d5);
        REQUIRE(result->capture == 1);
    }

    SECTION("from_string - en passant")
    {
        // white d5-pawn, black just played e7-e5; white dxe6 en passant
        board b {
            "rnbqkbnr/pppp1ppp/8/3Pp3/8/8/PPP1PPPP/RNBQKBNR w KQkq e6 0 3"};
        auto result = san::from_string(b, "dxe6");
        REQUIRE(result.has_value());
        REQUIRE(result->source_square == square::d5);
        REQUIRE(result->target_square == square::e6);
        REQUIRE(result->capture == 1);
        REQUIRE(result->enpassant == 1);
    }

    SECTION("from_string - promotion capture")
    {
        // white pawn on a7 can capture rook on b8 and promote
        board b {"1r6/P6k/8/8/8/8/8/4K3 w - - 0 1"};
        auto result = san::from_string(b, "axb8=Q");
        REQUIRE(result.has_value());
        REQUIRE(result->source_square == square::a7);
        REQUIRE(result->target_square == square::b8);
        REQUIRE(result->capture == 1);
        REQUIRE(result->promotion == static_cast<u8>(piece::queen));
        // also without '='
        REQUIRE(san::from_string(b, "axb8Q").has_value());
    }

    SECTION("from_string - rank disambiguation")
    {
        // Two rooks on a-file, both can reach a4
        board b {"4k3/8/8/R7/8/R7/8/4K3 w - - 0 1"};
        auto r5 = san::from_string(b, "R5a4");
        auto r3 = san::from_string(b, "R3a4");
        REQUIRE(r5.has_value());
        REQUIRE(r3.has_value());
        REQUIRE(r5->source_square == square::a5);
        REQUIRE(r3->source_square == square::a3);
    }

    SECTION("from_string - full square disambiguation")
    {
        // Three queens that can all reach d4: need file+rank
        board b {"4k3/8/8/Q7/3Q4/8/Q7/4K3 w - - 0 1"};
        // Qa2d5 — queen on a2 to d5 with full source square given
        // (simpler: just verify the general round-trip works for all legal
        // moves)
        for (auto const& m : legal_moves(b)) {
            auto const s = san::to_string(b, m);
            auto const result = san::from_string(b, s);
            REQUIRE(result.has_value());
            REQUIRE(result->source_square == m.source_square);
            REQUIRE(result->target_square == m.target_square);
        }
    }

    SECTION("from_string - ambiguous SAN rejected")
    {
        // Two knights can both reach c3; bare "Nc3" is ambiguous
        board b {"4k3/8/8/8/8/8/8/1N1NK3 w - - 0 1"};
        auto result = san::from_string(b, "Nc3");
        REQUIRE(!result.has_value());
        REQUIRE(result.error() == san::error::ambiguous);
    }

    SECTION("san_replay - rejects illegal pinned move with single candidate")
    {
        board b {"4r1k1/8/8/8/8/8/4R3/4K3 w - - 0 1"};
        san::replayer replay {b};

        auto result = replay.play("Rd2");

        REQUIRE(!result.has_value());
        REQUIRE(result.error() == san::error::no_matching_move);
        REQUIRE(b.export_fen() == "4r1k1/8/8/8/8/8/4R3/4K3 w - - 0 1");
    }

    SECTION("from_string - black pawn moves")
    {
        board b {"rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq e3 0 1"};
        // Black pawn e7-e5
        auto e5 = san::from_string(b, "e5");
        REQUIRE(e5.has_value());
        REQUIRE(e5->source_square == square::e7);
        REQUIRE(e5->target_square == square::e5);
        REQUIRE(e5->double_pawn == 1);
        // Black pawn e7-e6
        auto e6 = san::from_string(b, "e6");
        REQUIRE(e6.has_value());
        REQUIRE(e6->source_square == square::e7);
        REQUIRE(e6->target_square == square::e6);
    }

    SECTION("round-trip - complex position (Kiwipete)")
    {
        board b {
            "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - "
            "0 1"};
        for (auto const& m : legal_moves(b)) {
            auto const s = san::to_string(b, m);
            auto const result = san::from_string(b, s);
            REQUIRE(result.has_value());
            REQUIRE(result->source_square == m.source_square);
            REQUIRE(result->target_square == m.target_square);
            REQUIRE(result->promotion == m.promotion);
        }
    }
}

TEST_CASE("SAN canonical resolver", "[library][san][canonical]")
{
    SECTION("exact canonical acceptance across round-trips")
    {
        for (auto const* fen : {
                 "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
                 "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
                 "6k1/8/8/8/8/Q7/8/Q1Q1K3 w - - 0 1",
                 "4k3/8/8/2PpP3/8/8/8/4K3 w - d6 0 1",
                 "8/8/8/k2pP2R/8/8/8/4K3 w - d6 0 1",
                 "4k3/8/8/8/8/8/4K3/4R3 w - - 0 1",
                 "r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1",
                 "4k3/P7/8/8/8/8/8/4K3 w - - 0 1",
             })
        {
            board b {fen};
            auto const saved = b;
            auto const saved_hash = b.hash();
            for (auto const& m : legal_moves(b)) {
                auto const expected = san::to_string(b, m);
                auto const r_mut = san::from_canonical_string(b, expected);
                REQUIRE(r_mut.has_value());
                REQUIRE(r_mut->source_square == m.source_square);
                REQUIRE(r_mut->target_square == m.target_square);
                REQUIRE(r_mut->promotion == m.promotion);
                REQUIRE(b == saved);
                REQUIRE(b.hash() == saved_hash);

                board const& cb = b;
                auto const r_const = san::from_canonical_string(cb, expected);
                REQUIRE(r_const.has_value());
                REQUIRE(r_const->source_square == m.source_square);
                REQUIRE(r_const->target_square == m.target_square);
                REQUIRE(r_const->promotion == m.promotion);
            }
        }
    }

    SECTION("error ordering and noncanonical matched payload")
    {
        board start;
        auto const check_fail = [](board& b, std::string_view s, san::canonical_error code,
                                   std::string_view expected_canonical = {}) {
            auto const saved = b;
            auto const saved_hash = b.hash();
            auto const res = san::from_canonical_string(b, s);
            REQUIRE_FALSE(res.has_value());
            REQUIRE(res.error().code == code);
            REQUIRE(b == saved);
            REQUIRE(b.hash() == saved_hash);
            if (code == san::canonical_error::noncanonical) {
                REQUIRE(res.error().matched.has_value());
                REQUIRE(san::to_string(b, *res.error().matched) == expected_canonical);
            } else {
                REQUIRE_FALSE(res.error().matched.has_value());
            }
        };

        // invalid_syntax precedes legality/ambiguity
        check_fail(start, "", san::canonical_error::invalid_syntax);
        check_fail(start, "+", san::canonical_error::invalid_syntax);
        check_fail(start, "e2e4", san::canonical_error::invalid_syntax);
        check_fail(start, "e4=Q", san::canonical_error::invalid_syntax);
        check_fail(start, "a8", san::canonical_error::invalid_syntax);
        check_fail(start, "a8Q", san::canonical_error::invalid_syntax);
        check_fail(start, "axc4", san::canonical_error::invalid_syntax);
        check_fail(start, "O-O++", san::canonical_error::invalid_syntax);

        // no_matching_move precedes noncanonical
        check_fail(start, "e5", san::canonical_error::no_matching_move);
        check_fail(start, "e5+", san::canonical_error::no_matching_move);
        check_fail(start, "O-O+", san::canonical_error::no_matching_move);

        // noncanonical on unique legal move
        check_fail(start, "Nf3+", san::canonical_error::noncanonical, "Nf3");
        check_fail(start, "Nxf3", san::canonical_error::noncanonical, "Nf3");
        check_fail(start, "Ngf3", san::canonical_error::noncanonical, "Nf3");
        check_fail(start, "N1f3", san::canonical_error::noncanonical, "Nf3");
        check_fail(start, "Ng1f3", san::canonical_error::noncanonical, "Nf3");

        // ambiguous precedes noncanonical (even with wrong x or +)
        board queens {"6k1/8/8/8/8/Q7/8/Q1Q1K3 w - - 0 1"};
        check_fail(queens, "Qb2", san::canonical_error::ambiguous);
        check_fail(queens, "Qxb2", san::canonical_error::ambiguous);
        check_fail(queens, "Qb2+", san::canonical_error::ambiguous);
        check_fail(queens, "Qab2", san::canonical_error::ambiguous);
        check_fail(queens, "Q1b2", san::canonical_error::ambiguous);
        check_fail(queens, "Qa3b2", san::canonical_error::noncanonical, "Q3b2");
        check_fail(queens, "Qc1b2", san::canonical_error::noncanonical, "Qcb2");
        check_fail(queens, "Q3b2+", san::canonical_error::noncanonical, "Q3b2");
        REQUIRE(san::from_canonical_string(queens, "Qa1b2").has_value());
        REQUIRE(san::from_canonical_string(queens, "Q3b2").has_value());
        REQUIRE(san::from_canonical_string(queens, "Qcb2").has_value());

        // king discovered check and castling check suffix
        board king_disc {"4k3/8/8/8/8/8/4K3/4R3 w - - 0 1"};
        REQUIRE(san::from_canonical_string(king_disc, "Kd2+").has_value());
        check_fail(king_disc, "Kd2", san::canonical_error::noncanonical, "Kd2+");
        check_fail(king_disc, "Kd2#", san::canonical_error::noncanonical, "Kd2+");
        check_fail(king_disc, "Ke3+", san::canonical_error::noncanonical, "Ke3");

        board castle_check {"5k2/8/8/8/8/8/8/4K2R w K - 0 1"};
        REQUIRE(san::from_canonical_string(castle_check, "O-O+").has_value());
        check_fail(castle_check, "O-O", san::canonical_error::noncanonical, "O-O+");
        check_fail(castle_check, "O-O#", san::canonical_error::noncanonical, "O-O+");
    }

    SECTION("board and hash restoration on reply-generation std::length_error")
    {
        // High-mobility position where Qg7+ gives check and reply generation overflows move_list.
        board b {"qqqqqqNK/q4Q1P/q5qq/q6q/q6q/q6q/q6q/kqqqqqqq w - - 0 1"};
        auto const saved = b;
        auto const saved_hash = b.hash();

        REQUIRE_THROWS_AS(san::from_canonical_string(b, "Qg7+"), std::length_error);
        REQUIRE(b == saved);
        REQUIRE(b.hash() == saved_hash);

        REQUIRE_THROWS_AS(san::from_canonical_string(b, "Qg7#"), std::length_error);
        REQUIRE(b == saved);
        REQUIRE(b.hash() == saved_hash);

        // Missing suffix on checking move is rejected before reply generation, leaving board/hash intact.
        auto const missing_suffix = san::from_canonical_string(b, "Qg7");
        REQUIRE_FALSE(missing_suffix.has_value());
        REQUIRE(missing_suffix.error().code == san::canonical_error::noncanonical);
        REQUIRE(missing_suffix.error().matched.has_value());
        REQUIRE(b == saved);
        REQUIRE(b.hash() == saved_hash);

        // to_string on mutable board also restores board and hash when reply generation throws.
        auto const qg7 = find_legal_move(b, square::f7, square::g7);
        REQUIRE(qg7.has_value());
        REQUIRE_THROWS_AS(san::to_string(b, *qg7), std::length_error);
        REQUIRE(b == saved);
        REQUIRE(b.hash() == saved_hash);

        // High-mobility overflow position (257 pseudo-legal Black replies after Ng8+) where
        // the checked Black king on a1 has an immediate legal flight square (Ka1-b1). Must
        // still throw std::length_error rather than short-circuiting before ruling out overflow.
        board flight_overflow {"qqqqqq1K/q4qQP/q4Nqq/q6q/q6q/q6q/q6q/k1qqqqqq w - - 0 1"};
        auto const flight_saved = flight_overflow;
        auto const flight_hash = flight_overflow.hash();
        REQUIRE_THROWS_AS(san::from_canonical_string(flight_overflow, "Ng8+"), std::length_error);
        REQUIRE(flight_overflow == flight_saved);
        REQUIRE(flight_overflow.hash() == flight_hash);
    }

    SECTION("a bound above capacity still allows checks when the full reply list fits")
    {
        board b {"qqqqqq1k/qqqq2pp/8/8/8/5Q2/5PPP/6K1 w - - 0 1"};
        auto const checking_move = find_legal_move(b, square::f3, square::f8);
        REQUIRE(checking_move.has_value());

        auto reply = b;
        move_maker {reply, *checking_move}.make();
        REQUIRE(reply.is_king_in_check());

        // The bound counts nine queens, two non-promoting pawns and one king;
        // blockers make the actual reply list fit even though the bound is 261.
        int queens = 0;
        int pawns = 0;
        for (int rank = 0; rank < 8; ++rank) {
            for (int file = 0; file < 8; ++file) {
                int const sq = 16 * rank + file;
                if (reply.color_at(sq) == color::black) {
                    queens += reply.piece_at(sq) == piece::queen;
                    pawns += reply.piece_at(sq) == piece::pawn;
                }
            }
        }
        REQUIRE(queens == 9);
        REQUIRE(pawns == 2);
        REQUIRE(27 * queens + 4 * pawns + 10 > move_list_capacity);
        move_list pseudo;
        move_generator {reply}.moves(pseudo);
        REQUIRE(pseudo.size() < move_list_capacity);
        REQUIRE_FALSE(legal_moves(reply).empty());

        auto const saved = b;
        REQUIRE(san::to_string(b, *checking_move) == "Qxf8+");
        REQUIRE(b == saved);
        auto const parsed = san::from_canonical_string(b, "Qxf8+");
        REQUIRE(parsed.has_value());
        REQUIRE(parsed->source_square == checking_move->source_square);
        REQUIRE(parsed->target_square == checking_move->target_square);
        REQUIRE(b == saved);
    }

    SECTION("targeted legal-reply existence matches full generator across check and mate motifs")
    {
        struct san_case {
            char const* fen;
            char const* san;
        };
        constexpr san_case cases[] {
            // Double check (Re6-e8 discovers Bb3): no king flight => mate even though Rd8 attacks e8
            {"3r2k1/6pp/4R3/8/8/1B6/8/6K1 w - - 0 1", "Re8#"},
            // Double check with king flight (Kg7) => check
            {"3r2k1/7p/4R3/8/8/1B6/8/6K1 w - - 0 1", "Re8+"},
            // Single check blocked ONLY by pawn double push (e7-e5)
            {"8/4p3/6PP/7k/R3B2P/4B1K1/8/8 w - - 0 1", "Ra5+"},
            // Same position without e7 pawn => mate
            {"8/8/6PP/7k/R3B2P/4B1K1/8/8 w - - 0 1", "Ra5#"},
            // En passant capture (cxd3 e.p.) of checking double-pushed pawn is the ONLY legal reply
            {"8/8/R7/2k5/P1p1P3/P3P3/1K1P4/8 w - - 0 1", "d4+"},
            // Same but c4 pawn is vertically pinned to c5 king by Rc1 => mate
            {"8/8/R7/2k5/P1p1P3/P3P3/1K1P4/2R5 w - - 0 1", "d4#"},
            // Pinned defender cannot capture single checker => mate
            {"4r1k1/5ppp/8/8/8/8/5PPP/4R1K1 w - - 0 1", "Rxe8#"},
            // Unpinned knight captures single checker => check
            {"4r1k1/5ppp/6n1/8/8/8/5PPP/4R1K1 w - - 0 1", "Rxe8+"},
            // Promotion-rank pawn captures checker (exf1=*) as only legal reply => check
            {"5R1K/8/8/8/8/8/4p1pp/7k w - - 0 1", "Rf1+"},
            // Promotion-rank pawn pushes (b1=*) to block checker as only legal reply => check
            {"R6K/8/8/8/8/8/1p4pp/7k w - - 0 1", "Ra1+"},
        };

        for (auto const& [fen, san_str] : cases) {
            CAPTURE(fen, san_str);
            board b {fen};
            auto const saved = b;
            auto const saved_hash = b.hash();

            auto const target_parsed = san::from_canonical_string(b, san_str);
            REQUIRE(target_parsed.has_value());
            REQUIRE(san::to_string(b, *target_parsed) == san_str);
            REQUIRE(b == saved);
            REQUIRE(b.hash() == saved_hash);

            // Verify EVERY legal move in each position agrees between san::to_string,
            // san::from_canonical_string, and full legal_moves() checkmate detection.
            for (auto const& m : legal_moves(b)) {
                auto const formatted = san::to_string(b, m);
                REQUIRE(b == saved);
                REQUIRE(b.hash() == saved_hash);

                move_maker mm {b, m};
                mm.make();
                bool const expected_check = b.is_king_in_check();
                bool const expected_mate = expected_check && legal_moves(b).empty();
                mm.undo();

                if (expected_mate) {
                    REQUIRE(formatted.back() == '#');
                } else if (expected_check) {
                    REQUIRE(formatted.back() == '+');
                } else {
                    REQUIRE(formatted.back() != '+');
                    REQUIRE(formatted.back() != '#');
                }

                auto const parsed = san::from_canonical_string(b, formatted);
                REQUIRE(parsed.has_value());
                REQUIRE(parsed->source_square == m.source_square);
                REQUIRE(parsed->target_square == m.target_square);
                REQUIRE(parsed->promotion == m.promotion);
                REQUIRE(b == saved);
                REQUIRE(b.hash() == saved_hash);
            }
        }
    }
}

TEST_CASE("move codec", "[library]")
{
    using namespace codec;

    auto roundtrip = [](move m)
    {
        auto const decoded = decode(encode(m));
        REQUIRE(decoded.source_square == m.source_square);
        REQUIRE(decoded.target_square == m.target_square);
        REQUIRE(decoded.promotion == m.promotion);
        REQUIRE(decoded.capture == m.capture);
        REQUIRE(decoded.double_pawn == m.double_pawn);
        REQUIRE(decoded.enpassant == m.enpassant);
        REQUIRE(decoded.castling == m.castling);
    };

    SECTION("quiet move")
    {
        roundtrip(move {.source_square = square::e2,
                        .target_square = square::e3,
                        .promotion = 0,
                        .capture = 0,
                        .double_pawn = 0,
                        .enpassant = 0,
                        .castling = 0});
    }

    SECTION("double pawn push")
    {
        roundtrip(move {.source_square = square::e2,
                        .target_square = square::e4,
                        .promotion = 0,
                        .capture = 0,
                        .double_pawn = 1,
                        .enpassant = 0,
                        .castling = 0});
    }

    SECTION("capture")
    {
        roundtrip(move {.source_square = square::d4,
                        .target_square = square::e5,
                        .promotion = 0,
                        .capture = 1,
                        .double_pawn = 0,
                        .enpassant = 0,
                        .castling = 0});
    }

    SECTION("en passant")
    {
        roundtrip(move {.source_square = square::e5,
                        .target_square = square::d6,
                        .promotion = 0,
                        .capture = 1,
                        .double_pawn = 0,
                        .enpassant = 1,
                        .castling = 0});
    }

    SECTION("kingside castle")
    {
        roundtrip(move {.source_square = square::e1,
                        .target_square = square::g1,
                        .promotion = 0,
                        .capture = 0,
                        .double_pawn = 0,
                        .enpassant = 0,
                        .castling = 1});
    }

    SECTION("queenside castle")
    {
        roundtrip(move {.source_square = square::e1,
                        .target_square = square::c1,
                        .promotion = 0,
                        .capture = 0,
                        .double_pawn = 0,
                        .enpassant = 0,
                        .castling = 1});
    }

    SECTION("promotions (quiet)")
    {
        for (auto p : {piece::knight, piece::bishop, piece::rook, piece::queen})
        {
            roundtrip(move {.source_square = square::a7,
                            .target_square = square::a8,
                            .promotion = static_cast<u8>(p),
                            .capture = 0,
                            .double_pawn = 0,
                            .enpassant = 0,
                            .castling = 0});
        }
    }

    SECTION("promotions (capture)")
    {
        for (auto p : {piece::knight, piece::bishop, piece::rook, piece::queen})
        {
            roundtrip(move {.source_square = square::a7,
                            .target_square = square::b8,
                            .promotion = static_cast<u8>(p),
                            .capture = 1,
                            .double_pawn = 0,
                            .enpassant = 0,
                            .castling = 0});
        }
    }

    SECTION("round-trip - all legal moves from starting position")
    {
        board b;
        for (auto const& m : legal_moves(b)) {
            roundtrip(m);
        }
    }
}

TEST_CASE("move_list is a fixed-capacity, inline-storage static_vector", "[library][move_list]")
{
    static_assert(std::is_same_v<move_list, static_vector<move, 256>>);
    static_assert(move_list_capacity == 256);
    static_assert(move_list::capacity() == 256);
    static_assert(std::ranges::contiguous_range<move_list>);
    // The list is stored inline in its owner.
    static_assert(sizeof(move_list) < 256 * sizeof(move) + 2 * sizeof(void*));

    board b;
    auto const moves = legal_moves(b);
    REQUIRE(moves.size() == 20);
    CHECK(moves.capacity() == 256);
    CHECK_FALSE(moves.empty());
    CHECK(moves.end() - moves.begin() == 20);

    // Copies are independent and compare element-wise with the original.
    auto copy = moves;
    REQUIRE(copy.size() == moves.size());
    copy[0].capture = 1;
    CHECK(moves[0].capture == 0);
    for (std::size_t i = 1; i < moves.size(); ++i) {
        CHECK(copy[i].source_square == moves[i].source_square);
        CHECK(copy[i].target_square == moves[i].target_square);
    }

    // A list returned from legal_moves can be moved and reused.
    auto moved = std::move(copy);
    CHECK(moved.size() == 20);
    CHECK(copy.empty());  // NOLINT(bugprone-use-after-move): documented moved-from state
    moved.clear();
    CHECK(moved.empty());
    move_generator {b}.moves(moved);
    CHECK(moved.size() == 20);
}

TEST_CASE("move_list holds the largest known legal move count", "[library][move_list]")
{
    // 218 legal moves: the maximum known for any reachable position.
    board b {"R6R/3Q4/1Q4Q1/4Q3/2Q4Q/Q4Q2/pp1Q4/kBNN1KB1 w - - 0 1"};
    auto const moves = legal_moves(b);
    CHECK(moves.size() == 218);
    CHECK(moves.size() <= moves.capacity());
}

TEST_CASE("move generation reports pseudo-legal overflow instead of growing or truncating",
          "[library][move_list]")
{
    // An (unreachable) position with 265 pseudo-legal moves, more than the
    // fixed move_list capacity of 256. Generation must fail deterministically
    // and leave the board untouched.
    constexpr auto fen = "QQQQQQNk/Q5RN/Q6Q/Q6Q/Q6Q/Q6Q/Q6Q/KQQQQQQQ w - - 0 1";
    board b {fen};
    auto const before = b;

    move_list moves;
    CHECK_THROWS_AS(move_generator {b}.moves(moves), std::length_error);
    CHECK(moves.size() == move_list_capacity);  // filled to capacity, nothing beyond
    CHECK(b == before);

    CHECK_THROWS_AS(legal_moves(b), std::length_error);
    CHECK(b == before);
    CHECK_THROWS_AS(chesslib::perft(fen, 1), std::length_error);

    // The failure does not poison later use of the board or the list.
    CHECK(legal_moves(board {}).size() == 20);
    move_generator {board {}}.moves(moves);
    CHECK(moves.size() == 20);
}

}  // namespace chesslib::test
