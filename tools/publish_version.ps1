# Служебный файл для publish.bat и release.bat.
# Режим задаёт переменная NECRADIO_DO: list, next, validate или bump.
# Токен GitHub этот файл не читает.
$ErrorActionPreference = 'Stop'
$utf8 = New-Object System.Text.UTF8Encoding $false
$root = Split-Path -Parent $PSScriptRoot

function Fail([string]$text, [int]$code) {
    [Console]::Error.WriteLine($text)
    exit $code
}

function Temp-Dir {
    foreach ($name in @('TEMP', 'TMP', 'TMPDIR')) {
        $v = [Environment]::GetEnvironmentVariable($name)
        if (-not [string]::IsNullOrWhiteSpace($v)) { return $v }
    }
    return [IO.Path]::GetTempPath().TrimEnd('\', '/')
}

function Write-CommitFile([string]$text) {
    $path = Join-Path (Temp-Dir) 'necradio-commit.txt'
    [IO.File]::WriteAllText($path, ($text.TrimEnd() + "`n"), $utf8)
}

function Unquote([string]$s) {
    $s = $s.Trim()
    if ($s.StartsWith('"') -and $s.EndsWith('"') -and $s.Length -ge 2) {
        $s = $s.Substring(1, $s.Length - 2).Replace('\"', '"').Replace('\\', '\')
    }
    return $s
}

# list: собрать сообщение коммита из git status. Код 3 — правок нет.
if ($env:NECRADIO_DO -eq 'list') {
    Push-Location $root
    $raw = @( & git -c core.quotepath=false status --porcelain=v1 -uall )
    if ($LASTEXITCODE -ne 0) { Fail 'git status не выполнился' 1 }
    $added = New-Object System.Collections.Generic.List[string]
    $modified = New-Object System.Collections.Generic.List[string]
    $deleted = New-Object System.Collections.Generic.List[string]
    $renamed = New-Object System.Collections.Generic.List[string]
    foreach ($line in $raw) {
        if ([string]::IsNullOrWhiteSpace($line) -or $line.Length -lt 4) { continue }
        $xy = $line.Substring(0, 2)
        $path = $line.Substring(3)
        if ($xy.Contains('U') -or $xy -eq 'AA' -or $xy -eq 'DD') {
            Fail "Сначала разрешите конфликт: $path" 4
        }
        $kind = [string]$xy[0]
        if ($kind -eq 'R' -or $kind -eq 'C') {
            $parts = $path -split ' -> ', 2
            if ($parts.Length -eq 2) {
                # В коротком статусе git пишет «старое -> новое».
                $old = Unquote $parts[0]
                $neu = Unquote $parts[1]
                if ($kind -eq 'R') { [void]$renamed.Add("$old -> $neu") }
                else { [void]$added.Add($neu) }
                continue
            }
        }
        $path = Unquote $path
        if ($xy -eq '??' -or $xy.Contains('A') -or $xy.Contains('?')) { [void]$added.Add($path) }
        elseif ($xy.Contains('D')) { [void]$deleted.Add($path) }
        else { [void]$modified.Add($path) }
    }
    Pop-Location
    if (($added.Count + $modified.Count + $deleted.Count + $renamed.Count) -eq 0) { exit 3 }

    $when = Get-Date -Format 'yyyy-MM-dd HH:mm'
    $title = "Обновление $when"
    $body = New-Object System.Collections.Generic.List[string]
    function Add-Section([string]$name, $items) {
        if ($items.Count -eq 0) { return }
        [void]$script:body.Add($name)
        foreach ($item in ($items | Sort-Object)) { [void]$script:body.Add("- $item") }
        [void]$script:body.Add('')
    }
    Add-Section 'Добавлены:' $added
    Add-Section 'Изменены:' $modified
    Add-Section 'Удалены:' $deleted
    Add-Section 'Переименованы:' $renamed
    $text = $title + "`n`n" + ($body -join "`n")
    Write-CommitFile $text
    Write-Host $text
    exit 0
}

# next: последний тег v2.1 (или номер в исходниках) и следующий, 2.1 -> 2.2.
if ($env:NECRADIO_DO -eq 'next') {
    function Test-Ver([string]$s) {
        return $s -match '^[0-9]+\.[0-9]+(\.[0-9]+)?$'
    }
    function Ver-Key([string]$v) {
        $p = @($v.Split('.') | ForEach-Object { [int]$_ })
        while ($p.Count -lt 3) { $p += 0 }
        return ('{0:D6}.{1:D6}.{2:D6}' -f $p[0], $p[1], $p[2])
    }
    function Bump-Last([string]$v) {
        $p = @($v.Split('.'))
        $p[-1] = [string]([int]$p[-1] + 1)
        return ($p -join '.')
    }
    $names = New-Object System.Collections.Generic.List[string]
    Push-Location $root
    foreach ($tag in @( & git tag -l 'v*' )) {
        if ($tag -match '^[vV](.+)$') {
            $num = $Matches[1]
            if (Test-Ver $num) { [void]$names.Add($num) }
        }
    }
    $remote = @( & git ls-remote --tags origin 'refs/tags/v*' )
    if ($LASTEXITCODE -ne 0) { Fail 'Не удалось спросить теги у GitHub. Проверьте интернет.' 1 }
    Pop-Location
    foreach ($row in $remote) {
        # Обычный тег и аннотированный (в конце бывает ^{}).
        if ($row -match 'refs/tags/(v[0-9]+\.[0-9]+(?:\.[0-9]+)?)(\^\{\})?$') {
            $name = $Matches[1]
            if ($name -match '^[vV](.+)$') {
                $num = $Matches[1]
                if (Test-Ver $num) { [void]$names.Add($num) }
            }
        }
    }
    $cmake = [IO.File]::ReadAllText((Join-Path $root 'CMakeLists.txt'))
    $src = [regex]::Matches($cmake, 'set\(PROJECT_VER "([0-9]+\.[0-9]+(?:\.[0-9]+)?)"\)')
    if ($src.Count -ne 1) { Fail 'В CMakeLists.txt не найден номер версии' 1 }
    [void]$names.Add($src[0].Groups[1].Value)

    $best = $null
    $bestKey = ''
    foreach ($name in $names) {
        $key = Ver-Key $name
        if ($null -eq $best -or $key -gt $bestKey -or ($key -eq $bestKey -and $name.Length -gt $best.Length)) {
            $best = $name
            $bestKey = $key
        }
    }
    $taken = @{}
    foreach ($name in $names) { $taken[$name] = $true }
    $next = Bump-Last $best
    $guard = 0
    while ($taken.ContainsKey($next)) {
        $next = Bump-Last $next
        $guard++
        if ($guard -gt 50) { Fail 'Не удалось подобрать свободный номер' 1 }
    }
    $out = Join-Path (Temp-Dir) 'necradio-next.txt'
    [IO.File]::WriteAllText($out, $next, [Text.Encoding]::ASCII)
    Write-Host "Сейчас: $best"
    Write-Host "Дальше: $next"
    exit 0
}

if ($env:NECRADIO_DO -eq 'bump') {
    $ver = $env:NECRADIO_VER
    if ($ver -notmatch '^[0-9]+\.[0-9]+(\.[0-9]+)?$') { Fail 'Плохой номер для записи' 2 }
    if ($ver.Length -gt 31) { Fail 'Номер длиннее 31 символа' 2 }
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
    # Релиз с перепрошивкой по USB: уровень +1 и текст для радио. Обычный релиз файл не
    # трогает: радио, пропустившее такую версию, увидит сообщение и на следующих.
    if ($env:NECRADIO_USB -eq '1') {
        $path = Join-Path $root 'components\web\usb_notice.json'
        $old = [IO.File]::ReadAllText($path) | ConvertFrom-Json
        $level = [int]$old.level
        # повтор прерванного релиза с тем же номером: уровень уже поднят
        if ($old.version -ne $ver) { $level++ }
        $json = [ordered]@{
            level = $level; version = $ver
            ru = [string]$env:NECRADIO_USB_RU; en = [string]$env:NECRADIO_USB_EN
        } | ConvertTo-Json
        [IO.File]::WriteAllText($path, ($json -replace "`r`n", "`n") + "`n", $utf8)
        Write-Host "Перепрошивка по USB: уровень $level"
    }
    Write-CommitFile "Версия $ver"
    exit 0
}

# validate: номер как 2.2 или 2.2.0, буква v в начале необязательна.
$raw = $env:REL
if ($null -eq $raw) { $raw = '' }
$raw = $raw.Trim()
$out = Join-Path (Temp-Dir) 'necradio-ver.txt'
if (Test-Path -LiteralPath $out) { Remove-Item -LiteralPath $out -Force }
if ($raw -eq '') { Fail 'Номер версии пустой' 2 }
if ($raw -notmatch '^[vV]?([0-9]+\.[0-9]+(\.[0-9]+)?)$') {
    Fail 'Номер должен быть как 2.2 или 2.2.0' 2
}
$num = $Matches[1]
if ($num.Length -gt 31) { Fail 'Номер длиннее 31 символа' 2 }
[IO.File]::WriteAllText($out, $num, [Text.Encoding]::ASCII)
exit 0
