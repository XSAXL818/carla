@echo off
rem CARLA holographic cockpit - tools launcher (double-click)
setlocal
set PY=C:\SoftWare\MiniConda\envs\chat_carla\pythonw.exe
if not exist "%PY%" set PY=C:\SoftWare\MiniConda\envs\chat_carla\python.exe
start "" "%PY%" "%~dp0holo_tools.py"
endlocal
