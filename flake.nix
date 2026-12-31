{
  description = "Darwinbox research tools (no Apple downloads or kernel changes)";
  inputs.nixpkgs.url = "github:NixOS/nixpkgs/0a961f2ba865a8881a7689536f72d7a37a9b0c9b";
  outputs = { self, nixpkgs }:
    let
      lib = nixpkgs.lib;
      systems = [ "x86_64-linux" "aarch64-linux" ];
      forAllSystems = f: lib.genAttrs systems (system: f system (import nixpkgs { inherit system; }));

      # The kernel out-of-tree modules are compiled against. Its aarch64 build is only a source of
      # .config and Module.symvers; nothing here installs, boots or loads it.
      armKernel = (import nixpkgs { system = "aarch64-linux"; }).linuxPackages.kernel;
      armBuild = "${armKernel.dev}/lib/modules/${armKernel.modDirVersion}/build";
      kernelTools = pkgs: with pkgs; [ gnumake bc bison flex perl python3 openssl elfutils zlib kmod pahole ];

      # Kernel build tree usable from x86_64: armKernel.dev holds aarch64 host programs (modpost,
      # fixdep) that cannot run here, so prepare the same source with a cross compiler instead.
      crossKernelTree = pkgs: crossCC: pkgs.stdenv.mkDerivation {
        name = "linux-${armKernel.version}-aarch64-module-tree";
        inherit (armKernel) src patches;
        depsBuildBuild = [ pkgs.stdenv.cc ];
        nativeBuildInputs = kernelTools pkgs ++ [ crossCC ];
        buildInputs = with pkgs; [ elfutils zlib openssl ];
        postPatch = "patchShebangs scripts";
        makeFlags = [ "ARCH=arm64" "CROSS_COMPILE=${crossCC.targetPrefix}" ];
        configurePhase = ''
          runHook preConfigure
          cp ${armBuild}/.config .config
          chmod +w .config
          make $makeFlags olddefconfig
          # A dropped option can change struct layouts, and with MODVERSIONS off the module would
          # still load. Only compiler identity and Rust-dependent options may differ.
          if diff <(grep -E '^CONFIG_' ${armBuild}/.config) <(grep -E '^CONFIG_' .config) \
              | grep '^[<>]' | grep -vE 'RUST|BINDGEN|CC_VERSION_TEXT|CC_CAN_LINK|DRM_PANIC_SCREEN_QR'; then
            echo "kernel config drifted from ${armKernel.dev}" >&2
            exit 1
          fi
          runHook postConfigure
        '';
        buildPhase = ''
          runHook preBuild
          make $makeFlags -j$NIX_BUILD_CORES modules_prepare
          cp ${armBuild}/Module.symvers .
          runHook postBuild
        '';
        installPhase = "cp -a . $out";
        dontFixup = true;
      };
    in {
      devShells = forAllSystems (system: pkgs: {
        # Docs, source audit and user-space probes (R01 S0, R03).
        default = pkgs.mkShell {
          packages = with pkgs; [
            git gh python3 jq ripgrep tree file
            clang llvm cmake ninja pkg-config
            wayland wayland-scanner wayland-protocols libdrm vulkan-headers vulkan-loader
            libxkbcommon openssl # R05 presenter
          ];
          shellHook = ''
            echo "Darwinbox research shell; see AGENTS.md. No privileged tasks run automatically."
          '';
        };

        # R01 S1: compile aarch64 modules. Compile only: never load them on a workstation.
        kmod-aarch64 =
          let
            native = system == "aarch64-linux";
            crossCC = pkgs.pkgsCross.aarch64-multiplatform.stdenv.cc;
          in pkgs.mkShell ({
            packages = kernelTools pkgs ++ lib.optional (!native) crossCC;
            ARCH = "arm64";
            KDIR = if native then armBuild else "${crossKernelTree pkgs crossCC}";
            shellHook = ''
              echo "aarch64 module compile shell, Linux ${armKernel.modDirVersion}: make -C \$KDIR M=<dir> modules. Do not load the result here."
            '';
          } // lib.optionalAttrs (!native) { CROSS_COMPILE = crossCC.targetPrefix; });

        # Disposable guests. Kept apart because QEMU's closure is about 2 GB.
        qemu-lab = pkgs.mkShell {
          packages = [ pkgs.qemu ];
          shellHook = ''
            echo "QEMU ${pkgs.qemu.version}. Disposable guests only; booting a hosted kernel needs operator approval (AGENTS.md)."
          '';
        };
      });

      checks = forAllSystems (system: pkgs: {
        docs = pkgs.runCommand "darwinbox-docs-check" { nativeBuildInputs = [ pkgs.python3 ]; } ''
          python3 ${self}/scripts/check_docs.py > $out
        '';
      });
    };
}
