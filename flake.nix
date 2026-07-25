{
  description = "Definition-first local search for C++ functions and methods";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

  outputs =
    { self, nixpkgs }:
    let
      supportedSystems = [ "x86_64-linux" ];
      forAllSystems = nixpkgs.lib.genAttrs supportedSystems;
    in
    {
      packages = forAllSystems (
        system:
        let
          pkgs = nixpkgs.legacyPackages.${system};
          llvm = pkgs.llvmPackages_19;
          clangResourceDirectory =
            "${llvm.clang-unwrapped.lib}/lib/clang/${pkgs.lib.versions.major llvm.clang-unwrapped.version}";
        in
        {
          default = pkgs.stdenv.mkDerivation {
            pname = "scalps";
            version = "1.0.0";
            src = self;

            nativeBuildInputs = [
              pkgs.cmake
              pkgs.pkg-config
              llvm.clang
            ];

            buildInputs = [
              llvm.llvm
              llvm.llvm.dev
              llvm.clang-unwrapped
              llvm.clang-unwrapped.dev
              llvm.clang-unwrapped.lib
              pkgs.jsoncpp
              pkgs.sqlite
            ];

            # doCheck leaves BUILD_TESTING on (cmake setup-hook) and runs ctest.
            doCheck = true;

            cmakeFlags = [
              "-DSCALPS_CLANG_RESOURCE_DIRECTORY=${clangResourceDirectory}"
            ];

            meta = {
              description = "Definition-first local search for C++ functions and methods";
              homepage = "https://github.com/code-cartography/scalps";
              license = pkgs.lib.licenses.blueOak100;
              mainProgram = "scalps";
              platforms = supportedSystems;
            };
          };
        }
      );

      devShells = forAllSystems (
        system:
        let
          pkgs = nixpkgs.legacyPackages.${system};
          llvm = pkgs.llvmPackages_19;
          clangResourceDirectory =
            "${llvm.clang-unwrapped.lib}/lib/clang/${pkgs.lib.versions.major llvm.clang-unwrapped.version}";
        in
        {
          default = pkgs.mkShell {
            inputsFrom = [ self.packages.${system}.default ];
            packages = [ llvm.clang ];
            SCALPS_CLANG_RESOURCE_DIRECTORY = clangResourceDirectory;
          };
        }
      );
    };
}
