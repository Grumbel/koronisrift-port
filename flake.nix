# SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

{
  description = "Koronis Rift (C64) for Linux";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

  outputs = { self, nixpkgs }:
    let
      forLinux = nixpkgs.lib.genAttrs [ "x86_64-linux" "aarch64-linux" ];

      # SteamVR's OpenXR runtime loads these by name and does not know the Nix
      # store, see preload_libraries() in src/vr.cpp
      openxrLibraryPath = pkgs: pkgs.lib.makeLibraryPath [
        pkgs.libuuid pkgs.libglvnd pkgs.vulkan-loader
      ];
    in {
      packages = forLinux (system:
        let
          pkgs = nixpkgs.legacyPackages.${system};
        in {
          default = self.packages.${system}.koronisrift;

          # Needs --rom-dir or $KORONISRIFT_ROM_DIR
          koronisrift = pkgs.stdenv.mkDerivation {
            pname = "koronisrift";
            version = "0.1.0";
            src = pkgs.lib.fileset.toSource {
              root = ./.;
              fileset = pkgs.lib.fileset.unions [ ./CMakeLists.txt ./src ./tests ./third_party ];
            };
            nativeBuildInputs = [ pkgs.cmake pkgs.ninja pkgs.pkg-config ];
            buildInputs = [ pkgs.sdl3 pkgs.libepoxy pkgs.openxr-loader pkgs.libx11 pkgs.libglvnd ];
            doCheck = true;
            postFixup = ''
              patchelf --add-rpath ${openxrLibraryPath pkgs} $out/bin/koronisrift
            '';
            meta.mainProgram = "koronisrift";
          };

          # Uses the C64 ROMs from the VICE package
          with-vice-roms = pkgs.writeShellApplication {
            name = "koronisrift";
            text = ''
              export KORONISRIFT_ROM_DIR="''${KORONISRIFT_ROM_DIR:-${pkgs.vice}/share/vice/C64}"
              exec ${pkgs.lib.getExe self.packages.${system}.koronisrift} "$@"
            '';
          };
        });

      devShells = forLinux (system:
        let
          pkgs = nixpkgs.legacyPackages.${system};
        in {
          default = pkgs.mkShell {
            inputsFrom = [ self.packages.${system}.koronisrift ];
            # For --vr with a program from build/
            shellHook = ''
              export LD_LIBRARY_PATH=${openxrLibraryPath pkgs}''${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
            '';
          };
        });
    };
}
