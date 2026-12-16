{
  lib,
  config,
  stdenv,
  meson,
  ninja,
  pkg-config,
  libGL,
  libglvnd,
  freetype,
  fontconfig,
  cairo,
  pango,
  harfbuzz,
  libxkbcommon,
  libx11,
  libxrandr,
  libxi,
  libxext,
  libxcb,
  libev,
  libconfig,
  libepoxy,
  pixman,
  pcre2,
  uthash,
  libxcb-util,
  libxcb-image,
  libxcb-render-util,
  sdbus-cpp_2,
  systemd,
  pipewire,
  curl,
  libwebp,
  libjxl,
  libsndfile,
  glib,
  polkit,
  librsvg,
  libqalculate,
  libxml2,
  md4c,
  libsecret,
  libsodium,
  stb,
  fetchFromGitHub,
  nlohmann_json,
  tomlplusplus,
  libical,
  wireplumber,
  jemalloc,
  makeWrapper,
  git,
  bspwm,
  xset,
  gsettings-desktop-schemas,
  autoAddDriverRunpath,
  rev ? "unknown",
  # DEPRECATED: no longer affects the build; kept for `.override` compat.
  cudaSupport ? config.cudaSupport,
}:
let
  version = lib.fileContents ../VERSION;
  stb' = stb.overrideAttrs (_: {
    version = "unstable-2025-10-26";
    src = fetchFromGitHub {
      owner = "nothings";
      repo = "stb";
      rev = "f1c79c02822848a9bed4315b12c8c8f3761e1296";
      hash = "sha256-BlyXJtAI7WqXCTT3ylww8zoG0hBxaojJnQDvdQOXJPE=";
    };
  });
in
lib.warnIf cudaSupport
  "noc-x: `cudaSupport` no longer has any effect (autoAddDriverRunpath is now always applied); this argument will be removed in the future."
  stdenv.mkDerivation {
  pname = "noc-x";
  inherit version;

  src = lib.cleanSource ./..;

  postPatch = ''
    substituteInPlace meson.build \
      --replace-fail "_git_revision_config.set('VCS_TAG', 'unknown')" "_git_revision_config.set('VCS_TAG', '${rev}')"
    substituteInPlace assets/plugins/sxhkd/x11_keys.py \
      --replace-fail "ctypes.CDLL('libX11.so.6')" "ctypes.CDLL('${lib.getLib libx11}/lib/libX11.so.6')"
  '';

  postFixup = ''
    wrapProgram $out/bin/noc-x \
      --suffix PATH : ${lib.makeBinPath [ git bspwm xset ]} \
      --prefix XDG_DATA_DIRS : "${glib.getSchemaDataDirPath gsettings-desktop-schemas}"

    $out/bin/noc-x completions bash | install -D /dev/stdin $out/share/bash-completion/completions/noc-x
    $out/bin/noc-x completions zsh  | install -D /dev/stdin $out/share/zsh/site-functions/_noc-x
    $out/bin/noc-x completions fish | install -D /dev/stdin $out/share/fish/vendor_completions.d/noc-x.fish
  '';

  nativeBuildInputs = [
    meson
    ninja
    pkg-config
    makeWrapper
    autoAddDriverRunpath
  ];

  buildInputs = [
    jemalloc
    libGL
    libglvnd
    freetype
    fontconfig
    cairo
    pango
    harfbuzz
    libxkbcommon
    libx11
    libxrandr
    libxi
    libxext
    libxcb
    libev
    libconfig
    libepoxy
    pixman
    pcre2
    uthash
    libxcb-util
    libxcb-image
    libxcb-render-util
    sdbus-cpp_2
    systemd
    pipewire
    wireplumber
    curl
    libwebp
    libjxl
    libsndfile
    glib
    polkit
    librsvg
    libqalculate
    libxml2
    md4c
    libsecret
    libsodium
    stb'
    nlohmann_json
    tomlplusplus
    libical
  ];

  mesonBuildType = "release";

  mesonFlags = [
    "-Dtests=disabled"
    "-Dnx_picom=true"
  ];

  ninjaFlags = [ "-v" ];

  meta = with lib; {
    description = "Noc-X desktop shell for X11 and bspwm with the nx-picom compositor";
    homepage = "https://github.com/CodyWan1990/noc-x";
    license = [ licenses.mit licenses.mpl20 ];
    platforms = platforms.linux;
    mainProgram = "noc-x";
  };
}
