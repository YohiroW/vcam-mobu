[CmdletBinding()]
param(
    [string] $GatewayPath,
    [ValidateRange(1, 65535)] [int] $WsPort = 8080,
    [ValidatePattern('^[\w .-]+$')] [string] $RulePrefix = 'UnrealVCamGateway',
    [switch] $Remove,
    [switch] $DryRun
)

$ErrorActionPreference = 'Stop'
if (!$GatewayPath) {
    $GatewayPath = @('vcam_gateway.exe', '..\vcam_gateway.exe', '..\build\gateway\vcam_gateway.exe') |
        ForEach-Object { Join-Path $PSScriptRoot $_ } |
        Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
}
if (!$GatewayPath -or !(Test-Path -LiteralPath $GatewayPath -PathType Leaf)) {
    throw 'Gateway executable not found. Pass -GatewayPath with the full path to vcam_gateway.exe.'
}
$program = (Resolve-Path -LiteralPath $GatewayPath).ProviderPath
$rules = @(
    @{ Name = "$RulePrefix-Discovery"; Title = "$RulePrefix - Discovery UDP 6667"; Protocol = 'UDP'; Port = '6667' }
    @{ Name = "$RulePrefix-Signalling"; Title = "$RulePrefix - Signalling TCP $WsPort"; Protocol = 'TCP'; Port = "$WsPort" }
    @{ Name = "$RulePrefix-WebRTC"; Title = "$RulePrefix - WebRTC UDP"; Protocol = 'UDP'; Port = 'Any' }
)
if (!$DryRun) {
    $principal = [Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent())
    if (!$principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw 'Open PowerShell as Administrator and run configure_firewall.ps1 again, or use -DryRun to preview.'
    }
}
foreach ($rule in $rules) {
    $action = if ($Remove) {
        'Remove'
    } else {
        'Create/update'
    }
    Write-Output "$action '$($rule.Title)' | Name=$($rule.Name) Direction=Inbound Action=Allow Enabled=True Profile=Any Protocol=$($rule.Protocol) LocalPort=$($rule.Port) Program='$program'"
    if ($DryRun) {
        continue
    }
    $identity = @{ Name = $rule.Name; PolicyStore = 'PersistentStore' }
    $existing = Get-NetFirewallRule @identity -ErrorAction SilentlyContinue
    if ($Remove) {
        if ($existing) {
            Remove-NetFirewallRule @identity
        }
        continue
    }
    $spec = @{ Direction = 'Inbound'; Action = 'Allow'; Enabled = 'True'; Profile = 'Any'
               Protocol = $rule.Protocol; LocalPort = $rule.Port; Program = $program }
    if ($existing) {
        Set-NetFirewallRule @identity @spec -NewDisplayName $rule.Title
    } else {
        New-NetFirewallRule @identity @spec -DisplayName $rule.Title | Out-Null
    }
}
