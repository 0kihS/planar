{ lib
, stdenv
, meson
, ninja
, pkg-config
, wayland-scanner
, wayland-protocols
, wlroots_0_20
, wayland
, libxkbcommon
, libdrm
, pixman
, libgbm
, libglvnd
, glslang
, json_c
, lcms2
, libxcb
, libxcb-wm
, libxcb-render-util
, libxcb-image
, libxcb-errors
}:

stdenv.mkDerivation (finalAttrs: {
  pname = "planar";
  version = "0.1.0";

  src = ../.;

  nativeBuildInputs = [
    meson
    ninja
    pkg-config
    wayland-scanner
  ];

  buildInputs = [
    wlroots_0_20
    wayland
    wayland-protocols
    libxkbcommon
    libdrm
    pixman
    libgbm
    libglvnd
    glslang
    libxcb
    libxcb-wm
    libxcb-render-util
    libxcb-image
    libxcb-errors
    json_c
    lcms2
  ];

  # The project deliberately treats warnings as errors. Avoid the unrelated
  # fortify warning produced by combining Meson's debug -O0 with Nix's default.
  hardeningDisable = [ "fortify" ];

  mesonFlags = [
    "--buildtype=debugoptimized"
    "-Dscenefx:examples=false"
  ];

  postInstall = ''
    # SceneFX is an implementation detail of Planar, not a public SDK.
    rm -rf "$out/include" "$out/lib/pkgconfig"
  '';

  meta = {
    description = "Infinite-canvas Wayland compositor based on wlroots and SceneFX";
    license = lib.licenses.mit;
    platforms = [ "x86_64-linux" ];
    mainProgram = "planar";
  };
})
