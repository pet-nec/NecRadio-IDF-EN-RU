# Re-encodes the hourly chimes for the "storage" partition (partitions.csv).
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\make_chime.ps1 [-Src <folder>] [-Lang ru]
# Source: a folder with mayak-00-00.mp3 .. mayak-23-00.mp3 (default: the mayak folder found
# under Instuctions). Output: chime\<Lang>\mayak-HH-00.mp3, MP3 96 kbit/s mono, no tags.
# The top CMakeLists.txt turns chime\ into a read-only FAT image (fatfs_create_rawflash_image).
# The 3.75 MB partition holds one language at 96 kbit/s (24 files, about 3.1 MB).
# Requires ffmpeg in PATH (winget install ffmpeg).
param(
    [string]$Src = '',
    [string]$Lang = 'ru'
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot

if (-not (Get-Command ffmpeg -ErrorAction SilentlyContinue)) {
    Write-Host 'ffmpeg not found in PATH (winget install ffmpeg)' -ForegroundColor Red
    exit 1
}
if (-not $Src) {
    $hit = Get-ChildItem -LiteralPath (Join-Path $root 'Instuctions') -Recurse -Filter 'mayak-00-00.mp3' -ErrorAction SilentlyContinue |
        Select-Object -First 1
    if (-not $hit) {
        Write-Host 'No mayak-00-00.mp3 under Instuctions; pass -Src <folder>' -ForegroundColor Red
        exit 1
    }
    $Src = $hit.DirectoryName
}
if ($Lang -notmatch '^[a-z]{2}$') {
    Write-Host "Lang must be two letters (ru, en), got: $Lang" -ForegroundColor Red
    exit 1
}
$dst = Join-Path $root "chime\$Lang"
New-Item -ItemType Directory -Force -Path $dst | Out-Null

$done = 0
for ($h = 0; $h -lt 24; $h++) {
    $name = 'mayak-{0:D2}-00.mp3' -f $h
    $in = Join-Path $Src $name
    if (-not (Test-Path -LiteralPath $in)) {
        Write-Host "missing $in" -ForegroundColor Yellow
        continue
    }
    # 0.5*L + 0.5*R keeps the level of the stereo original (plain -ac 1 came out 2.5 dB louder).
    & ffmpeg -nostdin -hide_banner -loglevel error -y -i $in -map 0:a:0 -map_metadata -1 `
        -af 'pan=mono|c0=0.5*c0+0.5*c1' -c:a libmp3lame -b:a 96k (Join-Path $dst $name)
    if ($LASTEXITCODE -ne 0) {
        Write-Host "ffmpeg failed on $in" -ForegroundColor Red
        exit 1
    }
    $done++
}
$bytes = (Get-ChildItem -LiteralPath (Join-Path $root 'chime') -Recurse -File | Measure-Object Length -Sum).Sum
Write-Host ("{0} files -> {1}; chime\ total {2:N2} MB of 3.75 MB" -f $done, $dst, ($bytes / 1MB)) -ForegroundColor Green
