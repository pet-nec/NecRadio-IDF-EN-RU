@echo off
setlocal EnableExtensions
rem Русские буквы в окне. Релиз отдельно от обычной публикации.
chcp 65001 >nul
cd /d "%~dp0"
title NecRadio: релиз

rem 1. Git установлен и это репозиторий на ветке main.
where git >nul 2>&1
if errorlevel 1 (
  set "ERR=Git не найден. Установите Git для Windows и откройте этот файл снова."
  goto :fail
)
git rev-parse --is-inside-work-tree >nul 2>&1
if errorlevel 1 (
  set "ERR=Это не репозиторий Git. release.bat должен лежать в корне NecRadio-IDF-EN-RU."
  goto :fail
)
git remote get-url origin >nul 2>&1
if errorlevel 1 (
  set "ERR=Нет удалённого репозитория origin. Публиковать некуда."
  goto :fail
)
set "BRANCH="
for /f "delims=" %%B in ('git branch --show-current') do set "BRANCH=%%B"
if not "%BRANCH%"=="main" (
  set "ERR=Сейчас ветка не main. Релиз ставится только на main. Перейдите: git checkout main"
  goto :fail
)

rem 2. Если есть несохранённые правки — сначала обычная публикация, без лишней паузы.
git status --porcelain=v1 -uall > "%TEMP%\necradio-dirty.txt"
if errorlevel 1 (
  set "ERR=Не удалось прочитать git status."
  goto :fail
)
for %%A in ("%TEMP%\necradio-dirty.txt") do set "DIRTY=%%~zA"
if not "%DIRTY%"=="0" (
  call "%~dp0publish.bat" nopause
  if errorlevel 1 exit /b 1
)

rem 3. Последний тег сам подсказывает следующий номер. Enter его принимает.
echo.
set "NECRADIO_DO=next"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\publish_version.ps1"
set "RC=%ERRORLEVEL%"
if not "%RC%"=="0" (
  set "ERR=Не удалось подобрать следующий номер версии."
  goto :fail
)
set "PROPOSED="
set /p "PROPOSED="<"%TEMP%\necradio-next.txt"
if not defined PROPOSED (
  set "ERR=Не удалось прочитать предложенный номер."
  goto :fail
)
set "REL=%PROPOSED%"
echo.
set /p "REL=Номер новой версии (Enter — %PROPOSED%): "

rem 4. Проверить номер и что такого тега ещё нет.
set "NECRADIO_DO=validate"
del "%TEMP%\necradio-ver.txt" 2>nul
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\publish_version.ps1"
set "RC=%ERRORLEVEL%"
if not "%RC%"=="0" (
  set "ERR=Номер версии не подходит. Нужно как 2.2 или 2.2.0, без букв."
  goto :fail
)
set "VER="
set /p "VER="<"%TEMP%\necradio-ver.txt"
if not defined VER (
  set "ERR=Номер версии пустой."
  goto :fail
)
set "TAG=v%VER%"
git show-ref --verify --quiet "refs/tags/%TAG%"
set "RC=%ERRORLEVEL%"
if "%RC%"=="0" (
  set "ERR=Тег %TAG% уже есть на этом компьютере. Возьмите другой номер."
  goto :fail
)
rem Код 2 от ls-remote значит «такого тега нет». 0 — тег уже есть на GitHub.
git ls-remote --exit-code --tags origin "refs/tags/%TAG%" >nul 2>&1
set "RC=%ERRORLEVEL%"
if "%RC%"=="0" (
  set "ERR=Тег %TAG% уже есть на GitHub. Возьмите другой номер."
  goto :fail
)
if not "%RC%"=="2" (
  set "ERR=Не удалось проверить теги на GitHub. Проверьте интернет."
  goto :fail
)

rem 5. Записать номер в исходники, отправить main и поставить тег.
rem    По тегу v2.2 GitHub Actions сам соберёт релиз. Токен здесь не читается.
set "NECRADIO_DO=bump"
set "NECRADIO_VER=%VER%"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\publish_version.ps1"
set "RC=%ERRORLEVEL%"
if not "%RC%"=="0" (
  set "ERR=Не удалось записать номер версии в исходники."
  goto :fail
)
git add -- CMakeLists.txt components/app/include/app_features.h
git diff --cached --quiet
if errorlevel 1 (
  git commit -F "%TEMP%\necradio-commit.txt"
  if errorlevel 1 (
    set "ERR=Коммит с номером версии не создался."
    goto :fail
  )
)
echo Отправляю main на GitHub...
git push origin main
if errorlevel 1 (
  set "ERR=Номер версии записан, но main не отправился."
  goto :fail
)
git tag "%TAG%"
if errorlevel 1 (
  set "ERR=Не удалось создать тег %TAG%."
  goto :fail
)
echo Отправляю тег %TAG% — по нему GitHub соберёт релиз...
git push origin "%TAG%"
if errorlevel 1 (
  set "ERR=Тег %TAG% создан на компьютере, но не отправился. Повторите: git push origin %TAG%"
  goto :fail
)

echo.
echo Сборка:  https://github.com/pet-nec/NecRadio-IDF-EN-RU/actions
echo Страница: https://pet-nec.github.io/NecRadio-IDF-EN-RU/
echo Релиз:   https://github.com/pet-nec/NecRadio-IDF-EN-RU/releases/tag/%TAG%
echo.
echo Готово. Релиз появится, когда сборка на GitHub закончится.
echo.
pause
exit /b 0

:fail
echo.
echo %ERR%
echo.
pause
exit /b 1
