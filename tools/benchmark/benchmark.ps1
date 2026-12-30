# q3-soft benchmark: every renderer on the benchmark demos, one results file
# for this machine in benchmarks\, ready to commit to the repository.
# Ported from quake2-modern's tools/benchmark (GPL v2).
#
#   Copy benchmark.ps1 and benchmark.bat next to ioquake3.exe and run
#   benchmark.bat (double-click is fine), or:
#   powershell -ExecutionPolicy Bypass -File benchmark.ps1 [-Demos four,stress]
#       [-Renderers soft,opengl1,opengl2] [-Width 1920] [-Height 1080] [-Upload]
#
# Each run is a timedemo that advances 10 ms of game time a frame
# (cl_timedemoMsec 10): 100 pictures a game second, the same 100 moments in
# every renderer, so frame N of one run is the same picture as frame N of
# another and charts.py compares them frame by frame.
#
# -Upload opens a pull request on GitHub that adds the results file to
# benchmarks\ (never a push to main). It needs a GitHub token, set up once:
# see "Uploading results" in tools/benchmark/README.md. The token is read from
# the environment variable Q3_BENCH_TOKEN, or from the GitHub CLI (gh) when
# it is installed and signed in. It is never written anywhere, never passed
# on a command line, and no password is ever asked for.
#
# Default demos: four (the demo in Quake 3's pak0.pk3), plus stress when
# baseq3\demos\stress.dm_68 exists. Renderers that aren't installed next to
# the game are skipped. Runs in a window at -Width x -Height with vsync, the
# frame cap and sound off. The game's home folder is pointed at a scratch
# folder (bench-home\), so your q3config.cfg, profiles and screenshots are
# not touched. The file holds the CPU model and features, cores, RAM, OS
# version, GPU and driver, resolution, build, fps and every frame's time: no
# user name, computer name or paths. Works in Windows PowerShell 5.1.
param(
	[string[]]$Demos = @(),
	[string[]]$Renderers = @('soft', 'opengl1', 'opengl2'),
	[int]$Width = 1920,
	[int]$Height = 1080,
	[switch]$Upload
)
$Repo = 'isnotnullable/q3-soft'
$ErrorActionPreference = 'Stop'
Set-Location -LiteralPath $PSScriptRoot
$exe = @('ioquake3.exe', 'ioquake3.x86_64.exe') | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $exe) {
	Write-Host 'Put benchmark.ps1 in the folder with ioquake3.exe.'
	exit 1
}
if ($Demos.Count -eq 0) {
	$Demos = @('four')
	if (Test-Path 'baseq3\demos\stress.dm_68') { $Demos += 'stress' }
}
$Renderers = @($Renderers | Where-Object {
	if (Test-Path "renderer_$_.dll") { $true } else { Write-Host "renderer_$_.dll not here; skipping $_"; $false }
})

# file name: date, CPU and GPU, letters and digits only
$cpu = (Get-CimInstance Win32_Processor | Select-Object -First 1).Name
$gpu = (Get-CimInstance Win32_VideoController |
	Where-Object { $_.Name -notmatch 'Basic|Remote|Virtual|Mirror' } |
	Select-Object -First 1).Name
$name = (Get-Date).ToUniversalTime().ToString('yyyy-MM-dd') + '-' + $cpu + '-' + $gpu
$name = $name -replace '\(R\)|\(TM\)|\bCPU\b|\bProcessor\b|with Radeon Graphics|\d+-Core', ''
$name = (($name -replace '[^A-Za-z0-9]+', '-').Trim('-')).ToLower()
New-Item -ItemType Directory -Force -Path 'benchmarks' | Out-Null
New-Item -ItemType Directory -Force -Path 'bench-home' | Out-Null
$out = (Join-Path $PSScriptRoot "benchmarks\$name.json")
$home3 = (Join-Path $PSScriptRoot 'bench-home')
if (Test-Path $out) { Remove-Item $out }

function Get-RunCount {
	if (-not (Test-Path $out)) { return 0 }
	try { return @((Get-Content -Raw $out | ConvertFrom-Json).runs).Count } catch { return 0 }
}

$failed = @()
$runs = 0
foreach ($demo in $Demos) {
	foreach ($ref in $Renderers) {
		Write-Host "$demo on $ref ..."
		$qargs = @('+set', 'fs_homepath', "`"$home3`"", '+set', 'cl_renderer', $ref,
			'+set', 'r_mode', '-1', '+set', 'r_customwidth', $Width, '+set', 'r_customheight', $Height,
			'+set', 'r_fullscreen', '0', '+set', 'r_swapInterval', '0', '+set', 'com_maxfps', '0',
			'+set', 's_initsound', '0', '+set', 'com_introplayed', '1', '+set', 'in_nograb', '1',
			'+set', 'cl_timedemoMsec', '10',
			'+set', 'bench_out', "`"$out`"", '+set', 'bench_demo', $demo, '+set', 'bench_quit', '1',
			'+set', 'timedemo', '1', '+demo', $demo)
		$p = Start-Process -FilePath ".\$exe" -ArgumentList $qargs -PassThru
		if (-not $p.WaitForExit(15 * 60 * 1000)) {
			Write-Host '  no result after 15 minutes; stopped'
			$p.Kill()
		}
		$before = $runs
		$runs = Get-RunCount
		if ($runs -le $before) {
			Write-Host "  failed: no result for $demo on $ref"
			$failed += "$demo/$ref"
		}
	}
}

function Get-BenchToken {
	if ($env:Q3_BENCH_TOKEN) { return $env:Q3_BENCH_TOKEN }
	if (Get-Command gh -ErrorAction SilentlyContinue) {
		try {
			$t = (& gh auth token 2>$null)
			if ($LASTEXITCODE -eq 0 -and $t) { return ([string]$t).Trim() }
		} catch { }
	}
	return $null
}

function Send-Results([string]$file, [string]$name) {
	$token = Get-BenchToken
	if (-not $token) {
		Write-Host 'Upload: no token. Set Q3_BENCH_TOKEN (see tools/benchmark/README.md) or sign in with gh.'
		return
	}
	[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
	$h = @{ Authorization = "Bearer $token"; Accept = 'application/vnd.github+json'; 'User-Agent' = 'q3soft-benchmark' }
	$api = "https://api.github.com/repos/$Repo"
	try {
		$main = Invoke-RestMethod -Headers $h -Uri "$api/git/ref/heads/main"
		$branch = "bench/$name-" + (Get-Date).ToUniversalTime().ToString('HHmmss')
		$body = @{ ref = "refs/heads/$branch"; sha = $main.object.sha } | ConvertTo-Json
		Invoke-RestMethod -Headers $h -Method Post -Uri "$api/git/refs" -Body $body | Out-Null
		$content = [Convert]::ToBase64String([IO.File]::ReadAllBytes((Resolve-Path $file)))
		$body = @{ message = "Benchmark results: $name"; content = $content; branch = $branch } | ConvertTo-Json
		Invoke-RestMethod -Headers $h -Method Put -Uri "$api/contents/benchmarks/$name.json" -Body $body | Out-Null
		$body = @{ title = "Benchmark results: $name"; head = $branch; base = 'main';
			body = "Results from tools/benchmark/benchmark.ps1. Run ``python tools/benchmark/charts.py`` after merging to update the charts." } | ConvertTo-Json
		$pr = Invoke-RestMethod -Headers $h -Method Post -Uri "$api/pulls" -Body $body
		Write-Host "Uploaded: $($pr.html_url)"
	} catch {
		Write-Host "Upload failed: $($_.Exception.Message)"
		Write-Host 'The results file is still here; you can add it by hand.'
	}
}

Write-Host ''
if ($Upload -and (Test-Path $out)) { Send-Results $out $name }
if (Test-Path $out) {
	Write-Host "Results: $out"
	Write-Host "Add it to the repository's benchmarks\ folder, then run"
	Write-Host '  python tools\benchmark\charts.py'
	Write-Host 'to update the charts in SOFT_CHANGES.md.'
} else {
	Write-Host 'No results were written; see bench-home\baseq3\qconsole.log (+set logfile 2) for why.'
}
if ($failed.Count -gt 0) {
	Write-Host ('Failed runs: ' + ($failed -join ', '))
	exit 1
}
exit 0
