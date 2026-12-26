#ifndef CHESSLIB_CORE_STATIC_VECTOR_HPP
#define CHESSLIB_CORE_STATIC_VECTOR_HPP

#include <cstddef>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace chesslib
{

namespace detail
{

// Thrown by static_vector when an insertion would exceed its capacity. Kept out
// of line from the insertion paths so they stay small.
[[noreturn]] inline void static_vector_capacity_exceeded()
{
    throw std::length_error {"chesslib::static_vector: capacity exceeded"};
}

}  // namespace detail

// A contiguous, fixed-capacity sequence of at most N objects of type T. The
// elements live inside the object itself, so a static_vector never allocates
// storage for its elements, and its successful operations perform no dynamic
// allocation of their own.
//
// Only the operations chesslib needs are provided:
//   * construction, copy, move and destruction (only the live elements are
//     constructed, copied, moved or destroyed; the unused capacity is never
//     initialised). Default construction, clear and destruction never throw;
//     copy and move are noexcept exactly when T's copy/move construction and
//     assignment are. push_back and emplace_back are never noexcept: they
//     throw on overflow;
//   * clear, push_back, emplace_back;
//   * begin/end (raw pointers), data, operator[];
//   * size, empty, capacity, max_size.
//
// Capacity violation: push_back and emplace_back on a full static_vector throw
// std::length_error. The check is unconditional (it does not depend on NDEBUG
// or any other build setting). The container is left unchanged (strong
// guarantee) and no element is constructed. There is no silent truncation and
// no undefined behaviour. Reporting the error is the one path that may
// allocate: constructing the std::length_error exception object (and its
// message) is allowed to use dynamic memory, so the overflow path is not
// allocation-free and not guaranteed to succeed under memory exhaustion.
//
// operator[] has the same precondition as std::vector::operator[]: the index
// must be less than size().
//
// Iterators and references are invalidated only by operations that destroy the
// referenced element (clear, assignment, destruction); inserting never moves
// existing elements, so push_back(v[0]) is well defined.
//
// A moved-from static_vector is left empty.
template<class T, std::size_t N>
class static_vector
{
    static_assert(N > 0, "static_vector capacity must be positive");
    static_assert(std::is_object_v<T> && !std::is_const_v<T>
                      && !std::is_volatile_v<T>,
                  "static_vector requires a non-cv-qualified object type");
    static_assert(std::is_nothrow_destructible_v<T>,
                  "static_vector requires a nothrow destructible type");

  public:
    using value_type = T;
    using size_type = std::size_t;
    using difference_type = std::ptrdiff_t;
    using reference = T&;
    using const_reference = T const&;
    using pointer = T*;
    using const_pointer = T const*;
    using iterator = T*;
    using const_iterator = T const*;

    // The storage is deliberately left uninitialised (this constructor is user
    // provided, so `static_vector v{};` does not zero it either).
    static_vector() noexcept
        : size_ {0}
    {
    }

    static_vector(static_vector const& other) noexcept(
        std::is_nothrow_copy_constructible_v<T>)
        : size_ {0}
    {
        std::uninitialized_copy(other.begin(), other.end(), data());
        size_ = other.size_;
    }

    static_vector(static_vector&& other) noexcept(
        std::is_nothrow_move_constructible_v<T>)
        : size_ {0}
    {
        std::uninitialized_move(other.begin(), other.end(), data());
        size_ = other.size_;
        other.clear();
    }

    auto operator=(static_vector const& other) noexcept(
        std::is_nothrow_copy_constructible_v<T>
        && std::is_nothrow_copy_assignable_v<T>) -> static_vector&
    {
        if (this != &other) {
            assign_from(other.begin(), other.end());
        }
        return *this;
    }

    auto operator=(static_vector&& other) noexcept(
        std::is_nothrow_move_constructible_v<T>
        && std::is_nothrow_move_assignable_v<T>) -> static_vector&
    {
        if (this != &other) {
            assign_from(std::make_move_iterator(other.begin()),
                        std::make_move_iterator(other.end()));
            other.clear();
        }
        return *this;
    }

    ~static_vector() { std::destroy(begin(), end()); }

    // ---- capacity ----
    [[nodiscard]] auto size() const noexcept -> size_type { return size_; }
    [[nodiscard]] auto empty() const noexcept -> bool { return size_ == 0; }
    [[nodiscard]] static constexpr auto capacity() noexcept -> size_type
    {
        return N;
    }
    [[nodiscard]] static constexpr auto max_size() noexcept -> size_type
    {
        return N;
    }

    // ---- element access / iteration ----
    [[nodiscard]] auto data() noexcept -> pointer { return items_; }
    [[nodiscard]] auto data() const noexcept -> const_pointer { return items_; }

    [[nodiscard]] auto operator[](size_type i) noexcept -> reference
    {
        return items_[i];
    }
    [[nodiscard]] auto operator[](size_type i) const noexcept -> const_reference
    {
        return items_[i];
    }

    [[nodiscard]] auto begin() noexcept -> iterator { return items_; }
    [[nodiscard]] auto begin() const noexcept -> const_iterator
    {
        return items_;
    }
    [[nodiscard]] auto cbegin() const noexcept -> const_iterator
    {
        return items_;
    }
    [[nodiscard]] auto end() noexcept -> iterator { return items_ + size_; }
    [[nodiscard]] auto end() const noexcept -> const_iterator
    {
        return items_ + size_;
    }
    [[nodiscard]] auto cend() const noexcept -> const_iterator
    {
        return items_ + size_;
    }

    // ---- modifiers ----
    auto clear() noexcept -> void
    {
        std::destroy(begin(), end());
        size_ = 0;
    }

    template<class... Args>
    auto emplace_back(Args&&... args) -> reference
    {
        if (size_ == N) {
            detail::static_vector_capacity_exceeded();
        }
        auto* const slot =
            std::construct_at(items_ + size_, std::forward<Args>(args)...);
        ++size_;
        return *slot;
    }

    auto push_back(T const& value) -> void { emplace_back(value); }
    auto push_back(T&& value) -> void { emplace_back(std::move(value)); }

  private:
    // Replaces the contents with [first, last). The source never aliases *this.
    template<class It>
    auto assign_from(It first, It last) -> void
    {
        auto const count = static_cast<size_type>(std::distance(first, last));
        auto const common = count < size_ ? count : size_;
        for (size_type i = 0; i < common; ++i, ++first) {
            items_[i] = *first;
        }
        if (count > size_) {
            std::uninitialized_copy(first, last, items_ + size_);
        } else {
            std::destroy(items_ + count, items_ + size_);
        }
        size_ = count;
    }

    // `items_` is a union member so that it is correctly aligned for T and none
    // of its elements are constructed or destroyed implicitly; the live prefix
    // [0, size_) is managed by hand.
    union
    {
        T items_[N];
    };
    size_type size_;
};

}  // namespace chesslib

#endif
