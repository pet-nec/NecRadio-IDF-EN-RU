# Номер версии для publish.bat.
# Режим задаёт переменная NECRADIO_DO: validate, msg или bump.
# Токен GitHub этот файл не читает.
$ErrorActionPreference = 'Stop'
$utf8 = New-Object System.Text.UTF8Encoding $false

function Write-CommitFile([string]$text) {
    $path = Join-Path $env:TEMP 'necradio-commit.txt'
    [IO.File]::WriteAllText($path, ($text.Trim() + "`n"), $utf8)
}

function Fail([string]$text, [int]$code) {
    [Console]::Error.WriteLine($text)
    exit $code
}

$do = $env:NECRADIO_DO
if ([string]::IsNullOrWhiteSpace($do)) { $do = 'validate' }

if ($do -eq 'msg') {
    # Пустое описание заменяем на «Обновление».
    $text = $env:DESC
    if ([string]::IsNullOrWhiteSpace($text)) {
        $text = -join [char[]](0x041E,0x0431,0x043D,0x043E,0x0432,0x043B,0x0435,0x043D,0x0438,0x0435)
    }
    Write-CommitFile $text
    exit 0
}

if ($do -eq 'bump') {
    $ver = $env:NECRADIO_VER
    if ($ver -notmatch '^[0-9]+\.[0-9]+(\.[0-9]+)?$') { Fail 'Плохой номер для записи' 2 }
    if ($ver.Length -gt 31) { Fail 'Номер длиннее 31 символа' 2 }
    $root = Split-Path -Parent $PSScriptRoot
    function Update-VersionFile([string]$rel, [string]$pattern, [string]$rebuild) {
        $path = Join-Path $root ($rel -replace '/', '\')
        $text = [IO.File]::ReadAllText($path)
        $found = [regex]::Matches($text, $pattern)
        if ($found.Count -ne 1) { Fail "Номер версии не найден в $rel ($($found.Count))" 1 }
        $m = $found[0]
        $piece = $rebuild.Replace('@@', $ver)
        $new = $text.Remove($m.Index, $m.Length).Insert($m.Index, $piece)
        if ($new -ne $text) { [IO.File]::WriteAllText($path, $new, $utf8) }
    }
    Update-VersionFile 'CMakeLists.txt' 'set\(PROJECT_VER "[0-9]+\.[0-9]+(?:\.[0-9]+)?"\)' 'set(PROJECT_VER "@@")'
    Update-VersionFile 'components/app/include/app_features.h' '#define FW_VERSION "[0-9]+\.[0-9]+(?:\.[0-9]+)?"' '#define FW_VERSION "@@"'
    # Сообщение второго коммита: «Версия 2.2».
    $word = -join [char[]](0x0412,0x0435,0x0440,0x0441,0x0438,0x044F)
    Write-CommitFile "$word $ver"
    exit 0
}

# validate: пустой ввод — релиза нет. Иначе номер без буквы v, в файл TEMP.
$raw = $env:REL
if ($null -eq $raw) { $raw = '' }
$raw = $raw.Trim()
$out = Join-Path $env:TEMP 'necradio-ver.txt'
if (Test-Path -LiteralPath $out) { Remove-Item -LiteralPath $out -Force }
if ($raw -eq '') { exit 0 }
if ($raw -notmatch '^[vV]?([0-9]+\.[0-9]+(\.[0-9]+)?)$') {
    Fail 'Номер должен быть как 2.2 или 2.2.0' 2
}
$num = $Matches[1]
if ($num.Length -gt 31) { Fail 'Номер длиннее 31 символа' 2 }
[IO.File]::WriteAllText($out, $num, [Text.Encoding]::ASCII)
exit 0
