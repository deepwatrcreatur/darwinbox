# Evaluation only: builds nothing, starts nothing, loads nothing. Returns "ok" or throws. See README.md.
{ nixpkgs }:
let
  lib = nixpkgs.lib;
  eval = system: extra: (nixpkgs.lib.nixosSystem {
    modules = [ ./proposed-module.nix { nixpkgs.hostPlatform = system; system.stateVersion = "26.05"; } extra ];
  });
  failures = sys: map (a: a.message) (lib.filter (a: !a.assertion) sys.config.assertions);
  labFailures = sys: lib.filter (lib.hasPrefix "hosted XNU") (failures sys);
  evaluates = v: (builtins.tryEval (builtins.deepSeq v true)).success;

  kver = (import nixpkgs { system = "aarch64-linux"; }).linuxPackages.kernel.modDirVersion;
  fake = attrs: derivation { name = "stand-in"; system = "aarch64-linux"; builder = "/none"; }
    // { kernelModDir = kver; fkiVersion = 6; linux64AbiVersion = 9; } // attrs;
  lab = attrs: { darwinbox.lab.hostedXnu = { enable = true; disposable = true; modules = fake { }; } // attrs; };
  arm = extra: eval "aarch64-linux" { imports = [ extra ]; };
  bridge = attrs: eval "x86_64-linux" { services.darwinbox.bridge = { enable = true; package = fake { }; } // attrs; };
  bridgeUnit = attrs: (bridge attrs).config.systemd.user.services.darwinbox-bridge.serviceConfig;

  off = eval "x86_64-linux" { };
  good = arm (lab { });
  tests = {
    off-by-default = !(off.config.systemd.user.services ? darwinbox-bridge)
      && !(off.config.systemd.services ? darwinbox-lab-fki) && !(lib.elem "nokaslr" off.config.boot.kernelParams);
    lab-accepts-valid = labFailures good == [ ];
    lab-manual-start-only = good.config.systemd.services.darwinbox-lab-fki.wantedBy == [ ];
    lab-not-in-module-path = good.config.boot.extraModulePackages == [ ]
      && lib.all (m: lib.elem m good.config.boot.blacklistedKernelModules) [ "fki" "xnu" ];
    lab-refuses-x86 = lib.any (lib.hasInfix "arm64 backend") (labFailures (eval "x86_64-linux" (lab { })));
    lab-refuses-undeclared-host = labFailures (arm (lab { disposable = false; })) != [ ];
    lab-refuses-other-kernel = labFailures (arm (lab { modules = fake { kernelModDir = "0.0.0"; }; })) != [ ];
    lab-refuses-fki-5 = labFailures (arm (lab { modules = fake { fkiVersion = 5; }; })) != [ ];
    lab-refuses-store-input = labFailures (arm (lab { kernelCollection = "${builtins.storeDir}/x/kc.bin"; })) != [ ];
    lab-refuses-path-literal = !evaluates (arm (lab { kernelCollection = ./README.md; })).config.darwinbox.lab.hostedXnu.kernelCollection;
    lab-refuses-autoload = labFailures (arm { imports = [ (lab { }) ]; boot.kernelModules = [ "fki" ]; }) != [ ];
    bridge-needs-package = !evaluates (eval "x86_64-linux" { services.darwinbox.bridge.enable = true; }).config.systemd.user.services.darwinbox-bridge.serviceConfig.ExecStart;
    bridge-local-has-no-ip = (bridgeUnit { }).RestrictAddressFamilies == [ "AF_UNIX" ];
    bridge-shares-only-listed = (bridgeUnit { projectDirs = [ "p/a" ]; }).BindPaths == [ "%h/p/a" "%t/wayland-0" ];
    bridge-refuses-parent-dir = !evaluates (bridgeUnit { projectDirs = [ "p/../.ssh" ]; }).BindPaths;
    bridge-refuses-store-credential = lib.any (lib.hasInfix "credentialFile") (failures (bridge { credentialFile = "${builtins.storeDir}/x"; }));
  };
  bad = lib.attrNames (lib.filterAttrs (_: ok: !ok) tests);
in if bad == [ ] then "ok: ${toString (lib.length (lib.attrNames tests))} tests" else throw "failed: ${toString bad}"
