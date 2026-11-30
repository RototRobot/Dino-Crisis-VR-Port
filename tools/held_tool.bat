@echo off
rem Starts the held pose tool (tools\held_tool.py) and opens it in the browser. Close this window to stop it.
python "%~dp0held_tool.py" %*
if errorlevel 1 pause
