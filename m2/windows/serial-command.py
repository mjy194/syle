"""Send one command to serial-agent.ps1 over the local QEMU serial socket."""
import argparse
import base64
from contextlib import nullcontext
import json
from pathlib import Path
import socket
import sys
import time
import uuid


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('socket')
    parser.add_argument('command')
    parser.add_argument('--timeout', type=float, default=60)
    parser.add_argument('--interval', type=float, default=0.04,
                        help='seconds between input bytes (default: 0.04)')
    parser.add_argument('--trace', type=Path, help='append raw serial output to this file')
    parser.add_argument('--install-agent', type=Path,
                        help='send this agent to the one-line PowerShell bootstrap first')
    args = parser.parse_args()
    if not 0.001 <= args.interval <= 1:
        parser.error('--interval must be between 0.001 and 1 second')
    request_id = uuid.uuid4().hex
    request = json.dumps({'id': request_id, 'command': args.command}).encode() + b'\n'
    if args.install_agent:
        encoded = base64.b64encode(args.install_agent.read_bytes()).decode('ascii')
        bootstrap = "iex ([Text.Encoding]::UTF8.GetString([Convert]::FromBase64String('" + encoded + "')))\n"
        request = bootstrap.encode('ascii') + request
    deadline = time.monotonic() + args.timeout
    with (args.trace.open('ab') if args.trace else nullcontext()) as trace, \
            socket.socket(socket.AF_UNIX) as connection:
        connection.settimeout(args.timeout)
        connection.connect(args.socket)
        # The outer UART and Syle's input queues are bounded. Pace input.
        for byte in request:
            if time.monotonic() >= deadline:
                raise TimeoutError('serial send timed out; command was not retried')
            connection.sendall(bytes([byte]))
            time.sleep(args.interval)
        buffer = b''
        while True:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise TimeoutError('serial reply timed out; command was not retried')
            connection.settimeout(remaining)
            data = connection.recv(65536)
            if not data:
                raise ConnectionError('VM serial connection closed before reply')
            if trace:
                trace.write(data)
                trace.flush()
            buffer += data
            while b'\n' in buffer:
                line, buffer = buffer.split(b'\n', 1)
                try:
                    reply = json.loads(line)
                except (ValueError, UnicodeError):
                    continue  # Boot diagnostics share this stream.
                if isinstance(reply, dict) and reply.get('id') == request_id:
                    print(json.dumps(reply, ensure_ascii=False, indent=2))
                    return 0 if reply.get('ok') and reply.get('exitCode') in (None, 0) else 1


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (OSError, TimeoutError) as error:
        print(str(error), file=sys.stderr)
        sys.exit(2)
