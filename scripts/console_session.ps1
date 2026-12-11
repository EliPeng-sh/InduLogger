# M2.3 board test: console command injection + transcript capture in ONE
# session (COM port is exclusive). Sends chars TYPEWRITER-STYLE: the STM32
# console line reader polls 1 byte per 50 ms CommTask pass (no RX FIFO/DMA
# on USART2), so a whole line sent as one burst overruns RDR and all but
# the first byte are lost (board-verified 2026-12-10). ~20 chars/s matches
# the design intent (human typing).
# usage: console_session.ps1 <COM> <outfile> <line1>[,<line2>,...]  (list:
# use PowerShell invocation with -Lines @("a","b"), or CLI single string
# with comma separators: "wifi?,p")
param([string]$Port = "COM17",
      [string]$OutFile = "C:\temp\console_session.txt",
      [string[]]$Lines = @("wifi?"))
$sp = New-Object System.IO.Ports.SerialPort $Port,115200,None,8,One
$sp.ReadBufferSize = 65536
$sp.Open()
Start-Sleep -Milliseconds 300
# CLI interop: a single comma-joined argument is split here
if ($Lines.Count -eq 1 -and $Lines[0] -match ',') {
    $Lines = $Lines[0] -split ','
}
$log = New-Object System.Collections.Generic.List[string]
foreach ($l in $Lines) {
    $log.Add(">> TX: $l")
    foreach ($c in $l.ToCharArray()) {
        $sp.Write([string]$c)
        Start-Sleep -Milliseconds 60
    }
    $sp.Write("`n") # terminator: its own 1-byte burst
    $t0 = Get-Date
    while (((Get-Date) - $t0).TotalSeconds -lt 8) {
        $log.Add($sp.ReadExisting())
        Start-Sleep -Milliseconds 200
    }
}
$log.Add($sp.ReadExisting())
$sp.Close()
[System.IO.File]::WriteAllLines($OutFile, $log)
Write-Output "WROTE $OutFile"
