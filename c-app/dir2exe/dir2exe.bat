echo off
set /p dir=dir path:
set /p exe=exe fileame:
set /p out=output filename:
copy %~dp0\loader.exe %CD%
%~dp0\packer.exe %dir% %dir%\%exe% %out%
del %CD%\loader.exe
