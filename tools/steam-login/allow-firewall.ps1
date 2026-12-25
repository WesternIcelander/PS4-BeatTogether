# Lets one PS4, and nothing else, reach steam-login through Windows Firewall. Run as administrator:
#
#   powershell -ExecutionPolicy Bypass -File allow-firewall.ps1 -Ps4 <address of the PS4> [-Port 8990] [-Exe <path>]
#
# Windows adds block rules for a program when its firewall question is closed or not answered, and a block rule wins
# over an allow rule. So this removes the inbound block rules for exactly this steam-login.exe, then adds its own rule.
#Requires -RunAsAdministrator
param(
    [Parameter(Mandatory)] [System.Net.IPAddress] $Ps4,
    [ValidateRange(1, 65535)] [int] $Port = 8990,
    [string] $Exe = (Join-Path $PSScriptRoot '..\..\build\steam-login\bin\steam-login.exe')
)
$ErrorActionPreference = 'Stop'
$name = 'BeatTogether steam-login (PS4)'
$Exe = (Resolve-Path $Exe).Path

$old = @(Get-NetFirewallApplicationFilter -Program $Exe -ErrorAction SilentlyContinue | Get-NetFirewallRule |
    Where-Object { $_.Direction -eq 'Inbound' -and ($_.Action -eq 'Block' -or $_.DisplayName -eq $name) })
$old | ForEach-Object { "Removing: $($_.DisplayName) ($($_.Action), $($_.Profile))"; $_ | Remove-NetFirewallRule }

New-NetFirewallRule -DisplayName $name -Direction Inbound -Action Allow -Program $Exe -Protocol TCP -LocalPort $Port `
    -RemoteAddress $Ps4.ToString() -Profile Private | Out-Null
"Added: $name, TCP $Port, only from $Ps4, private networks only"
