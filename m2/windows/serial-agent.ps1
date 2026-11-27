# Bootstrap in Windows PowerShell with COM1 already open as $p.
# Each ASCII JSON request has an id and a command. One JSON reply follows.
$p.Encoding = [Text.Encoding]::UTF8
$p.WriteLine('SYLE_SERIAL_READY')
try {
    while ($p.IsOpen) {
        $request = $null
        try {
            $request = $p.ReadLine() | ConvertFrom-Json
            $global:LASTEXITCODE = $null
            $ErrorActionPreference = 'Stop'
            $output = & ([scriptblock]::Create($request.command)) 2>&1 | Out-String
            $reply = @{ id = $request.id; ok = $true; exitCode = $global:LASTEXITCODE; output = $output }
        } catch {
            $reply = @{ id = $request.id; ok = $false; error = $_.ToString() }
        }
        $p.WriteLine(($reply | ConvertTo-Json -Compress -Depth 4))
    }
} finally {
    $p.Close()
}
