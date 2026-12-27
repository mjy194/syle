# Source from a standalone N18–N24 driver.
cd "$(dirname "${BASH_SOURCE[0]}")/.."
. ./tests/build.sh

smp_check() {
    local name=$1 required=$2 forbidden=$3 status=0
    case "$name" in
        smp|smp-ipi)
            ASAN_OPTIONS=detect_leaks=0 sh ../krnl/tests/host_smp_topology.sh
            syle_build "efi_$name" smp-bootstrap-test
            ;;
        *)
            ASAN_OPTIONS=detect_leaks=0 sh ../experiments/smp/test.sh
            syle_build "efi_$name"
            ;;
    esac
    local log="$SYLE_BUILD_DIR/$name-tcg.log"
    QEMU_CPUS=2 ESP_DIR="$SYLE_BUILD_DIR/$name-esp" OVMF_VARS_RUNTIME="$SYLE_BUILD_DIR/vars-$name.fd" \
        timeout 90 scripts/run.sh smoke >"$log" 2>&1 || status=$?
    if [[ $status != 33 ]] || ! grep -Fq "$required" "$log" || grep -Eq "$forbidden" "$log"; then
        echo "SMP test $name failed (status $status), see $log" >&2
        return 1
    fi
}
