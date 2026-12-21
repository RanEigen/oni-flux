{
  description = "ONI-Flux CPU development and optional CUDA toolchain";

  # Same revision as the machine's nixpkgs registry at initialization.
  # Public revision avoids embedding the registry's machine-local store path.
  inputs.nixpkgs.url = "github:NixOS/nixpkgs/278fc0985ac9e8660f513971a9192699f0b63dd1";

  outputs = { nixpkgs, ... }:
    let
      system = "x86_64-linux";
      pkgs = import nixpkgs { inherit system; };
      haskell = pkgs.haskellPackages.ghcWithPackages (h: [ h.shake h.QuickCheck ]);
      common = [ pkgs.cmake pkgs.ninja pkgs.pkg-config pkgs.zlib pkgs.openssl haskell ];
      cudaPkgs = import nixpkgs {
        inherit system;
        config.allowUnfreePredicate = p: builtins.elem (pkgs.lib.getName p) [
          "cuda_nvcc" "cuda_cudart" "libnvvm" "cccl" "cuda_crt"
        ];
      };
      cuda = cudaPkgs.cudaPackages;
    in {
      devShells.${system} = {
        default = pkgs.mkShell { packages = common; };
        cuda = cudaPkgs.mkShell.override { stdenv = cuda.backendStdenv; } {
          packages = common ++ [ cuda.cuda_nvcc cuda.cuda_cudart cuda.cccl ];
          CUDAHOSTCXX = "${cuda.backendStdenv.cc}/bin/c++";
          # NixOS supplies the installed driver's libcuda, never a toolkit stub.
          LD_LIBRARY_PATH = "/run/opengl-driver/lib";
        };
      };
    };
}
