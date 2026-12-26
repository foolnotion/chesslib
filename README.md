# chesslib

A C++20 chess rules and move-generation library. Originally developed as a
live-coded teaching example for a chess programming university lecture.

## Features

- 0x88 board encoding with bit-packed move representation
- Pseudo-legal move generation with legality filtering
- FEN parsing and serialisation (`tl::expected`-based error handling)
- UCI move parsing
- Incremental Zobrist hashing
- Perft testing utilities

## Dependencies

All dependencies are managed via the [Nix](https://nixos.org/) flake:

| Library | Role | Visibility |
|---|---|---|
| [fmt](https://github.com/fmtlib/fmt) | Formatting | Private |
| [libassert](https://github.com/jeremy-rifkin/libassert) | Assertions | Private |
| [magic-enum](https://github.com/Neargye/magic_enum) | Enum reflection | Public |
| [tl-expected](https://github.com/TartanLlama/expected) | Error handling | Public |
| [mdspan](https://github.com/kokkos/mdspan) | Zobrist table layout | Private |
| [unordered-dense](https://github.com/martinus/unordered_dense) | Hash containers | Public |

## Building

```sh
nix develop --command cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
nix develop --command cmake --build build
```

To build and run tests:

```sh
nix develop --command cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -Dchesslib_DEVELOPER_MODE=ON
nix develop --command cmake --build build
nix develop --command ctest --test-dir build --output-on-failure
```

To verify the installed package can be consumed via `find_package`:

```sh
nix develop --command cmake --install build --prefix "$PWD/install"
nix develop --command cmake -S test/package-install -B build/package-install -DCMAKE_PREFIX_PATH="$PWD/install"
nix develop --command cmake --build build/package-install
./build/package-install/chesslib_package_smoke
```

The same check covers a shared-library install: configure the library with `-DBUILD_SHARED_LIBS=ON` before installing, and use a separate build directory and install prefix. Every out-of-line symbol that the public API exposes to consumers is marked `CHESSLIB_EXPORT` (the `san::detail` helpers are internal and are not), so the package consumer links against the shared library without extra flags. On Windows the consumer additionally needs the install prefix's `bin` directory (and the directories of the DLLs chesslib links against) on `PATH` to load the DLL at runtime; CI exercises this on Windows and macOS as well as Linux.

The installed package's version policy is checked by `test/package-install/check_version_compat.cmake` (`cmake -DINSTALL_PREFIX=<prefix> -P test/package-install/check_version_compat.cmake`).

## Versioning

Until 1.0 the minor version is the compatibility boundary: the CMake package is only compatible with requests for the same `<major>.<minor>` series (`find_package(chesslib 0.2)` accepts 0.2.x but not 0.1.x or 0.3.x) and the shared library's soname includes the minor version (`libchesslib.so.0.2`). Version 0.2.0 replaced `gch::small_vector` in the public `move_list` with the header-only `chesslib::static_vector`, which changes the type's layout, so consumers of 0.1.x must be rebuilt and request `0.2`.

## Move list

`chesslib::move_list` is `chesslib::static_vector<chesslib::move, 256>`: a contiguous, fixed-capacity vector whose element storage is part of the object (no heap allocation for the elements, and successful operations do not allocate). A reachable position has at most 218 legal moves, so move generation of real games always fits. Pushing onto a full list throws `std::length_error` (in every build configuration; the list is left unchanged; constructing the exception may itself allocate); this can only happen in move generation for positions that no legal game reaches (for example a hand-written FEN with many extra queens that has more than 256 pseudo-legal moves).

## Consuming via CMake

After installing the library, use `find_package`:

```cmake
find_package(chesslib REQUIRED)
target_link_libraries(my_target PRIVATE chesslib::chesslib)
```

Or with CMake's `FetchContent` (requires Nix or manual dependency setup):

```cmake
include(FetchContent)
FetchContent_Declare(chesslib GIT_REPOSITORY https://github.com/foolnotion/chesslib.git)
FetchContent_MakeAvailable(chesslib)
target_link_libraries(my_target PRIVATE chesslib::chesslib)
```

## Quick example

```cpp
#include <chesslib/chesslib.hpp>

int main() {
    chesslib::board b{"rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"};

    auto moves = chesslib::legal_moves(b);

    for (auto const& m : moves) {
        auto uci = chesslib::uci::to_string(m);
        // ...
    }
}
```

## License

MIT
