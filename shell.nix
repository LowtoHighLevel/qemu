{ pkgs ? import <nixpkgs> {} }:

pkgs.mkShell {
  name = "lthl-qemu-dev";

  nativeBuildInputs = with pkgs; [
    # Compiler and build tools
    gcc
    gnumake
    meson
    ninja
    pkg-config
    python3

    # QEMU build utilities
    git
    flex
    bison
    bc
    dtc

    # Development tools
    gdb
    ccache
  ];

  buildInputs = with pkgs; [
    # Core QEMU dependencies
    glib
    pixman
    zlib
    libffi
    dtc
  ];

  shellHook = ''
    echo "LTHLv2 QEMU development environment"
    echo "GCC: $(gcc --version | head -n 1)"
    echo "Meson: $(meson --version)"
    echo "Ninja: $(ninja --version)"
  '';
}
