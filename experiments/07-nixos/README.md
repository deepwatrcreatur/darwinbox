# Experiment 07: proposed NixOS module, evaluation only

Schema and refusal rules discussed in [docs/research/nixos.md](../../docs/research/nixos.md) (issue #7, Bead `dbox-0zb`). **This is a proposal.** `flake.nix` does not export it, and the bridge and module packages it needs do not exist.

```sh
nix eval --raw --impure --expr \
  'import ./experiments/07-nixos/eval-tests.nix { nixpkgs = (builtins.getFlake (toString ./.)).inputs.nixpkgs; }'
```

Expected: `ok: 16 tests`. A failure prints `failed: <test names>`.

The tests evaluate NixOS configurations with stand-in packages. They build nothing, start no service, boot no guest and load no module, so they say nothing about runtime behaviour. There is nothing to clean up.
