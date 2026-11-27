"""Sample Windows four-vCPU timing from a local stopped or running M2 QEMU fixture."""
import argparse
import json
from pathlib import Path
import socket
import struct
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("elf", type=Path)
    parser.add_argument("qmp", type=Path)
    parser.add_argument("--tsc-hz", type=float, required=True,
                        help="calibrated host TSC frequency in Hz")
    parser.add_argument("--check-ipi", action="store_true",
                        help="require overlapping AP interrupt delivery and reciprocal IPIs between every AP pair")
    args = parser.parse_args()
    if args.tsc_hz <= 0:
        parser.error("TSC frequency must be positive")
    locations = {}
    for line in subprocess.check_output(["nm", "-S", str(args.elf)], text=True).splitlines():
        fields = line.split()
        if len(fields) == 4 and fields[3] in ("win_round", "win_wait", "win_ipi_profile"):
            locations[fields[3]] = (int(fields[0], 16), int(fields[1], 16))
    if not {"win_round", "win_wait"}.issubset(locations):
        parser.error("requires the Windows host-parallel ELF matching the running VM")
    if args.check_ipi and "win_ipi_profile" not in locations:
        parser.error("--check-ipi requires a build with --trace-windows-ipi")
    # The ELF's loaded kernel symbols are identity mapped in this fixture.
    with tempfile.TemporaryDirectory() as tmp, socket.socket(socket.AF_UNIX) as sock:
        sock.settimeout(5)
        sock.connect(str(args.qmp))
        with sock.makefile("rwb", buffering=0) as stream:
            def command(name, **arguments):
                stream.write((json.dumps(dict(execute=name, arguments=arguments)) + "\n").encode())
                while True:
                    reply = json.loads(stream.readline())
                    if "return" in reply:
                        return reply["return"]
                    if "error" in reply:
                        raise RuntimeError(reply["error"])

            if "QMP" not in json.loads(stream.readline()):
                raise ValueError("missing QMP greeting")
            command("qmp_capabilities")

            def capture(name):
                address, size = locations[name]
                path = Path(tmp) / name
                command("pmemsave", val=address, size=size, filename=str(path))
                return path.read_bytes()

            rounds = capture("win_round")
            waits = capture("win_wait")
            ipi = capture("win_ipi_profile") if "win_ipi_profile" in locations else None
    operations = ("open", "close", "read", "write", "switch", "clear",
                  "invept", "shootdown", "reset", "clock", "run")
    if len(rounds) != 4 * 256 or len(waits) != len(operations) * 16:
        raise ValueError("unexpected Windows profile layout")
    report = {"vcpu": [], "bsp_wait": {}}
    for vcpu, row in enumerate(struct.iter_unpack("<Q56xQ56xQ56xQ56x", rounds)):
        count, *ticks = row
        report["vcpu"].append(dict(id=vcpu, rounds=count, **{
            name: raw / args.tsc_hz for name, raw in zip(
                ("prepare_s", "guest_and_transition_s", "restore_s"), ticks)
        }))
    for op, (calls, ticks) in zip(operations, struct.iter_unpack("<QQ", waits)):
        report["bsp_wait"][op] = dict(calls=calls, seconds=ticks / args.tsc_hz)
    if ipi is not None:
        counts = struct.unpack("<21Q", ipi)
        report["post_receipt_groups_by_accepted_ap_count"] = counts[16:20]
        report["post_receipt_groups_with_overlapping_interrupt_runs"] = counts[20]
        report["ap_ipis_accepted_by_sender_and_target"] = [counts[i:i+4] for i in range(0, 16, 4)]
    print(json.dumps(report, indent=2))
    if args.check_ipi:
        if not report["post_receipt_groups_with_overlapping_interrupt_runs"]:
            raise SystemExit("No overlapping AP runs with confirmed interrupt delivery")
        accepted = report["ap_ipis_accepted_by_sender_and_target"]
        missing = [(a, b) for a in range(1, 4) for b in range(1, 4)
                   if a != b and not accepted[a][b]]
        if missing:
            raise SystemExit(f"No confirmed IPI delivery for AP pairs {missing}")


if __name__ == "__main__":
    main()
