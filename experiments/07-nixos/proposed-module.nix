# PROPOSAL for docs/research/nixos.md. Not exported by flake.nix and not for production use.
# Both halves are off by default, and neither can be enabled without packages that do not exist yet.
{ config, lib, options, pkgs, ... }:
let
  inherit (lib) mkEnableOption mkIf mkMerge mkOption types;
  bridge = config.services.darwinbox.bridge;
  lab = config.darwinbox.lab.hostedXnu;
  # A string, not types.path: a Nix path literal would copy operator files into the world-readable store.
  runtimePath = types.strMatching "/.+" // { description = "absolute runtime path outside the Nix store"; };
  outsideStore = p: !lib.hasPrefix builtins.storeDir p;
in {
  options.services.darwinbox.bridge = {
    enable = mkEnableOption "the per-user, rootless reference-Mac window bridge (R05)";
    package = mkOption {
      type = types.package;
      description = "Bridge package providing bin/darwinbox-bridge. No default: R05 has not produced one.";
    };
    remote = mkOption {
      type = types.nullOr types.str;
      default = null;
      example = "mac.lab.example:7443";
      description = "Reference Mac endpoint. Null leaves the service without IP sockets. Outbound only.";
    };
    credentialFile = mkOption {
      type = types.nullOr runtimePath;
      default = null;
      description = "Client credential, passed with LoadCredential and never copied to the store.";
    };
    waylandSocket = mkOption {
      type = types.strMatching "[A-Za-z0-9_-]+";
      default = "wayland-0";
      description = "Compositor socket name in $XDG_RUNTIME_DIR.";
    };
    projectDirs = mkOption {
      type = types.listOf (types.addCheck (types.strMatching "[A-Za-z0-9_][A-Za-z0-9_./-]*")
        (d: !lib.elem ".." (lib.splitString "/" d)));
      default = [ ];
      example = [ "Projects/hello-ios" ];
      description = "Directories below $HOME to share. The rest of $HOME stays hidden.";
    };
  };

  options.darwinbox.lab.hostedXnu = {
    enable = mkEnableOption "hosted XNU in a DISPOSABLE aarch64 lab guest";
    disposable = mkOption {
      type = types.bool;
      default = false;
      description = "Operator statement that this whole machine can be destroyed. Hosted XNU has no isolation from its Linux.";
    };
    modules = mkOption {
      type = types.package;
      description = "Output with fki.ko and xnu.ko built for this configuration's kernel. Must set passthru.{kernelModDir,fkiVersion,linux64AbiVersion}.";
    };
    linuxMemory = mkOption { type = types.str; default = "7G"; };
    carveBase = mkOption { type = types.strMatching "0x[0-9a-fA-F]+"; default = "0x200000000"; };
    carveMiB = mkOption { type = types.ints.positive; default = 8156; };
    kernelCollection = mkOption {
      type = runtimePath;
      default = "/var/lib/darwinbox-lab/kc-free.bin";
      description = "Operator-supplied kernel collection. PureDarwin first; an Apple-derived one stays on the lab machine.";
    };
  };

  config = mkMerge [
    (mkIf bridge.enable {
      assertions = [{
        assertion = bridge.credentialFile == null || outsideStore bridge.credentialFile;
        message = "services.darwinbox.bridge.credentialFile must not be in the Nix store.";
      }];
      systemd.user.sockets.darwinbox-bridge = {
        wantedBy = [ "sockets.target" ];
        socketConfig = { ListenStream = "%t/darwinbox/bridge.sock"; SocketMode = "0600"; DirectoryMode = "0700"; };
      };
      systemd.user.services.darwinbox-bridge = {
        after = [ "graphical-session.target" ];
        partOf = [ "graphical-session.target" ];
        serviceConfig = {
          ExecStart = lib.escapeShellArgs ([ "${bridge.package}/bin/darwinbox-bridge" ]
            ++ lib.optionals (bridge.remote != null) [ "--remote" bridge.remote ]);
          Restart = "on-failure";
          RestartSec = 5;
          StateDirectory = "darwinbox";
          LoadCredential = lib.optional (bridge.credentialFile != null) "client:${bridge.credentialFile}";
          NoNewPrivileges = true;
          ProtectSystem = "strict";
          ProtectHome = "tmpfs";
          # ProtectHome also hides /run/user, so the compositor socket is added back by itself. The session
          # bus is not: through it a compromised bridge could start unsandboxed units.
          BindPaths = map (d: "%h/${d}") bridge.projectDirs ++ [ "%t/${bridge.waylandSocket}" ];
          RestrictAddressFamilies = [ "AF_UNIX" ] ++ lib.optionals (bridge.remote != null) [ "AF_INET" "AF_INET6" ];
          CapabilityBoundingSet = "";
          LockPersonality = true;
          MemoryMax = "4G";
        };
      };
    })

    (mkIf lab.enable {
      assertions = [
        { assertion = pkgs.stdenv.hostPlatform.isAarch64;
          message = "hosted XNU: fki.ko has only an arm64 backend."; }
        { assertion = lab.disposable;
          message = "hosted XNU: set disposable = true only on a machine you can destroy."; }
        { assertion = (lab.modules.kernelModDir or null) == config.boot.kernelPackages.kernel.modDirVersion;
          message = "hosted XNU: modules were not built for this configuration's kernel."; }
        { assertion = (lab.modules.fkiVersion or null) == 6 && (lab.modules.linux64AbiVersion or null) == 9;
          message = "hosted XNU: requires FKI_VERSION 6 and LINUX64_ABI_VERSION 9 (xnulinux e1aacf6c)."; }
        { assertion = outsideStore lab.kernelCollection;
          message = "hosted XNU: kernelCollection must be a runtime path outside the Nix store."; }
        { assertion = !(lib.any (m: lib.elem m [ "fki" "xnu" ])
            (config.boot.kernelModules ++ config.boot.initrd.kernelModules ++ config.boot.initrd.availableKernelModules));
          message = "hosted XNU: fki and xnu must never be autoloaded."; }
      ];
      boot.kernelParams = [ "mem=${lab.linuxMemory}" "nokaslr" "arm64.nolva" "log_buf_len=128M" ];
      boot.blacklistedKernelModules = [ "fki" "xnu" ];
      # Not in boot.extraModulePackages: modprobe cannot find them. No wantedBy: only an explicit start loads them.
      systemd.services.darwinbox-lab-fki = {
        description = "Load fki.ko (manual start only)";
        serviceConfig = {
          Type = "oneshot";
          RemainAfterExit = true;
          ExecStart = "${pkgs.kmod}/bin/insmod ${lab.modules}/fki.ko carve_base=${lab.carveBase} carve_mb=${toString lab.carveMiB}";
          ExecStop = "${pkgs.kmod}/bin/rmmod fki";
          TimeoutStopSec = 60;
        };
      };
    })
  ];
}
