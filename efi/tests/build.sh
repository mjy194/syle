# Source from an EFI test after changing to the efi directory.
syle_build() {
    SYLE_BUILD_DIR=$(python3 -B tests/build_efi.py --print-dir)
    export SYLE_BUILD_DIR
    python3 -B tests/build_efi.py "$@"
}
