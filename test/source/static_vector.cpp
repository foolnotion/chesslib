#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <new>
#include <ranges>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <chesslib/core/static_vector.hpp>

// This translation unit is its own executable because it replaces the global
// allocation functions to prove that static_vector's successful operations
// never allocate. (Overflow reporting throws std::length_error, which may
// allocate, so it is deliberately not covered by that claim.)
namespace
{
std::atomic<std::size_t> allocation_count {0};
}

void* operator new(std::size_t size)
{
    allocation_count.fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(size == 0 ? 1 : size)) {
        return p;
    }
    throw std::bad_alloc {};
}

void operator delete(void* p) noexcept
{
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept
{
    std::free(p);
}

namespace
{
using chesslib::static_vector;

// Counts every construction/destruction so lifetime bugs (leaks, double
// destruction, constructing unused capacity) are observable.
struct tracked
{
    static inline int alive = 0;
    static inline int constructed = 0;

    int value;
    bool moved_from = false;

    explicit tracked(int v)
        : value(v)
    {
        ++alive;
        ++constructed;
    }
    tracked(tracked const& o)
        : value(o.value)
    {
        ++alive;
        ++constructed;
    }
    tracked(tracked&& o) noexcept
        : value(o.value)
    {
        o.moved_from = true;
        ++alive;
        ++constructed;
    }
    auto operator=(tracked const& o) -> tracked&
    {
        value = o.value;
        moved_from = false;
        return *this;
    }
    auto operator=(tracked&& o) noexcept -> tracked&
    {
        value = o.value;
        moved_from = false;
        o.moved_from = true;
        return *this;
    }
    ~tracked() { --alive; }
};

struct nothrow_copyable
{
    int value;
    nothrow_copyable(nothrow_copyable const&) noexcept = default;
    auto operator=(nothrow_copyable const&) noexcept
        -> nothrow_copyable& = default;
};

struct throwing_move
{
    int value = 0;
    throwing_move() = default;
    throwing_move(throwing_move const&) = default;
    throwing_move(throwing_move&&) noexcept(false) {}
    auto operator=(throwing_move const&) -> throwing_move& = default;
    auto operator=(throwing_move&&) noexcept(false) -> throwing_move&
    {
        return *this;
    }
};

struct alignas(64) over_aligned
{
    int value;
};

struct pair_arg
{
    int a;
    std::string b;
    pair_arg(int a_, std::string b_)
        : a(a_)
        , b(std::move(b_))
    {
    }
};

auto allocations() -> std::size_t
{
    return allocation_count.load(std::memory_order_relaxed);
}

template<std::size_t N>
auto filled(int count) -> static_vector<tracked, N>
{
    static_vector<tracked, N> v;
    for (int i = 0; i < count; ++i) {
        v.emplace_back(i);
    }
    return v;
}
}  // namespace

static_assert(std::is_nothrow_default_constructible_v<static_vector<int, 4>>);
static_assert(std::is_nothrow_move_constructible_v<static_vector<int, 4>>);
static_assert(std::is_nothrow_move_assignable_v<static_vector<int, 4>>);
static_assert(std::is_nothrow_move_constructible_v<static_vector<tracked, 4>>);
static_assert(std::is_nothrow_copy_constructible_v<static_vector<int, 4>>);
static_assert(std::is_nothrow_copy_assignable_v<static_vector<int, 4>>);
static_assert(std::is_nothrow_destructible_v<static_vector<tracked, 4>>);
// Lifecycle noexcept follows T: tracked's copy operations may throw, its move
// operations may not.
static_assert(!std::is_nothrow_copy_constructible_v<static_vector<tracked, 4>>);
static_assert(!std::is_nothrow_copy_assignable_v<static_vector<tracked, 4>>);
static_assert(std::is_nothrow_move_assignable_v<static_vector<tracked, 4>>);
static_assert(
    std::is_nothrow_copy_constructible_v<static_vector<nothrow_copyable, 4>>);
static_assert(
    std::is_nothrow_copy_assignable_v<static_vector<nothrow_copyable, 4>>);
static_assert(
    !std::is_nothrow_move_constructible_v<static_vector<throwing_move, 4>>);
static_assert(
    !std::is_nothrow_move_assignable_v<static_vector<throwing_move, 4>>);
// Observers, accessors and clear never throw; insertion may (capacity
// overflow).
namespace
{
using sv4 = static_vector<int, 4>;
}  // namespace
static_assert(noexcept(std::declval<sv4&>().size()));
static_assert(noexcept(std::declval<sv4 const&>().empty()));
static_assert(noexcept(sv4::capacity()));
static_assert(noexcept(sv4::max_size()));
static_assert(noexcept(std::declval<sv4&>().data()));
static_assert(noexcept(std::declval<sv4 const&>().data()));
static_assert(noexcept(std::declval<sv4&>()[0]));
static_assert(noexcept(std::declval<sv4 const&>()[0]));
static_assert(noexcept(std::declval<sv4&>().begin()));
static_assert(noexcept(std::declval<sv4 const&>().begin()));
static_assert(noexcept(std::declval<sv4 const&>().cbegin()));
static_assert(noexcept(std::declval<sv4&>().end()));
static_assert(noexcept(std::declval<sv4 const&>().end()));
static_assert(noexcept(std::declval<sv4 const&>().cend()));
static_assert(noexcept(std::declval<sv4&>().clear()));
static_assert(!noexcept(std::declval<sv4&>().push_back(0)));
static_assert(!noexcept(std::declval<sv4&>().emplace_back(0)));
static_assert(std::ranges::contiguous_range<static_vector<int, 4>>);
static_assert(std::ranges::sized_range<static_vector<int, 4> const>);
static_assert(static_vector<int, 7>::capacity() == 7);
static_assert(static_vector<int, 7>::max_size() == 7);
// The storage is inline: one size counter on top of the elements.
static_assert(sizeof(static_vector<char, 100>)
              <= 100 + sizeof(std::size_t) + alignof(std::size_t));

TEST_CASE("static_vector: empty by default", "[static_vector]")
{
    static_vector<int, 4> v;
    CHECK(v.empty());
    CHECK(v.size() == 0);
    CHECK(v.capacity() == 4);
    CHECK(v.max_size() == 4);
    CHECK(v.begin() == v.end());
    CHECK(static_vector<int, 4> {}.empty());
}

TEST_CASE("static_vector: push_back and indexing", "[static_vector]")
{
    static_vector<int, 4> v;
    int lvalue = 7;
    v.push_back(lvalue);
    v.push_back(8);
    v.push_back({9});
    CHECK(v.size() == 3);
    CHECK_FALSE(v.empty());
    CHECK(v[0] == 7);
    CHECK(v[1] == 8);
    CHECK(v[2] == 9);
    CHECK(v.end() - v.begin() == 3);
    CHECK(v.data() == v.begin());

    auto const& cv = v;
    CHECK(cv[2] == 9);
    int sum = 0;
    for (int x : cv) {
        sum += x;
    }
    CHECK(sum == 24);

    v[1] = 80;
    CHECK(v[1] == 80);
}

TEST_CASE(
    "static_vector: emplace_back constructs in place and returns the element",
    "[static_vector]")
{
    static_vector<pair_arg, 2> v;
    auto& r = v.emplace_back(3, "three");
    CHECK(&r == &v[0]);
    CHECK(r.a == 3);
    CHECK(r.b == "three");
    CHECK(v.emplace_back(4, "four").a == 4);
    CHECK(v.size() == 2);
}

TEST_CASE("static_vector: inserting an element of itself is well defined",
          "[static_vector]")
{
    static_vector<std::string, 3> v;
    v.push_back(
        "a fairly long string that does not fit in the small-string buffer");
    v.push_back(v[0]);
    CHECK(v[0] == v[1]);
    CHECK(v.size() == 2);
}

TEST_CASE("static_vector: clear keeps capacity and allows reuse",
          "[static_vector]")
{
    static_vector<int, 3> v;
    v.push_back(1);
    v.push_back(2);
    v.clear();
    CHECK(v.empty());
    CHECK(v.capacity() == 3);
    v.push_back(5);
    v.push_back(6);
    v.push_back(7);
    CHECK(v.size() == 3);
    CHECK(v[0] == 5);
    CHECK(v[2] == 7);
}

TEST_CASE(
    "static_vector: capacity violation throws std::length_error and changes "
    "nothing",
    "[static_vector]")
{
    tracked::alive = 0;
    {
        static_vector<tracked, 3> v;
        for (int i = 0; i < 3; ++i) {
            v.emplace_back(i);
        }
        auto const* const before = v.data();
        auto const constructed_before = tracked::constructed;

        tracked extra {99};
        CHECK_THROWS_AS(v.push_back(extra), std::length_error);
        CHECK_THROWS_AS(v.push_back(tracked {100}), std::length_error);
        CHECK_THROWS_AS(v.emplace_back(101), std::length_error);

        // No element was constructed for the failed insertions (the two
        // temporaries/locals above account for the only constructions).
        CHECK(tracked::constructed == constructed_before + 2);
        CHECK(v.size() == 3);
        CHECK(v.data() == before);
        for (int i = 0; i < 3; ++i) {
            CHECK(v[static_cast<std::size_t>(i)].value == i);
        }
    }
    CHECK(tracked::alive == 0);
}

TEST_CASE("static_vector: capacity violation does not depend on NDEBUG",
          "[static_vector]")
{
    // This test target is built in whatever configuration the suite uses; the
    // check must hold in Release (NDEBUG) as well as Debug.
    static_vector<int, 1> v;
    v.push_back(1);
    CHECK_THROWS_AS(v.push_back(2), std::length_error);
    CHECK_THROWS_WITH(v.push_back(2),
                      "chesslib::static_vector: capacity exceeded");
}

TEST_CASE("static_vector: successful operations do not allocate",
          "[static_vector]")
{
    auto const before = allocations();
    std::size_t final_size = 0;
    {
        static_vector<int, 256> v;
        for (int i = 0; i < 256; ++i) {
            v.push_back(i);
        }
        auto copy = v;
        auto moved = std::move(copy);
        static_vector<int, 256> assigned;
        assigned = v;
        assigned = std::move(moved);
        assigned.clear();
        final_size = v.size();
    }
    CHECK(allocations() == before);
    CHECK(final_size == 256);
}

TEST_CASE("static_vector: copy copies only live elements and is independent",
          "[static_vector]")
{
    tracked::alive = 0;
    {
        auto a = filled<8>(3);
        auto const constructed_before = tracked::constructed;
        static_vector<tracked, 8> b {a};
        CHECK(tracked::constructed == constructed_before + 3);  // not 8
        CHECK(tracked::alive == 6);
        REQUIRE(b.size() == 3);
        CHECK(b[2].value == 2);
        b[0].value = 100;
        CHECK(a[0].value == 0);
    }
    CHECK(tracked::alive == 0);
}

TEST_CASE("static_vector: move leaves the source empty and transfers elements",
          "[static_vector]")
{
    tracked::alive = 0;
    {
        auto a = filled<8>(4);
        static_vector<tracked, 8> b {std::move(a)};
        CHECK(a.empty());  // NOLINT(bugprone-use-after-move): documented
                           // moved-from state
        REQUIRE(b.size() == 4);
        CHECK(b[3].value == 3);
        CHECK(tracked::alive == 4);  // the moved-from elements were destroyed
    }
    CHECK(tracked::alive == 0);
}

TEST_CASE("static_vector: copy assignment", "[static_vector]")
{
    tracked::alive = 0;
    {
        auto small = filled<8>(2);
        auto large = filled<8>(5);

        auto g =
            small;  // grow: assign over the common prefix, construct the tail
        g = large;
        REQUIRE(g.size() == 5);
        for (std::size_t i = 0; i < 5; ++i) {
            CHECK(g[i].value == static_cast<int>(i));
        }

        auto s = large;  // shrink: destroy the tail
        s = small;
        REQUIRE(s.size() == 2);
        CHECK(tracked::alive == 2 + 5 + 5 + 2);

        auto& self = s;
        s = self;  // self-assignment is a no-op
        REQUIRE(s.size() == 2);
        CHECK(s[1].value == 1);

        auto e = filled<8>(0);
        s = e;
        CHECK(s.empty());
    }
    CHECK(tracked::alive == 0);
}

TEST_CASE("static_vector: move assignment", "[static_vector]")
{
    tracked::alive = 0;
    {
        auto small = filled<8>(2);
        auto large = filled<8>(5);

        small = std::move(large);
        CHECK(large.empty());  // NOLINT(bugprone-use-after-move)
        REQUIRE(small.size() == 5);
        CHECK(small[4].value == 4);
        CHECK(tracked::alive == 5);

        auto other = filled<8>(1);
        small = std::move(other);
        REQUIRE(small.size() == 1);
        CHECK(small[0].value == 0);
        CHECK(tracked::alive == 1);

        auto& self = small;
        small = std::move(self);  // self-move leaves the container valid
        CHECK(small.size() == 1);
    }
    CHECK(tracked::alive == 0);
}

TEST_CASE(
    "static_vector: destruction and clear destroy exactly the live elements",
    "[static_vector]")
{
    tracked::alive = 0;
    {
        static_vector<tracked, 16> v;
        CHECK(tracked::alive == 0);  // unused capacity is never constructed
        for (int i = 0; i < 5; ++i) {
            v.emplace_back(i);
        }
        CHECK(tracked::alive == 5);
        v.clear();
        CHECK(tracked::alive == 0);
        v.emplace_back(1);
        CHECK(tracked::alive == 1);
    }
    CHECK(tracked::alive == 0);
}

TEST_CASE("static_vector: elements honour over-alignment", "[static_vector]")
{
    static_vector<over_aligned, 5> v;
    for (int i = 0; i < 5; ++i) {
        v.push_back(over_aligned {i});
    }
    for (std::size_t i = 0; i < v.size(); ++i) {
        CHECK(reinterpret_cast<std::uintptr_t>(&v[i]) % alignof(over_aligned)
              == 0);
        CHECK(v[i].value == static_cast<int>(i));
    }
    static_assert(alignof(static_vector<over_aligned, 5>)
                  >= alignof(over_aligned));

    auto copy = v;
    CHECK(reinterpret_cast<std::uintptr_t>(copy.data()) % alignof(over_aligned)
          == 0);
    CHECK(copy[4].value == 4);
}

TEST_CASE(
    "static_vector: copy of a full vector, and of a move-only element type",
    "[static_vector]")
{
    static_vector<int, 4> full;
    for (int i = 0; i < 4; ++i) {
        full.push_back(i);
    }
    auto copy = full;
    REQUIRE(copy.size() == 4);
    CHECK_THROWS_AS(copy.push_back(4), std::length_error);

    static_vector<std::unique_ptr<int>, 3> owners;
    owners.push_back(std::make_unique<int>(1));
    owners.emplace_back(new int {2});
    auto moved = std::move(owners);
    REQUIRE(moved.size() == 2);
    CHECK(*moved[1] == 2);
    CHECK(owners.empty());  // NOLINT(bugprone-use-after-move)

    static_vector<std::unique_ptr<int>, 3> assigned;
    assigned.push_back(std::make_unique<int>(9));
    assigned = std::move(moved);
    REQUIRE(assigned.size() == 2);
    CHECK(*assigned[0] == 1);
}
