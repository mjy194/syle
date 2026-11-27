# Windows serial command channel

The Windows ACPI profile exposes COM1 at 0x3f8 / IRQ4. Syle forwards this UART
through the M2 management serial connection, including Windows serial.sys
buffered writes using REP OUTSB. The UART retains its existing bounded FIFOs;
the host client paces input at 25 bytes per second.

Start a Windows build with `m2/run.py --socket`, create/start the guest and
press `a` in the management terminal. Disconnecting the serial client keeps
the guest and its attached mode running. Only one client should own the socket.

Run this once in Windows (PowerShell inherits the launching user's rights):

```powershell
$p=[IO.Ports.SerialPort]::new('COM1');$p.Open();$p.WriteLine('SYLE_BOOT');iex $p.ReadLine()
```

Wait for `SYLE_BOOT` on the host, disconnect the terminal, then install the
agent and execute the first command through the same local socket:

```sh
python3 m2/windows/serial-command.py RUN/serial.sock \
  '[IO.Ports.SerialPort]::GetPortNames(); sc.exe query HyperPlatform' \
  --install-agent m2/windows/serial-agent.ps1 --timeout 180
```

Further commands need no keyboard input or screenshots:

```sh
python3 m2/windows/serial-command.py RUN/serial.sock 'Get-Date -Format o'
```

For administrator operations, place `serial-start.ps1`, `serial-agent.ps1`
and the intended `HyperPlatform.sys` in the same guest directory. Launch
`serial-start.ps1` on demand from elevated Windows PowerShell, with process
execution policy `Bypass` when required. The wrapper requires administrator
rights, configures the HyperPlatform service to use that driver, opens COM1
and starts the agent. Once `SYLE_SERIAL_READY` arrives, use the client without
`--install-agent`. Verify elevation and configuration through the channel:

```powershell
([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
sc.exe qc HyperPlatform
```

`--trace FILE` retains raw serial diagnostics even if a driver load terminates
the VM. `--interval .01` selects the faster input pacing used successfully in
the administrator-agent transfer. A private qcow2 backing layer can be passed
to `m2/run.py` with `--disk-overlay` to retain test configuration between runs.

Replies are UTF-8 JSON with a request ID, output and native-command exit code,
or a PowerShell error. The client ignores unrelated boot messages and replies
for other request IDs. It never retries a timed-out command: its effects may
already have occurred. The agent lives in the PowerShell process; repeat the
bootstrap after that process exits or Windows restarts.

On 2026-11-26 the four-vCPU nested Windows build passed a live round trip:
COM1 enumeration, hostname and HyperPlatform service status; a PowerShell
exception; and UTF-8 output with native exit code 7. Evidence is in
`efi/build/win11-serial-run-20261126-v3/serial-*-result.json`. Windows remained
running after these checks. The session used a disposable disk snapshot.
