param(
  [Parameter(Mandatory = $true)][string]$InstallDir
)

# Runs at uninstall time (deferred custom action). Removes the Tes autostart
# value under HKCU\...\Run, but only if it points at this install, so a Tes
# running from somewhere else is never affected.

$ErrorActionPreference = 'SilentlyContinue'

$key      = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
$expected = Join-Path $InstallDir 'tes.exe'
$current  = (Get-ItemProperty -Path $key -Name 'Tes' -ErrorAction SilentlyContinue).'Tes'

if ($null -ne $current -and $current.Trim().Trim('"') -ieq $expected) {
  Remove-ItemProperty -Path $key -Name 'Tes'
}

exit 0
