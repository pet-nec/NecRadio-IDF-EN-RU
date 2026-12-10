@echo off
setlocal EnableExtensions
rem Русские буквы в окне. Сам файл сохранён в UTF-8.
chcp 65001 >nul
rem Всегда работать из папки проекта, даже если файл открыли двойным щелчком.
cd /d "%~dp0"
title NecRadio: публикация
rem release.bat вызывает этот файл с nopause, чтобы не спрашивать лишнюю клавишу.
set "NOPAUSE="
if /I "%~1"=="nopause" set "NOPAUSE=1"

rem 1. Git установлен и это репозиторий на ветке main.
where git >nul 2>&1
if errorlevel 1 (
  set "ERR=Git не найден. Установите Git для Windows и откройте этот файл снова."
  goto :fail
)
git rev-parse --is-inside-work-tree >nul 2>&1
if errorlevel 1 (
  set "ERR=Это не репозиторий Git. publish.bat должен лежать в корне NecRadio-IDF-EN-RU."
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
  set "ERR=Сейчас ветка не main. Этот файл публикует только main. Перейдите: git checkout main"
  goto :fail
)

rem 2. Сам смотрит изменения. Если их нет — пишет об этом и останавливается.
set "NECRADIO_DO=list"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\publish_version.ps1"
set "RC=%ERRORLEVEL%"
if "%RC%"=="3" goto :clean
if not "%RC%"=="0" (
  set "ERR=Не удалось собрать список изменений."
  goto :fail
)

rem 3. Подтянуть main. Свои правки git на это время прячет сам.
echo.
echo Подтягиваю origin/main...
git pull --rebase --autostash origin main
if errorlevel 1 goto :pull_fail

rem 4. Коммит со собранным текстом и отправка на GitHub. Вопросов нет.
git add -A
git diff --cached --quiet
if not errorlevel 1 (
  set "ERR=После подтягивания main коммитить нечего."
  goto :fail
)
git commit -F "%TEMP%\necradio-commit.txt"
if errorlevel 1 (
  set "ERR=Коммит не создался. Посмотрите сообщение git выше."
  goto :fail
)
echo.
echo Отправляю main на GitHub...
git push origin main
if errorlevel 1 (
  set "ERR=Не удалось отправить main. Проверьте интернет и вход в GitHub."
  goto :fail
)
goto :links

:clean
echo.
echo Изменений нет
echo.
if not defined NOPAUSE pause
exit /b 0

:links
echo.
echo Сборка:  https://github.com/pet-nec/NecRadio-IDF-EN-RU/actions
echo Страница: https://pet-nec.github.io/NecRadio-IDF-EN-RU/
echo.
echo Готово. Сборка на GitHub занимает несколько минут.
echo.
if not defined NOPAUSE pause
exit /b 0

:pull_fail
if exist ".git\rebase-merge" goto :conflict
if exist ".git\rebase-apply" goto :conflict
set "ERR=Не удалось подтянуть origin/main. Проверьте интернет. Если правили одни и те же строки — это конфликт."
goto :fail

:conflict
echo.
echo Конфликт с main. На GitHub ничего не отправлено.
echo Исправьте отмеченные файлы, затем в этой папке выполните:
echo   git add -A
echo   git rebase --continue
echo Чтобы отменить подтягивание и вернуть как было:
echo   git rebase --abort
echo.
pause
exit /b 1

:fail
echo.
echo %ERR%
echo.
pause
exit /b 1
