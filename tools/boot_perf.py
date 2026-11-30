"""Summarize Syle Windows boot milestones and interval costs from ESP or serial."""
import argparse
from pathlib import Path
import re
import struct


def payload(data):
    if data.startswith(b"SYLELOG1"):
        if len(data) < 16:
            raise ValueError("truncated SYLELOG1 header")
        size, _ = struct.unpack_from("<II", data, 8)
        if size > len(data) - 16:
            raise ValueError("truncated SYLELOG1 payload")
        data = data[16:16 + size]

    return data


def records(data):
    for line in payload(data).decode("ascii", errors="replace").splitlines():
        match = re.search(r'PERF\.(BOOT|SAMPLE|SCREEN|USB) ((?:\w+=\w+ *)+)$', line)
        if match:
            fields = dict(pair.split("=") for pair in match[2].split())
            yield {k: int(v) if v.isdecimal() else v for k, v in fields.items()}


def usb_report(events, hz, window):
    for gen in sorted({e['gen'] for e in events if 'op' in e}):
        screens = [e for e in events if e["gen"] == gen and "event" in e]
        if not screens:
            continue
        if window and screens[0]["polls"] != 1:
            print(f'gen={gen}: first heartbeat missing; cannot align requested window')
            continue
        origin = screens[0]["tsc"]
        # Command counters cover completions since the preceding snapshot.
        # Select whole buckets, ending at each command record's timestamp.
        rows = [e for e in events if "op" in e and e["gen"] == gen and
                (window is None or window[0] <= (e["tsc"]-origin)/hz < window[1])]
        for op in ("write", "sync", "log_write", "log_sync"):
            group = [e for e in rows if e["op"] == op]
            if not group:
                continue
            n = sum(e["n"] for e in group)
            cbw, data, csw, yielded = (sum(e[k] for e in group)/hz
                                       for k in ("cbw", "data", "csw", "yielded"))
            worst = max(group, key=lambda e: e["max"])
            details = ""
            if "slow_cbw" in worst:
                slow_csw = worst["max"] - worst["slow_cbw"] - worst["slow_data"]
                details += (f' worst_CBW/DATA/CSW_ms={worst["slow_cbw"]*1000/hz:.2f}/'
                            f'{worst["slow_data"]*1000/hz:.2f}/{slow_csw*1000/hz:.2f}')
            if op == "write" and all("barrier_write" in e for e in group):
                details += (f' writes_within_barriers={sum(e["barrier_write"] for e in group)/hz:.3f}s'
                            f' writes_before_reads={sum(e["read_drain"] for e in group)/hz:.3f}s')
            print(f'gen={gen} {op:9s} n={n} KiB={sum(e["bytes"] for e in group)/1024:.1f} '
                  f'CBW={cbw:.3f}s DATA={data:.3f}s CSW={csw:.3f}s '
                  f'avg={(cbw+data+csw)*1000/n:.2f}ms max={worst["max"]*1000/hz:.2f}ms '
                  f'(tag={worst["tag"]}, {worst["slow_bytes"]} bytes) '
                  f'yielded_within_phases={yielded:.3f}s errors={sum(e["errors"] for e in group)}{details}')


def report(events, usb_only=False, window=None):
    # Heartbeats carry the same reference/TSC pair and survive long after
    # the initial boot samples have rolled out of the persisted window.
    samples = [e for e in events if "ref100ns" in e and "tsc" in e]
    pairs = [(a, b) for a, b in zip(samples, samples[1:])
             if a["gen"] == b["gen"] and b["ref100ns"] > a["ref100ns"] and b["tsc"] > a["tsc"]]
    if not pairs:
        print("Insufficient reference samples to convert TSC ticks to milliseconds.")
        for event in events:
            print(event)
        return
    # Use the longest aggregate reference interval, excluding VM restart gaps.
    ticks_per_ms = (sum(b["tsc"] - a["tsc"] for a, b in pairs) * 10000
                    / sum(b["ref100ns"] - a["ref100ns"] for a, b in pairs))
    if usb_only:
        if not any("op" in e for e in events):
            print("No command-phase measurements in this log.")
        usb_report(events, ticks_per_ms*1000, window)
        return
    origin = last_stage = events[0]["tsc"]
    previous = None
    previous_screen = None
    for event in events:
        if "op" in event:
            continue
        t = event["tsc"]
        print(f'{(t-origin)/ticks_per_ms:10.1f} ms  gen={event["gen"]}', end="  ")
        if "event" in event:
            print(f'{event["event"]}  lit={event["lit"]}/{event["pixels"]}  '
                  f'longest host poll gap={event["gap100ns"]/10000:.1f} ms', end="")
            if previous_screen and previous_screen["gen"] == event["gen"]:
                def change(key):
                    return event[key] - previous_screen[key]

                print(f'  window={change("ref100ns")/10000:.0f} ms  '
                      f'host polls={change("polls")}  BSP exits={change("exits")}  '
                      f'frames={change("frames")}  keyboard ready/read={change("key_ready")}/{change("key_reads")}  '
                      f'read/write/flush={change("read_ticks")/ticks_per_ms:.1f}/'
                      f'{change("write_ticks")/ticks_per_ms:.1f}/{change("flush_ticks")/ticks_per_ms:.1f} ms',
                      end="")
            print()
            previous_screen = event
        elif "stage" in event:
            print(f'{event["stage"]}  (+{(t-last_stage)/ticks_per_ms:.1f} ms since previous stage)')
            last_stage = t
        elif previous is None or event["gen"] != previous["gen"]:
            print(f'first sample, {event["vcpus"]} vCPUs')
            previous = event
        else:
            def delta(key):
                return event[key] - previous[key]

            print(f'window={delta("ref100ns")/10000:.0f} ms  '
                  f'BSP exits={delta("bsp_exits")}  '
                  f'read/write={delta("reads")/2048:.1f}/{delta("writes")/2048:.1f} MiB  '
                  f'flush={delta("flushes")}  disk={delta("disk_ticks")/ticks_per_ms:.1f} ms  '
                  f'max notify since start={event["max_notify_ticks"]/ticks_per_ms:.1f} ms  '
                  f'frames={delta("frames")}  draw={delta("draw_ticks")/ticks_per_ms:.1f} ms',
                  end="")
            for key, label in (("bsp_guest_ticks", "BSP guest"), ("ap_wait_ticks", "AP wait")):
                if key in event and key in previous:
                    print(f'  {label}={delta(key)/ticks_per_ms:.1f} ms', end="")
            print()
            previous = event


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("--usb", action="store_true", help="compare BOT command phases by guest generation")
    parser.add_argument("--window", type=float, nargs=2, metavar=("START", "END"),
                        help="report USB buckets ending in this interval, seconds from each first heartbeat")
    args = parser.parse_args()
    if args.window and (not args.usb or not 0 <= args.window[0] < args.window[1]):
        parser.error("--window requires --usb and 0 <= START < END")
    group = []
    try:
        data = payload(args.log.read_bytes())
        for event in records(data):
            if group and event.get("stage") == "host_cpu_start":
                report(group, args.usb, args.window)
                group.clear()
            group.append(event)
        if not group:
            parser.exit(1, "No PERF records in this boot log.\n")
        report(group, args.usb, args.window)
        last = data.rsplit(b"FMG.CREATE generation=", 1)[-1]
        for marker, label in ((b"FMG.S5_RECEIVED", "S5 request"),
                              (b"FMG.S5_DISK_FLUSHED", "S5 disk flush"),
                              (b"FMG.POWER_OFF", "guest power off")):
            print(f'{label}: {"recorded" if marker in last else "no marker in captured log"}')
    except (OSError, ValueError, KeyError) as exc:
        parser.exit(1, f"Cannot read boot profile: {exc}\n")


if __name__ == "__main__":
    main()
