{
  description = "cedit - a lightweight keyboard-first C/C++ IDE";

  inputs = {
    nixpkgs.url = "https://mirrors.tuna.tsinghua.edu.cn/nix-channels/nixpkgs-unstable/nixexprs.tar.xz";
  };

  outputs = { self, nixpkgs }:
    let
      systems = [ "x86_64-linux" "aarch64-linux" ];
      forAllSystems = f: nixpkgs.lib.genAttrs systems (system: f system nixpkgs.legacyPackages.${system});

      mkCedit = pkgs:
        let
          inherit (pkgs) lib;
          runtimeTools = with pkgs; [
            clang-tools
            cmake
            ninja
            gnumake
            bear
            gdb
            git
          ];
          # nixpkgs' libuv does not ship a CMake package config. Provide one so
          # `find_package(libuv CONFIG QUIET)` finds the Nix build instead of a
          # host /usr/lib64 copy when building in a devShell on non-NixOS.
          libuvCmake = pkgs.writeTextDir "lib/cmake/libuv/libuvConfig.cmake" ''
            if(NOT TARGET libuv::uv)
              add_library(libuv::uv SHARED IMPORTED)
              set_target_properties(libuv::uv PROPERTIES
                IMPORTED_LOCATION "${pkgs.libuv}/lib/libuv.so.1.0.0"
                IMPORTED_SONAME "libuv.so.1"
                INTERFACE_INCLUDE_DIRECTORIES "${pkgs.libuv.dev}/include"
              )
            endif()
          '';
        in
        pkgs.stdenv.mkDerivation {
          pname = "cedit";
          version = "0.0.0";
          src = lib.cleanSource ./.;

          nativeBuildInputs = with pkgs; [
            cmake
            ninja
            pkg-config
            makeWrapper
            # Tools discovered by CMake at configure time so every CTest case
            # is registered instead of being silently skipped.
            clang-tools
            gnumake
            bear
            gdb
            git
            xvfb-run
            xauth
            bashInteractive
          ];

          buildInputs = with pkgs; [
            fltk_1_4
            # FLTK's static archives/CMake target pull in EGL; list libglvnd
            # directly so the fixup phase adds it to the binary's RUNPATH.
            libglvnd
            nlohmann_json
            libuv
            libuv.dev
            libuvCmake
            libvterm-neovim
            # Clang's CMake package references files from all of these outputs,
            # and validates them while loading ClangTargets.
            llvmPackages.libclang
            llvmPackages.libclang.lib
            llvmPackages.libclang.dev
            llvmPackages.llvm
            llvmPackages.llvm.lib
            llvmPackages.llvm.dev
          ];

          cmakeFlags = [
            "-DBUILD_TESTING=ON"
          ];

          # The terminal tests hardcode host shell paths. Point them at the
          # sandboxed Nix shell so the tests are hermetic.
          postPatch = ''
            substituteInPlace tests/terminal_tests.cpp \
              --replace-fail 'settings.shell = "/bin/bash";' \
                'settings.shell = "${pkgs.bashInteractive}/bin/bash";' \
              --replace-fail 'settings.shell = "/bin/sh";' \
                'settings.shell = "${pkgs.bashInteractive}/bin/bash";'
          '';

          doCheck = true;

          preCheck = ''
            export HOME="$TMPDIR"
            export XDG_CONFIG_HOME="$TMPDIR/config"
            export XDG_STATE_HOME="$TMPDIR/state"
          '';

          checkPhase = ''
            runHook preCheck
            ctest --output-on-failure
            runHook postCheck
          '';

          postInstall = ''
            wrapProgram "$out/bin/cedit" \
              --prefix PATH : ${lib.makeBinPath runtimeTools}
          '';

          meta = {
            description = "A lightweight keyboard-first C/C++ IDE";
            mainProgram = "cedit";
            platforms = lib.platforms.linux;
          };
        };
    in
    {
      packages = forAllSystems (system: pkgs:
        let cedit = mkCedit pkgs; in {
          default = cedit;
          inherit cedit;
        });

      apps = forAllSystems (system: pkgs: {
        default = {
          type = "app";
          program = "${(mkCedit pkgs)}/bin/cedit";
          meta.description = "Run cedit";
        };
      });

      devShells = forAllSystems (system: pkgs: {
        default = pkgs.mkShell {
          inputsFrom = [ (mkCedit pkgs) ];
          packages = with pkgs; [
            clang-tools
            gnumake
            bear
            gdb
            git
            xvfb-run
            xauth
            bashInteractive
          ];
        };
      });

      checks = forAllSystems (system: pkgs: {
        default = mkCedit pkgs;
      });
    };
}
