@echo off
if [[%1=="--skip-setup"]] (
echo skipping setup
) else (
echo installing dependencies, run with --skip-setup to skip this step once you are already setup
npm install
) && npm run build:aio && del dist\assets\*.js && del dist\assets\*.css && rmdir dist\assets