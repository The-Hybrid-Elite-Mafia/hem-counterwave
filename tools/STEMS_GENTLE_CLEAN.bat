@echo off
rem HEM CounterWave - STEMS GENTLE CLEAN (drag a FOLDER of stems onto this file).
rem The folder holds one song as separated stems (12-13 WAVs, e.g. Suno's "Song (Vocals).wav" ...) and, if you have it,
rem the full mix ("Song.wav"). Writes a HEM_GENTLE_CLEAN_STEMS folder inside it: every cleaned stem, the REBUILT_MIX
rem (your original mix minus exactly what cleaning removed), what was removed, and a report.
rem Nothing is uploaded anywhere; the original files are never changed.
setlocal
set CLI=%~dp0counterwave_cli.exe
if not exist "%CLI%" set CLI=%~dp0..\build\counterwave_cli.exe
if not exist "%CLI%" set CLI=%~dp0..\build\Release\counterwave_cli.exe
if not exist "%CLI%" (
  echo counterwave_cli.exe was not found next to this file or in ..\build.
  pause
  exit /b 1
)
if "%~1"=="" (
  echo Drag a folder of stems onto this icon to clean the whole song with GENTLE CLEAN.
  pause
  exit /b 0
)
:next
if "%~1"=="" goto done
echo.
echo === STEMS GENTLE CLEAN: %~nx1
"%CLI%" stems "%~1" --preset gentle
shift
goto next
:done
echo.
echo Finished. Open the HEM_GENTLE_CLEAN_STEMS folder inside your stem folder.
pause
