@echo off
rem HEM CounterWave - GENTLE CLEAN (drag one or more WAV files onto this file).
rem Writes next to each song: <song>_GENTLE_CLEAN.wav, <song>_GENTLE_CLEAN_DIFFERENCE.wav (what was removed) and a report.
rem Nothing is uploaded anywhere; the original file is never changed.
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
  echo Drag a WAV file onto this icon to clean it with GENTLE CLEAN.
  pause
  exit /b 0
)
:next
if "%~1"=="" goto done
echo.
echo === GENTLE CLEAN: %~nx1
"%CLI%" clean "%~1" "%~dpn1_GENTLE_CLEAN.wav" --preset gentle --difference "%~dpn1_GENTLE_CLEAN_DIFFERENCE.wav" --report "%~dpn1_GENTLE_CLEAN_report.json"
shift
goto next
:done
echo.
echo Finished. Compare the original with the GENTLE_CLEAN file; the DIFFERENCE file is exactly what was taken out.
pause
