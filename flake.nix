{
  description = "QUICHE client and server";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixpkgs-unstable";

  outputs = { nixpkgs, ... }:
    let
      system = "x86_64-linux";
      pkgs = nixpkgs.legacyPackages.${system};
      bazelVersion = pkgs.lib.trim (builtins.readFile ./.bazelversion);
      bazel = pkgs.callPackage ({ stdenvNoCC }: stdenvNoCC.mkDerivation {
        pname = "bazel";
        version = bazelVersion;
        src = pkgs.fetchurl {
          url = "https://releases.bazel.build/${bazelVersion}/release/bazel_nojdk-${bazelVersion}-linux-x86_64";
          hash = "sha256-IKGl4ZSvl5c4qRZQGnO7laMtT+7ummq4PBAbOmnTTM8=";
        };
        nativeBuildInputs = with pkgs; [ autoPatchelfHook makeWrapper unzip zip ];
        buildInputs = [ pkgs.stdenv.cc.cc.lib ];
        dontUnpack = true;
        dontStrip = true;
        dontAutoPatchelf = true;
        installPhase = ''
          install -Dm755 "$src" "$out/libexec/bazel.bin"
          unzip -q "$src" -d embedded
          chmod -R u+w embedded
          # Patch the launcher's embedded tools as well as the launcher itself.
          autoPatchelf "$out/libexec/bazel.bin" embedded
          patchShebangs embedded
          # Keep this installation separate from an unpatched Bazel release.
          printf %s "$out" | md5sum | cut -d' ' -f1 | tr -d '\n' > embedded/install_base_key
          zip -q -A "$out/libexec/bazel.bin"
          (cd embedded && zip -q -D -r "$out/libexec/bazel.bin" .)
          makeWrapper "$out/libexec/bazel.bin" "$out/bin/bazel" \
            --set-default JAVA_HOME "${pkgs.jdk21_headless}" \
            --set-default BAZEL_SH "${pkgs.bash}/bin/bash"
        '';
      }) { };
      quicheArgs = {
        pname = "quiche";
        version = "0";
        src = ./.;
        inherit bazel;
        bazelFlags = [
          "--compilation_mode=opt"
          "--lockfile_mode=error"
          "--repository_cache=.bazel-repo-cache"
        ];
        bazelTargets = [ "//quiche:quic_client" "//quiche:quic_server" ];
        nativeBuildInputs = [ pkgs.pkg-config ];
        buildInputs = [ pkgs.icu ];
        fetchAttrs = {
          hash = "sha256-DRL7NQpPnsz1fAO30abD5+thZ/I2ZY5SvfXM+eZim40=";
          # Keep the registry cache for the offline build.
          postBuild = ''
            mv .bazel-repo-cache "$bazelOut/external/"
          '';
        };
        buildAttrs = {
          outputs = [ "out" "server" ];
          preConfigure = ''
            mv "$bazelOut/external/.bazel-repo-cache" .
          '';
          installPhase = ''
            runHook preInstall
            install -Dm755 bazel-bin/quiche/quic_client "$out/bin/quic_client"
            install -Dm755 bazel-bin/quiche/quic_server "$server/bin/quic_server"
            runHook postInstall
          '';
        };
      };
      quiche = pkgs.buildBazelPackage quicheArgs;
      icuStatic = (pkgs.callPackage (pkgs.path + "/pkgs/development/libraries/icu/make-icu.nix") { } {
        inherit (pkgs.icu) version;
        hash = pkgs.icu.src.outputHash;
        withStatic = true;
      }).static;
      quicheStatic = pkgs.buildBazelPackage (quicheArgs // {
        buildAttrs = quicheArgs.buildAttrs // {
          name = "quiche-static-${quicheArgs.version}";
          bazelBuildFlags = [
            "--linkopt=-static"
            "--linkopt=-L${pkgs.stdenv.cc.libc.static}/lib"
            "--linkopt=-L${icuStatic}/lib"
            "--linkopt=-licudata"
          ];
          postInstall = ''
            for executable in "$out/bin/quic_client" "$server/bin/quic_server"; do
              elf=$(readelf --program-headers --dynamic "$executable")
              if grep -Eq '^[[:space:]]*INTERP[[:space:]]|\(NEEDED\)' <<< "$elf"; then
                echo "$executable is dynamically linked" >&2
                exit 1
              fi
            done
          '';
        };
      });
    in {
      devShells.${system}.default = let
        icuLib = "${pkgs.lib.getLib pkgs.icu}/lib";
        runtimeLibraries = [ pkgs.icu pkgs.stdenv.cc.cc pkgs.stdenv.cc.libc ];
      in pkgs.mkShell {
        inputsFrom = [ quiche ];
        # Bazel's compile and link actions do not inherit Nix's shell flags.
        BAZEL_COPTS = "-isystem:${pkgs.lib.getDev pkgs.icu}/include";
        BAZEL_LINKOPTS = pkgs.lib.concatStringsSep ":" (
          [ "-L${icuLib}" ]
          ++ map (package: "-Wl,-rpath,${pkgs.lib.getLib package}/lib") runtimeLibraries
        );
      };
      packages.${system} = {
        quic_client = quiche.out;
        quic_server = quiche.server;
        quic_client_static = quicheStatic.out;
        quic_server_static = quicheStatic.server;
        default = pkgs.symlinkJoin {
          name = "quiche";
          paths = [ quiche.out quiche.server ];
        };
      };
      apps.${system} = {
        quic_client = {
          type = "app";
          program = "${quiche.out}/bin/quic_client";
          meta.description = "QUIC and HTTP/3 client";
        };
        quic_server = {
          type = "app";
          program = "${quiche.server}/bin/quic_server";
          meta.description = "QUIC and HTTP/3 server";
        };
      };
    };
}
