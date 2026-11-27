{
  description = "VideoSynth MVP foundation";

  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixos-26.05";
    flake-utils.url = "github:numtide/flake-utils";
  };

  outputs = { self, nixpkgs, flake-utils }:
    flake-utils.lib.eachDefaultSystem (system:
      let
        pkgs = import nixpkgs { inherit system; };
        # Git metadata is unavailable inside the Nix build sandbox, so the
        # commit hash is passed in as a version override instead.
        versionString = self.shortRev or self.dirtyShortRev or "0.1.0";

        # Explicit source sets. A "path:" flake ref copies the whole working
        # tree, including git-ignored build/, result and site/ directories; a
        # stale build/CMakeCache.txt then breaks the CMake configure phase.
        # Keep these lists in sync with what CMake and MkDocs actually read.
        fs = pkgs.lib.fileset;
        packageSrc = fs.toSource {
          root = ./.;
          fileset = fs.unions [
            # The build-time clang-format gate (VIDEOSYNTH_ENABLE_CLANG_FORMAT)
            # needs the repo style file; without it the fallback style fails.
            ./.clang-format
            ./CMakeLists.txt
            ./include
            ./src
            ./tests
            ./videosynth-assets
            ./packaging
            ./assets
            ./scripts
            ./projects
          ];
        };
        docsSrc = fs.toSource {
          root = ./.;
          fileset = fs.unions [
            ./mkdocs.yml
            ./docs
          ];
        };

        # Python environment for the MkDocs documentation site. Uses the default
        # python3 so packages come from the binary cache: Hydra only builds the
        # default interpreter's package set, so pinning e.g. python312 forces
        # local source builds (and their test suites).
        mkdocsPythonEnv = pkgs.python3.withPackages (ps: [
          ps.mkdocs
          ps.mkdocs-material
          ps.mkdocs-awesome-nav
        ]);

        videosynth-docs = pkgs.stdenv.mkDerivation {
          pname = "videosynth-docs";
          version = versionString;
          src = docsSrc;

          nativeBuildInputs = [ mkdocsPythonEnv ];

          buildPhase = ''
            mkdocs build
          '';

          installPhase = ''
            mkdir -p $out
            cp -r site/* $out/
          '';

          meta = with pkgs.lib; {
            description = "videosynth documentation site";
            homepage = "https://github.com/decode-orc/videosynth";
            license = licenses.gpl3Plus;
            platforms = platforms.all;
          };
        };
      in {
        packages.default = pkgs.stdenv.mkDerivation {
          pname = "videosynth";
          version = versionString;
          src = packageSrc;

          nativeBuildInputs = with pkgs; [
            cmake
            ninja
            pkg-config
            qt6.wrapQtAppsHook
          ];

          buildInputs = with pkgs; [
            yaml-cpp
            spdlog
            gtest
            sqlite
            openexr
            zlib
            ffmpeg
            qt6.qtbase
            qt6.qtsvg
          ];

          cmakeFlags = [
            "-DCMAKE_BUILD_TYPE=Release"
            "-DBUILD_TESTING=ON"
            "-DPROJECT_VERSION_OVERRIDE=${versionString}"
            # The build sandbox only exposes the stdenv's unwrapped clang-tidy,
            # which cannot resolve libc++ headers. clang-tidy is a dev/CI gate.
            "-DVIDEOSYNTH_ENABLE_CLANG_TIDY=OFF"
            # Point the bundled asset root at the installed data directory so the
            # binary resolves "{bundled}" assets after the sandbox is gone. The
            # assets are vendored in-tree under videosynth-assets/;
            # VIDEOSYNTH_ASSET_DIR overrides at runtime.
            "-DVIDEOSYNTH_BUNDLED_ASSET_DIR=${placeholder "out"}/share/videosynth/assets"
          ];

          # videosynth reads MKV/MP4 sources and audio files by running the
          # ffmpeg and ffprobe programs, found on PATH. buildInputs only cover
          # the build, so the installed binaries carry FFmpeg on their own
          # runtime PATH. wrapQtAppsHook wraps every executable in bin/, the
          # CLI included, so this one argument list covers both binaries.
          qtWrapperArgs = [
            "--prefix PATH : ${pkgs.lib.makeBinPath [ pkgs.ffmpeg ]}"
          ];

          doCheck = true;
          # Keep the sandboxed check to the fast, mocked unit lane (AGENTS.md
          # §3.1). Functional suites load real media from videosynth-assets/ and
          # run in the dev shell or a dedicated CI job.
          checkPhase = ''
            ctest -L unit --output-on-failure
          '';
        };

        packages.docs = videosynth-docs;

        checks.default = self.packages.${system}.default;

        # Runs the installed CLI with an empty environment, so no ffmpeg or
        # ffprobe can come from the caller's PATH, and validates a project
        # whose only section is a bundled MKV. Validation probes the clip with
        # ffprobe, so this fails if the package stops carrying FFmpeg on its
        # runtime PATH (issue #34).
        checks.runtime-ffmpeg-path =
          let
            videosynth = self.packages.${system}.default;
            project = pkgs.writeText "runtime-ffmpeg-path.yaml" ''
              project:
                name: RuntimeFfmpegPath
                version: "1.0"
              cvbs_presets:
                video_standard_preset: PAL
                sample_encoding_preset: CVBS_TPG21_4FSC
                signal_state_preset: STANDARD_STABLE_LOCKED
              output:
                video_path: "{output}/runtime_ffmpeg_path.cvbs"
              sections:
                - name: BundledMkv
                  type: progressive
                  source: "{bundled}/mkv/720x576/MOVING_BARS_75.mkv"
                  duration_frames: all
            '';
          in
          pkgs.runCommand "videosynth-runtime-ffmpeg-path" { } ''
            env -i HOME="$TMPDIR" \
              ${videosynth}/bin/videosynth --project ${project} --validate
            touch $out
          '';

        devShells.default = pkgs.mkShell {
          packages = with pkgs; [
            cmake
            ninja
            pkg-config
            python3
            python3Packages.numpy
            gcc
            yaml-cpp
            spdlog
            gtest
            sqlite
            openexr
            zlib
            ffmpeg
            qt6.qtbase
            qt6.qtsvg
            clang-tools
            ccache
            mkdocsPythonEnv
          ];

          # Qt needs its platform plugins on the path when the GUI is run
          # directly from the dev shell (outside wrapQtAppsHook).
          shellHook = ''
            export QT_PLUGIN_PATH="${pkgs.qt6.qtbase}/lib/qt-6/plugins''${QT_PLUGIN_PATH:+:$QT_PLUGIN_PATH}"
          '';
        };
      });
}
