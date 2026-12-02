================================================================================
 串口上报与手机网页监测 —— STM32F407ZET6 工程说明
 工程目录：D:\STM32Labs\EnvMonitorLab
================================================================================

一、实验目标
--------------------------------------------------------------------------------
1. 板端保留原有功能：LCD 本地显示日期时间、DHT11 温湿度采集、TIM6 1Hz 软件
   计时、TIM7 1kHz 数码管扫描、PE0/PE1/PE2 按键调时分秒；本地运行不依赖电脑。
2. USART1 周期向上位机上报采样报文；上位机缓存最新有效样本并通过网页展示，
   网页每秒读取缓存，不重复打开串口、不重复采样。
3. 电脑通过 0xFF 探测补齐组包边界，再下发 7 字节日期时间包；板端整包校验合法
   才更新时钟，非法包不破坏原时钟；事务 3 秒截止超时复位。

二、芯片与硬件配置（与 CubeMX .ioc 一致）
--------------------------------------------------------------------------------
芯片：STM32F407ZET6（512KB Flash / 192KB SRAM）
时钟：HSE 8MHz，PLLM=4，PLLN=168，SYSCLK=168MHz，APB1=42MHz，APB2=84MHz
串口：USART1  PA9=TX  PA10=RX，115200 8N1，无流控，RX 中断使能
DHT11：PC13（边沿中断驱动）
LCD / 数码管：FSMC（数码管地址 0x68000000，NE3）
按键：PE0=时  PE1=分  PE2=秒（EXTI 下降沿）
定时器：TIM6 分频 8399 / 周期 9999（1Hz）；TIM7 分频 83 / 周期 999（1kHz）
调试：SWD PA13/PA14
Keil：ARM Compiler 6，C99/C11，MicroLIB 开启；宏 USE_HAL_DRIVER, STM32F407xx
启动文件：startup_stm32f407xx.s

三、串口报文协议（板 <-> 电脑，文本，\r\n 结尾）
--------------------------------------------------------------------------------
板 -> 电脑：
  ENV,<seq>,<temp>,<humi>,OK      有效采样（seq 为递增采集次序）
  ERR,DHT11,<status>              采样失败；保留上一次有效读数
  ACK,<n>                         逐字节应答（探测应答为 ACK,0,INVALID，属正常）
  TIME,OK / TIME,INVALID          整包校时最终结果

电脑 -> 板：
  0xFF                            边界探测，复位接收状态机
  7 字节日期时间包：[年-2000, 月, 日, 星期(1=周一..7=周日), 时, 分, 秒]
  （无帧头；合法性由板端整包校验：月 1-12、日按闰年、星期 1-7、时分秒范围）

四、编译与下载
--------------------------------------------------------------------------------
1. 用 Keil 5 打开：D:\STM32Labs\EnvMonitorLab\MDK-ARM\EnvMonitorLab.uvprojx
2. 点 Build（F7）：应 0 Error；产物 EnvMonitorLab.axf / .hex 在
   D:\STM32Labs\EnvMonitorLab\MDK-ARM\EnvMonitorLab\ 下。
3. CMSIS-DAP 接 SWD，点 Download（F8）烧录；或用 OpenOCD + cmsis-dap.cfg。

五、上位机（Python）启动
--------------------------------------------------------------------------------
依赖安装：  python -m pip install -r requirements.txt
查看串口：  python server.py --list
启动服务：  python server.py --port COM5 --http 8765
  （COM5 换成开发板实际 USB 串口号；未指定 --port 时网页可访问但显示未连接）
访问页面：  本机 http://127.0.0.1:8765/
            手机（连同一局域网）http://电脑局域网IP:8765/

独立命令行校时（不启网页）：
  python pc_set_time.py --list
  python pc_set_time.py --port COM5
  python pc_set_time.py --port COM5 --repeat 3 --interval 1

接口：
  GET  /            深色监测页面（每秒自动刷新）
  GET  /api/data    缓存 JSON：连接状态、最新温湿度、序号、接收时间、历史、
                    校时结果、是否过期
  POST /api/sync    排队校时，返回 HTTP 202（仅表示已排队，不等于成功；
                    成败以板级 TIME 回执为准，经 /api/data 查询）

六、上位机规则（对照实验要求）
--------------------------------------------------------------------------------
- 只缓存最新有效样本与接收时间；历史最多 180 条，重启不保留（内存保存）。
- 采样失败保留旧值并标记 ERR；超过 7 秒无有效样本标记“已过期”。
- 串口断开显示“未连接”，不显示正常；断线后每秒尝试重连。
- 校时 202 仅排队；防重入，上一次未结束时提示忙。

七、主要源码
--------------------------------------------------------------------------------
Core/Src/app.c        应用层：ENV/ERR 上报、校时状态机、LCD/数码管/按键
Core/Inc/app.h        对外状态与接口声明
Core/Src/main.c       初始化、TIM6/TIM7/USART1 启动、中断回调接线
Core/Src/dht11.c      DHT11 边沿驱动
Core/Src/lcd.c        FSMC LCD 驱动
server.py              网页上位机（串口线程 + HTTP 服务 + 深色页面）
pc_set_time.py        独立校时命令行工具
requirements.txt      Python 依赖（pyserial）
cmsis-dap.cfg         OpenOCD 调试配置
