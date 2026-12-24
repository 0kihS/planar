{ lib
, stdenv
, meson
, ninja
, pkg-config
, makeWrapper
, wayland-scanner
, wayland-protocols
, wlroots_0_20
, wayland
, libxkbcommon
, libdrm
, pixman
, mesa
, libgbm
, libglvnd
, glslang
, json_c
, xwayland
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
    makeWrapper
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
    xwayland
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

    for program in planar planarctl; do
      wrapProgram "$out/bin/$program" \
        --unset LD_LIBRARY_PATH \
        --unset LD_PRELOAD \
        --unset __EGL_VENDOR_LIBRARY_DIRS \
        --set __EGL_VENDOR_LIBRARY_FILENAMES "${mesa}/share/glvnd/egl_vendor.d/50_mesa.json" \
        --set GBM_BACKENDS_PATH "${mesa}/lib/gbm" \
        --set LIBGL_DRIVERS_PATH "${mesa}/lib/dri" \
        --set WLR_XWAYLAND "${xwayland}/bin/Xwayland"
    done
  '';

  passthru = {
    inherit mesa libgbm libglvnd;
  };

  meta = {
    description = "Infinite-canvas Wayland compositor based on wlroots and SceneFX";
    license = lib.licenses.mit;
    platforms = [ "x86_64-linux" ];
    mainProgram = "planar";
  };
})
