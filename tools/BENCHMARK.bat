@echo off
rem HEM CounterWave - FULL-SONG BENCHMARK (drag one or more WAV songs onto this file, or double-click for lab only).
rem Runs Gentle Clean, Deep Clean and HEM Continuum on two 3-minute synthetic lab songs with known defects and a known
rem clean original, on a clean lab song (to measure false changes), and on every song you drop here.
rem Writes BENCHMARK_REPORT.md, benchmark_results.json and benchmark_rows.csv into a CounterWave_Benchmark folder
rem next to this file. Nothing is uploaded anywhere; your songs are never changed. Expect 1-2 hours.
setlocal EnableDelayedExpansion
set CLI=%~dp0counterwave_cli.exe
if not exist "%CLI%" set CLI=%~dp0..\build\counterwave_cli.exe
if not exist "%CLI%" set CLI=%~dp0..\build\Release\counterwave_cli.exe
if not exist "%CLI%" (
  echo counterwave_cli.exe was not found next to this file or in ..\build.
  pause
  exit /b 1
)
set SONGS=
:next
if "%~1"=="" goto run
set SONGS=!SONGS! --song "%~1"
shift
goto next
:run
echo === HEM CounterWave full-song benchmark (this takes a long time; leave the window open)
"%CLI%" bench "%~dp0CounterWave_Benchmark" !SONGS!
echo.
echo Finished. Open CounterWave_Benchmark\BENCHMARK_REPORT.md next to this file.
pause
