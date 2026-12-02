@echo off
chcp 65001 >nul
cd /d D:\STM32Labs\EnvMonitorLab
echo 正在启动上位机... 本窗口不要关闭。
python server.py --port COM5 --http 8765
pause
