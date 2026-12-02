<#
.SYNOPSIS
  Sends a payload to the PS5's ELF loader (the Windows stand-in for "nc ps5 9021 < file").

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File tools\send-elf.ps1 -Ps5 192.168.1.20 -Elf HueAmbient-test-ps5.elf
#>
param(
    [Parameter(Mandatory = $true)][string]$Ps5,
    [Parameter(Mandatory = $true)][string]$Elf,
    [int]$Port = 9021
)

$ErrorActionPreference = "Stop"
try {
    $path = (Resolve-Path $Elf).Path
    $bytes = [IO.File]::ReadAllBytes($path)
    if ($bytes.Length -lt 4 -or $bytes[0] -ne 0x7F -or $bytes[1] -ne 0x45 -or $bytes[2] -ne 0x4C -or $bytes[3] -ne 0x46) {
        throw "$path is not an ELF file"
    }
    $tcp = New-Object Net.Sockets.TcpClient
    $ar = $tcp.BeginConnect($Ps5, $Port, $null, $null)
    if (-not $ar.AsyncWaitHandle.WaitOne(5000)) {
        throw "no ELF loader at ${Ps5}:${Port}. Run the jailbreak first, and check the PS5's IP address."
    }
    $tcp.EndConnect($ar)
    $stream = $tcp.GetStream()
    $stream.Write($bytes, 0, $bytes.Length)
    $stream.Flush()
    $tcp.Client.Shutdown([Net.Sockets.SocketShutdown]::Send)
    Start-Sleep -Milliseconds 500
    $tcp.Close()
    Write-Host "Sent $([IO.Path]::GetFileName($path)) ($($bytes.Length) bytes) to ${Ps5}:${Port}."
    Write-Host "Watch the PS5 for the 'Hue Ambient ... loaded' notification."
} catch {
    Write-Host "Error: $($_.Exception.Message)" -ForegroundColor Red
    exit 1
}
