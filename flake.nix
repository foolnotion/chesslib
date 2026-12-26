{
  description = "Chesslib Dev";

  inputs = {
    flake-parts.url = "github:hercules-ci/flake-parts";
    nixpkgs.url = "github:nixos/nixpkgs/master";
    foolnotion.url = "github:foolnotion/nur-pkg/master";

    foolnotion.inputs.nixpkgs.follows = "nixpkgs";
  };

  outputs =
    inputs@{
      self,
      flake-parts,
      nixpkgs,
      foolnotion,
    }:
    flake-parts.lib.mkFlake { inherit inputs; } {
      systems = [
        "x86_64-linux"
        "x86_64-darwin"
        "aarch64-darwin"
        "aarch64-linux"
      ];

      perSystem =
        { pkgs, system, ... }:
        let
          pkgs = import self.inputs.nixpkgs {
            inherit system;
            overlays = [ foolnotion.overlay ];
          };
          stdenv = pkgs.llvmPackages_21.stdenv;
        in
        rec {
          devShells.default = stdenv.mkDerivation {
            name = "dev";
            src = ./.;

            nativeBuildInputs = with pkgs; [
              cmake
              clang-tools
              cppcheck
              include-what-you-use
              cmake-language-server
            ];

            buildInputs = with pkgs; [
              # dev
              cxxopts
              gdb
              gcc14
              hyperfine

              # deps
              catch2_3
              cpptrace
              cxxopts
              fmt
              libassert
              libdwarf
              magic-enum
              mdspan
              nanobench
              nlohmann_json
              tl-expected
              unordered_dense
              zstd
            ]
            # nixpkgs marks valgrind broken on some platforms (currently Darwin);
            # include it wherever it is supported.
            ++ pkgs.lib.optional (
              pkgs.lib.meta.availableOn stdenv.hostPlatform pkgs.valgrind && !pkgs.valgrind.meta.broken
            ) pkgs.valgrind
            # Profilers that nixpkgs only provides on Linux.
            ++ pkgs.lib.optionals stdenv.hostPlatform.isLinux [
              perf
              hotspot
            ];
          };

          packages.default = stdenv.mkDerivation rec {
            name = "chesslib";
            src = ./.;

            nativeBuildInputs = with pkgs; [ cmake ];

            cmakeBuildType = "Release";

            buildInputs = with pkgs; [
              cxxopts
              cpptrace
              libdwarf
              zstd
            ];

            propagatedBuildInputs = with pkgs; [
              fmt
              libassert
              magic-enum
              mdspan
              tl-expected
              unordered_dense
            ];
          };
        };
    };
}
