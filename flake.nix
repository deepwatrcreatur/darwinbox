{
  description = "Darwinbox research tools (no Apple downloads or kernel changes)";
  inputs.nixpkgs.url = "github:NixOS/nixpkgs/0a961f2ba865a8881a7689536f72d7a37a9b0c9b";
  outputs = { self, nixpkgs }:
    let
      systems = [ "x86_64-linux" "aarch64-linux" ];
      forAllSystems = nixpkgs.lib.genAttrs systems;
    in {
      devShells = forAllSystems (system:
        let pkgs = import nixpkgs { inherit system; };
        in {
          default = pkgs.mkShell {
            packages = with pkgs; [
              git gh python3 jq ripgrep tree file
              clang llvm cmake ninja pkg-config
              wayland wayland-protocols libdrm vulkan-headers
            ];
            shellHook = ''
              echo "Darwinbox research shell; see AGENTS.md. No privileged tasks run automatically."
            '';
          };
        });
    };
}
