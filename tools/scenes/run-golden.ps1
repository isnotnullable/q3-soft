# Golden-image pictures on Windows: frames of a demo, and the scripted scenes,
# in each renderer. Same as run-golden.sh (see there); Windows PowerShell 5.1.
#
#   powershell -ExecutionPolicy Bypass -File tools\scenes\run-golden.ps1 `
#       -Game C:\Games\q3-soft -Out C:\q3-golden [-Renderers opengl1,soft]
#       [-Demo four] [-Shots 100,300,500] [-Width 1920] [-Height 1080]
#
# -Game is the folder with ioquake3.exe, renderer_*.dll and baseq3\ (your own
# pak files). The game's home folder is a scratch folder, so your config,
# profiles and screenshots are not touched. Pictures go to <Out>\<renderer>\;
# then: python tools\scenes\compare.py <Out>\opengl1 <Out>\soft
param(
	[Parameter(Mandatory = $true)][string]$Game,
	[Parameter(Mandatory = $true)][string]$Out,
	[string[]]$Renderers = @('opengl1', 'soft'),
	[string]$Demo = 'four',
	[int[]]$Shots = @(100, 300, 500, 800, 1200, 1600, 2000),
	[int]$Width = 1920,
	[int]$Height = 1080
)
$ErrorActionPreference = 'Stop'
$Game = (Resolve-Path $Game).Path
$exe = @('ioquake3.exe', 'ioquake3.x86_64.exe') | ForEach-Object { Join-Path $Game $_ } |
	Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $exe) { Write-Host "No ioquake3.exe in $Game"; exit 1 }
$here = $PSScriptRoot
$home3 = Join-Path ([IO.Path]::GetTempPath()) ('q3-golden-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force -Path (Join-Path $home3 'baseq3\scenes') | Out-Null
New-Item -ItemType Directory -Force -Path $Out | Out-Null
Copy-Item (Join-Path $here '*.cfg') (Join-Path $home3 'baseq3\scenes')
$shotsDir = Join-Path $home3 'baseq3\screenshots'

function Invoke-Game([string]$ref, [string[]]$extra) {
	$qargs = @('+set', 'fs_basepath', "`"$Game`"", '+set', 'fs_homepath', "`"$home3`"",
		'+set', 'cl_renderer', $ref, '+set', 'r_mode', '-1', '+set', 'r_customwidth', $Width,
		'+set', 'r_customheight', $Height, '+set', 'r_fullscreen', '0', '+set', 's_initsound', '0',
		'+set', 'com_introplayed', '1', '+set', 'in_nograb', '1', '+set', 'com_seed', '1',
		'+set', 'r_dynamiclight', '1', '+set', 'r_flares', '0',
		'+set', 'r_swapInterval', '0', '+set', 'com_maxfps', '0') + $extra
	$p = Start-Process -FilePath $exe -ArgumentList $qargs -WorkingDirectory $Game -PassThru
	if (-not $p.WaitForExit(10 * 60 * 1000)) { $p.Kill(); Write-Host '  stopped after 10 minutes' }
}

foreach ($ref in $Renderers) {
	$dest = Join-Path $Out $ref
	New-Item -ItemType Directory -Force -Path $dest | Out-Null
	if (Test-Path $shotsDir) { Remove-Item -Recurse -Force $shotsDir }
	Write-Host "$Demo frames on $ref ..."
	Invoke-Game $ref @('+set', 'cl_timedemoMsec', '10', '+set', 'bench_demo', $Demo,
		'+set', 'bench_shots', "`"$($Shots -join ' ')`"", '+set', 'bench_out', "`"$home3\bench.json`"",
		'+set', 'bench_quit', '1', '+set', 'timedemo', '1', '+demo', $Demo)
	Get-ChildItem (Join-Path $here '*.cfg') | Where-Object { $_.BaseName -notlike '_*' } | ForEach-Object {
		$scene = $_.BaseName
		Write-Host "$scene on $ref ..."
		Invoke-Game $ref @('+exec', "scenes/$scene.cfg")
		$shot = Get-ChildItem (Join-Path $shotsDir 'shot*.tga') -ErrorAction SilentlyContinue |
			Sort-Object LastWriteTime -Descending | Select-Object -First 1
		if ($shot) { Move-Item $shot.FullName (Join-Path $shotsDir "$scene-$ref.tga") -Force }
	}
	$n = 0
	Get-ChildItem (Join-Path $shotsDir '*.tga') -ErrorAction SilentlyContinue | ForEach-Object {
		Move-Item $_.FullName $dest -Force; $n++
	}
	Write-Host "${ref}: $n pictures in $dest"
}
Remove-Item -Recurse -Force $home3
